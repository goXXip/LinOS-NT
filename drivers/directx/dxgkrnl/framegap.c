/*
 * PROJECT:     LinOS NT DirectX Graphics Kernel
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tells what the machine did while a program that draws steadily stopped for a moment
 */

/*
 * Every request of a program to the display driver passes DxgkFrameGapRequest, whichever way its frames reach the screen. A pause
 * between two command submissions is written with the longest request inside it, the processor time, page faults and reads of the
 * program and the busiest processor; a summary every ten seconds tells that a program drew without a pause.
 */

#include "dxgkrnl_private.h"
#include "d3dkmt.h"
#include <ndk/exfuncs.h>
#include <ndk/psfuncs.h>
#include <ndk/mmfuncs.h>
#include <stdio.h>
#include <pseh/pseh2.h>

#define FRAME_GAP_PROGRAMS 8
#define FRAME_GAP_PROCESSORS 64
#define FRAME_GAP_STEADY 10         /* submissions without a pause before one is written */
#define FRAME_GAP_LEAST_MS 40
#define FRAME_GAP_MOST_MS 3000
#define FRAME_GAP_LINES 40          /* then one line every FRAME_GAP_REST_MS */
#define FRAME_GAP_REST_MS 5000
#define FRAME_GAP_SAMPLE_MS 5
#define FRAME_GAP_SUMMARY_MS 10000
#define FRAME_GAP_SUMMARY_LATER_MS 60000
#define FRAME_GAP_SUMMARIES 18
#define FRAME_GAP_SUMMARY_LEAST 100 /* requests that make a program worth a summary */

typedef struct _FRAME_GAP_COUNTERS
{
    KERNEL_USER_TIMES Times;
    VM_COUNTERS Memory;
    IO_COUNTERS Io;
    ULONG Processors;
    SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION Processor[FRAME_GAP_PROCESSORS];
} FRAME_GAP_COUNTERS;

typedef struct _FRAME_GAP_LONGEST
{
    ULONG Code;
    ULONG Operation;
    LONGLONG Ms;
} FRAME_GAP_LONGEST;

typedef struct _FRAME_GAP_PROGRAM
{
    HANDLE ProcessId;
    LONGLONG LastUse;
    LONGLONG LastSubmit;
    LONGLONG LastPresent;
    LONGLONG LastSample;
    LONGLONG LastLine;
    LONGLONG SummaryStart;
    ULONG Steady;
    ULONG Lines;
    ULONG Summaries;
    HANDLE SubmitThread;
    ULONG LongGaps;
    LONGLONG FirstLongGap;
    LONGLONG LastWatch;
    ULONG Watches;
    ULONG Requests;                 /* since the last submission */
    FRAME_GAP_LONGEST Longest;      /* since the last submission */
    ULONG AllRequests;              /* the rest: since the last summary */
    ULONG Submits;
    ULONG Presents;
    LONGLONG SubmitGap;
    LONGLONG PresentGap;
    FRAME_GAP_LONGEST SummaryCall;
    FRAME_GAP_LONGEST SummaryWait;
    BOOLEAN Sampled;
    FRAME_GAP_COUNTERS Last;
} FRAME_GAP_PROGRAM;

static FRAME_GAP_PROGRAM DxgkpFrameGapPrograms[FRAME_GAP_PROGRAMS];
static FRAME_GAP_COUNTERS DxgkpFrameGapNow;
static volatile LONG DxgkpFrameGapBusy;

LONGLONG
DxgkFrameGapTime(VOID)
{
    LARGE_INTEGER Frequency, Counter = KeQueryPerformanceCounter(&Frequency);

    return Counter.QuadPart / Frequency.QuadPart * 1000 + Counter.QuadPart % Frequency.QuadPart * 1000 / Frequency.QuadPart;
}

static BOOLEAN
DxgkpFrameGapIsWait(
    _In_ ULONG Code)
{
    switch (Code)
    {
        case IOCTL_D3DKMT_WAITFORSYNCHRONIZATIONOBJECT:
        case IOCTL_D3DKMT_WAITFORSYNCHRONIZATIONOBJECT2:
        case IOCTL_D3DKMT_WAITFORSYNCHRONIZATIONOBJECTFROMCPU:
        case IOCTL_D3DKMT_WAITFORVERTICALBLANKEVENT:
        case IOCTL_D3DKMT_WAITFORVERTICALBLANKEVENT2:
        case IOCTL_D3DKMT_WAITFORIDLE:
            return TRUE;
        default:
            return FALSE;
    }
}

/* A frame of Direct3D 12 always signals a fence on its queue */
static BOOLEAN
DxgkpFrameGapIsWork(
    _In_ ULONG Code)
{
    return Code == IOCTL_D3DKMT_SUBMITCOMMAND || Code == IOCTL_D3DKMT_PRESENT ||
           Code == IOCTL_D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMGPU || Code == IOCTL_D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMGPU2;
}

static VOID
DxgkpFrameGapLonger(
    _Inout_ FRAME_GAP_LONGEST *Longest,
    _In_ ULONG Code,
    _In_ ULONG Operation,
    _In_ LONGLONG Ms)
{
    if (Ms < Longest->Ms)
        return;
    Longest->Code = Code;
    Longest->Operation = Operation;
    Longest->Ms = Ms;
}

static BOOLEAN
DxgkpFrameGapSample(
    _Out_ FRAME_GAP_COUNTERS *Now)
{
    ULONG Length = 0;

    if (!NT_SUCCESS(ZwQueryInformationProcess(NtCurrentProcess(), ProcessTimes, &Now->Times, sizeof(Now->Times), NULL)) ||
        !NT_SUCCESS(ZwQueryInformationProcess(NtCurrentProcess(), ProcessVmCounters, &Now->Memory, sizeof(Now->Memory), NULL)) ||
        !NT_SUCCESS(ZwQueryInformationProcess(NtCurrentProcess(), ProcessIoCounters, &Now->Io, sizeof(Now->Io), NULL)) ||
        !NT_SUCCESS(ZwQuerySystemInformation(SystemProcessorPerformanceInformation, Now->Processor, sizeof(Now->Processor), &Length)))
    {
        return FALSE;
    }
    Now->Processors = min(Length / sizeof(Now->Processor[0]), FRAME_GAP_PROCESSORS);
    return TRUE;
}

static VOID
DxgkpFrameGapWrite(
    _In_ FRAME_GAP_PROGRAM *Program,
    _In_ const FRAME_GAP_COUNTERS *Now,
    _In_ LONGLONG Gap,
    _In_ LONGLONG Counted)
{
    const FRAME_GAP_COUNTERS *Last = &Program->Last;
    LONGLONG Busy, Dpc, Interrupt, Idle, IdleAll = 0, MostBusy = 0, MostDpc = 0, MostInterrupt = 0;
    ULONG Index;

    for (Index = 0; Index < min(Now->Processors, Last->Processors); Index++)
    {
        const SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION *New = &Now->Processor[Index], *Old = &Last->Processor[Index];

        /* The kernel time holds the idle time */
        Idle = New->IdleTime.QuadPart - Old->IdleTime.QuadPart;
        Busy = New->KernelTime.QuadPart - Old->KernelTime.QuadPart - Idle;
        Dpc = New->DpcTime.QuadPart - Old->DpcTime.QuadPart;
        Interrupt = New->InterruptTime.QuadPart - Old->InterruptTime.QuadPart;
        IdleAll += Idle;
        MostBusy = max(MostBusy, Busy);
        MostDpc = max(MostDpc, Dpc);
        MostInterrupt = max(MostInterrupt, Interrupt);
    }
    DbgPrintEx(DPFLTR_DEFAULT_ID, DPFLTR_ERROR_LEVEL,
               "Draw gap of process %Iu: %I64d ms; %lu requests in it, longest 0x%08lx/%lu %I64d ms; counted over %I64d ms: its user %I64d kernel %I64d ms, "
               "faults %lu, reads %I64u (%I64u KB); processors idle %I64d of %I64d ms, busiest kernel %I64d DPC %I64d interrupt %I64d ms\n",
               (ULONG_PTR)Program->ProcessId, Gap, Program->Requests, Program->Longest.Code, Program->Longest.Operation,
               Program->Longest.Ms, Counted,
               (Now->Times.UserTime.QuadPart - Last->Times.UserTime.QuadPart) / 10000,
               (Now->Times.KernelTime.QuadPart - Last->Times.KernelTime.QuadPart) / 10000,
               Now->Memory.PageFaultCount - Last->Memory.PageFaultCount,
               Now->Io.ReadOperationCount - Last->Io.ReadOperationCount,
               (Now->Io.ReadTransferCount - Last->Io.ReadTransferCount) / 1024,
               IdleAll / 10000, Counted * Now->Processors, MostBusy / 10000, MostDpc / 10000, MostInterrupt / 10000);
}

static VOID
DxgkpFrameGapSummary(
    _Inout_ FRAME_GAP_PROGRAM *Program,
    _In_ LONGLONG Now)
{
    LONGLONG Period = Program->Summaries < FRAME_GAP_SUMMARIES ? FRAME_GAP_SUMMARY_MS : FRAME_GAP_SUMMARY_LATER_MS;

    if (Now - Program->SummaryStart < Period)
        return;
    if (Program->AllRequests >= FRAME_GAP_SUMMARY_LEAST)
    {
        Program->Summaries++;
        DbgPrintEx(DPFLTR_DEFAULT_ID, DPFLTR_ERROR_LEVEL,
                   "Process %Iu drew for %I64d ms: %lu requests, %lu submissions, longest gap %I64d ms; %lu presents, longest gap %I64d ms; "
                   "longest request 0x%08lx/%lu %I64d ms, longest wait 0x%08lx %I64d ms\n",
                   (ULONG_PTR)Program->ProcessId, Now - Program->SummaryStart, Program->AllRequests, Program->Submits, Program->SubmitGap,
                   Program->Presents, Program->PresentGap, Program->SummaryCall.Code, Program->SummaryCall.Operation,
                   Program->SummaryCall.Ms, Program->SummaryWait.Code, Program->SummaryWait.Ms);
    }
    Program->SummaryStart = Now;
    Program->AllRequests = Program->Submits = Program->Presents = 0;
    Program->SubmitGap = Program->PresentGap = 0;
    RtlZeroMemory(&Program->SummaryCall, sizeof(Program->SummaryCall));
    RtlZeroMemory(&Program->SummaryWait, sizeof(Program->SummaryWait));
}

static FRAME_GAP_PROGRAM *
DxgkpFrameGapFind(
    _In_ HANDLE ProcessId,
    _In_ LONGLONG Now)
{
    FRAME_GAP_PROGRAM *Oldest = &DxgkpFrameGapPrograms[0];
    ULONG Index;

    for (Index = 0; Index < FRAME_GAP_PROGRAMS; Index++)
    {
        FRAME_GAP_PROGRAM *Program = &DxgkpFrameGapPrograms[Index];

        if (Program->ProcessId == ProcessId)
            return Program;
        if (Program->LastUse < Oldest->LastUse)
            Oldest = Program;
    }
    RtlZeroMemory(Oldest, FIELD_OFFSET(FRAME_GAP_PROGRAM, Last));
    Oldest->ProcessId = ProcessId;
    Oldest->LastSubmit = Oldest->LastPresent = Oldest->SummaryStart = Now;
    return Oldest;
}

#ifdef _M_AMD64

/*
 * A program that keeps stopping without computing waits for something the display driver never sees. While it stands still, a
 * thread of its own writes a few times where the busiest threads of the program wait, as module and offset.
 */
#define FRAME_WATCH_LONG_MS 90      /* pauses that count */
#define FRAME_WATCH_GAPS 6          /* that many of them within FRAME_WATCH_WITHIN_MS start a watch */
#define FRAME_WATCH_WITHIN_MS 12000
#define FRAME_WATCH_PER_PROGRAM 4   /* a first one may only see a loading screen */
#define FRAME_WATCH_REST_MS 60000
#define FRAME_WATCH_AFTER_MS 55
#define FRAME_WATCH_POLL_MS 10
#define FRAME_WATCH_TIMES 8
#define FRAME_WATCH_APART_MS 330    /* so that pauses of different timers are seen */
#define FRAME_WATCH_LIFE_MS 30000
#define FRAME_WATCH_MOST 32         /* since the start of the system */
#define FRAME_WATCH_THREADS 512
#define FRAME_WATCH_WRITTEN 8
#define FRAME_WATCH_CALLS 9
#define FRAME_WATCH_STACK 384       /* values read from a stack */
#define FRAME_WATCH_TAG 'wGxD'

NTKERNELAPI NTSTATUS NTAPI PsGetContextThread(_In_ PETHREAD Thread, _Inout_ PCONTEXT Context, _In_ KPROCESSOR_MODE Mode);
NTKERNELAPI NTSTATUS NTAPI PsAcquireProcessExitSynchronization(_In_ PEPROCESS Process);
NTKERNELAPI VOID NTAPI PsReleaseProcessExitSynchronization(_In_ PEPROCESS Process);

typedef struct _FRAME_WATCH
{
    HANDLE ProcessId;
    FRAME_GAP_PROGRAM *Program;
    PEPROCESS Process;
    PVOID List;
    ULONG ListSize;
    ULONG Threads;
    HANDLE ThreadId[FRAME_WATCH_THREADS];
    ULONG Switches[FRAME_WATCH_THREADS];
    CONTEXT Context;
    ULONG64 Stack[FRAME_WATCH_STACK];
    UCHAR Name[sizeof(UNICODE_STRING) + 520];
    CHAR Line[420];
} FRAME_WATCH;

static ULONG DxgkpFrameWatches;

static PSYSTEM_PROCESS_INFORMATION
DxgkpFrameWatchList(
    _Inout_ FRAME_WATCH *Watch)
{
    PSYSTEM_PROCESS_INFORMATION Entry;
    ULONG Length = 0, Try;
    NTSTATUS Status = STATUS_UNSUCCESSFUL;

    for (Try = 0; Try < 3; Try++)
    {
        if (Watch->List != NULL)
        {
            Status = ZwQuerySystemInformation(SystemProcessInformation, Watch->List, Watch->ListSize, &Length);
            if (NT_SUCCESS(Status))
                break;
            ExFreePoolWithTag(Watch->List, FRAME_WATCH_TAG);
        }
        Watch->ListSize = max(Length, 256 * 1024) + 128 * 1024;
        Watch->List = ExAllocatePoolWithTag(PagedPool, Watch->ListSize, FRAME_WATCH_TAG);
        if (Watch->List == NULL)
            return NULL;
    }
    if (!NT_SUCCESS(Status))
        return NULL;
    for (Entry = Watch->List;; Entry = (PVOID)((PUCHAR)Entry + Entry->NextEntryOffset))
    {
        if (Entry->UniqueProcessId == Watch->ProcessId)
            return Entry;
        if (Entry->NextEntryOffset == 0)
            return NULL;
    }
}

static ULONG
DxgkpFrameWatchSwitches(
    _In_ const FRAME_WATCH *Watch,
    _In_ const SYSTEM_THREAD_INFORMATION *Thread)
{
    ULONG Index;

    for (Index = 0; Index < Watch->Threads; Index++)
    {
        if (Watch->ThreadId[Index] == Thread->ClientId.UniqueThread)
            return Thread->ContextSwitches - Watch->Switches[Index];
    }
    return Thread->ContextSwitches;
}

/* Attached to the program: adds the module and offset of an address that follows a call instruction */
static BOOLEAN
DxgkpFrameWatchAddress(
    _Inout_ FRAME_WATCH *Watch,
    _Inout_ size_t *Used,
    _In_ ULONG64 Address,
    _In_ BOOLEAN Returned)
{
    MEMORY_BASIC_INFORMATION Memory;
    PUNICODE_STRING Name = (PUNICODE_STRING)Watch->Name;
    UCHAR Code[7];
    USHORT Length, First;
    int Written;

    if (Address < 0x10000 + sizeof(Code) || Address >= (ULONG64)MM_HIGHEST_USER_ADDRESS)
        return FALSE;
    if (!NT_SUCCESS(ZwQueryVirtualMemory(NtCurrentProcess(), (PVOID)Address, MemoryBasicInformation, &Memory, sizeof(Memory), NULL)) ||
        Memory.State != MEM_COMMIT || Memory.Type != MEM_IMAGE ||
        !(Memory.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
    {
        return FALSE;
    }
    if (Returned)
    {
        _SEH2_TRY
        {
            RtlCopyMemory(Code, (PVOID)(Address - sizeof(Code)), sizeof(Code));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return FALSE);
        }
        _SEH2_END;
        if (Code[2] != 0xE8 && !(Code[5] == 0xFF && (Code[6] & 0x38) == 0x10) && !(Code[4] == 0xFF && (Code[5] & 0x38) == 0x10) &&
            !(Code[1] == 0xFF && (Code[2] & 0x38) == 0x10) && !(Code[0] == 0xFF && (Code[1] & 0x38) == 0x10))
        {
            return FALSE;
        }
    }
    RtlZeroMemory(Watch->Name, sizeof(Watch->Name));
    if (!NT_SUCCESS(ZwQueryVirtualMemory(NtCurrentProcess(), (PVOID)Address, MemorySectionName, Name, sizeof(Watch->Name), NULL)) ||
        Name->Buffer == NULL)
    {
        return FALSE;
    }
    Length = Name->Length / sizeof(WCHAR);
    for (First = Length; First > 0 && Name->Buffer[First - 1] != L'\\'; First--)
        ;
    Written = _snprintf(Watch->Line + *Used, sizeof(Watch->Line) - *Used - 1, " %.*ls+%I64x", (int)min(Length - First, 28),
                        Name->Buffer + First, Address - (ULONG64)Memory.AllocationBase);
    if (Written < 0)
    {
        Watch->Line[*Used] = ANSI_NULL;
        return FALSE;
    }
    *Used += Written;
    return TRUE;
}

static VOID
DxgkpFrameWatchThread(
    _Inout_ FRAME_WATCH *Watch,
    _In_ const SYSTEM_THREAD_INFORMATION *Information,
    _In_ ULONG Switches,
    _In_ PCSTR Kind)
{
    PETHREAD Thread;
    KAPC_STATE Apc;
    LARGE_INTEGER Tick;
    size_t Used = 0;
    ULONG Index, Values = 0, Calls = 0;

    Watch->Line[0] = ANSI_NULL;
    if (NT_SUCCESS(PsLookupThreadByThreadId(Information->ClientId.UniqueThread, &Thread)))
    {
        RtlZeroMemory(&Watch->Context, sizeof(Watch->Context));
        Watch->Context.ContextFlags = CONTEXT_CONTROL;
        if (PsGetThreadProcess(Thread) == Watch->Process && 
            NT_SUCCESS(PsGetContextThread(Thread, &Watch->Context, UserMode)) /* past the calls a driver made for it */)
        {
            KeStackAttachProcess((PRKPROCESS)Watch->Process, &Apc);
            _SEH2_TRY
            {
                if (Watch->Context.Rsp % sizeof(ULONG64) == 0 &&
                    Watch->Context.Rsp < (ULONG64)MM_HIGHEST_USER_ADDRESS - sizeof(Watch->Stack))
                {
                    for (; Values < FRAME_WATCH_STACK; Values++)
                        Watch->Stack[Values] = ((volatile ULONG64 *)Watch->Context.Rsp)[Values];
                }
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                /* The stack ends here */
            }
            _SEH2_END;
            (VOID)DxgkpFrameWatchAddress(Watch, &Used, Watch->Context.Rip, FALSE);
            for (Index = 0; Index < Values && Calls < FRAME_WATCH_CALLS; Index++)
                Calls += DxgkpFrameWatchAddress(Watch, &Used, Watch->Stack[Index], TRUE);
            KeUnstackDetachProcess(&Apc);
        }
        ObDereferenceObject(Thread);
    }
    KeQueryTickCount(&Tick);
    DbgPrintEx(DPFLTR_DEFAULT_ID, DPFLTR_ERROR_LEVEL, "  %s thread %Iu: state %lu reason %lu for %lu ms, %lu switches:%s\n", Kind,
               (ULONG_PTR)Information->ClientId.UniqueThread, (ULONG)Information->ThreadState, (ULONG)Information->WaitReason,
               (ULONG)((ULONG64)(Tick.LowPart - Information->WaitTime) * KeQueryTimeIncrement() / 10000), Switches, Watch->Line);
}

static VOID
DxgkpFrameWatchWrite(
    _Inout_ FRAME_WATCH *Watch,
    _In_ LONGLONG Gap)
{
    PSYSTEM_PROCESS_INFORMATION Entry = DxgkpFrameWatchList(Watch);
    HANDLE Submitter = Watch->Program->SubmitThread;
    PSYSTEM_THREAD_INFORMATION Threads;
    ULONG Written, Index, Best, Switches, MostSwitches, Limit = MAXULONG, LimitIndex = 0;

    if (Entry == NULL)
        return;
    Threads = (PSYSTEM_THREAD_INFORMATION)(Entry + 1);
    DbgPrintEx(DPFLTR_DEFAULT_ID, DPFLTR_ERROR_LEVEL, "Process %Iu has not drawn for %I64d ms; its %lu threads:\n",
               (ULONG_PTR)Watch->ProcessId, Gap, Entry->NumberOfThreads);
    for (Index = 0; Index < Entry->NumberOfThreads; Index++)
    {
        if (Index == 0 || Threads[Index].ClientId.UniqueThread == Submitter)
        {
            DxgkpFrameWatchThread(Watch, &Threads[Index], DxgkpFrameWatchSwitches(Watch, &Threads[Index]),
                                  Threads[Index].ClientId.UniqueThread == Submitter ? "drawing" : "first");
        }
    }
    /* Then the threads that ran most often, from the most to the least */
    for (Written = 0; Written < FRAME_WATCH_WRITTEN; Written++)
    {
        Best = MAXULONG;
        MostSwitches = 0;
        for (Index = 0; Index < Entry->NumberOfThreads; Index++)
        {
            Switches = DxgkpFrameWatchSwitches(Watch, &Threads[Index]);
            if (Switches > Limit || (Switches == Limit && Index <= LimitIndex))
                continue;
            if (Best == MAXULONG || Switches > MostSwitches)
            {
                Best = Index;
                MostSwitches = Switches;
            }
        }
        if (Best == MAXULONG || MostSwitches == 0)
            break;
        Limit = MostSwitches;
        LimitIndex = Best;
        if (Best != 0 && Threads[Best].ClientId.UniqueThread != Submitter)
            DxgkpFrameWatchThread(Watch, &Threads[Best], MostSwitches, "busy");
    }
}

static VOID NTAPI
DxgkpFrameWatchMain(
    _In_ PVOID Parameter)
{
    FRAME_WATCH *Watch = Parameter;
    LONGLONG Start = DxgkFrameGapTime(), Now, Submit, LastSubmit = 0, LastWrite = 0;
    PSYSTEM_PROCESS_INFORMATION Entry;
    LARGE_INTEGER Interval;
    ULONG Times = 0;

    Interval.QuadPart = -FRAME_WATCH_POLL_MS * 10000LL;
    Entry = DxgkpFrameWatchList(Watch);
    if (Entry != NULL)
    {
        PSYSTEM_THREAD_INFORMATION Threads = (PSYSTEM_THREAD_INFORMATION)(Entry + 1);

        for (Watch->Threads = 0; Watch->Threads < min(Entry->NumberOfThreads, FRAME_WATCH_THREADS); Watch->Threads++)
        {
            Watch->ThreadId[Watch->Threads] = Threads[Watch->Threads].ClientId.UniqueThread;
            Watch->Switches[Watch->Threads] = Threads[Watch->Threads].ContextSwitches;
        }
    }
    while (Entry != NULL && Times < FRAME_WATCH_TIMES)
    {
        KeDelayExecutionThread(KernelMode, FALSE, &Interval);
        Now = DxgkFrameGapTime();
        if (Now - Start > FRAME_WATCH_LIFE_MS || Watch->Program->ProcessId != Watch->ProcessId)
            break;
        Submit = Watch->Program->LastSubmit;
        if (Submit == LastSubmit || Now - Submit < FRAME_WATCH_AFTER_MS || Now - Submit > FRAME_GAP_MOST_MS ||
            Now - LastWrite < FRAME_WATCH_APART_MS || Now - Start < 1000)
        {
            continue;
        }
        if (!NT_SUCCESS(PsAcquireProcessExitSynchronization(Watch->Process)))
            break;
        DxgkpFrameWatchWrite(Watch, Now - Submit);
        PsReleaseProcessExitSynchronization(Watch->Process);
        LastSubmit = Submit;
        LastWrite = Now;
        Times++;
    }
    if (Watch->List != NULL)
        ExFreePoolWithTag(Watch->List, FRAME_WATCH_TAG);
    ObDereferenceObject(Watch->Process);
    ExFreePoolWithTag(Watch, FRAME_WATCH_TAG);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID
DxgkpFrameWatchStart(
    _In_ FRAME_GAP_PROGRAM *Program)
{
    FRAME_WATCH *Watch;
    HANDLE Thread;

    if (DxgkpFrameWatches == FRAME_WATCH_MOST)
        return;
    Watch = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Watch), FRAME_WATCH_TAG);
    if (Watch == NULL)
        return;
    RtlZeroMemory(Watch, sizeof(*Watch));
    Watch->ProcessId = Program->ProcessId;
    Watch->Program = Program;
    Watch->Process = PsGetCurrentProcess();
    ObReferenceObject(Watch->Process);
    DxgkpFrameWatches++;
    if (!NT_SUCCESS(PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, DxgkpFrameWatchMain, Watch)))
    {
        ObDereferenceObject(Watch->Process);
        ExFreePoolWithTag(Watch, FRAME_WATCH_TAG);
        return;
    }
    ZwClose(Thread);
}

#endif /* _M_AMD64 */

/* Start is the time before the request was carried out. A program never waits here for another: a busy note is left out. */
VOID
DxgkFrameGapRequest(
    _In_ ULONG Code,
    _In_ ULONG Operation,
    _In_ LONGLONG Start)
{
    FRAME_GAP_PROGRAM *Program;
    LONGLONG Now, Gap;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return;
    KeEnterCriticalRegion();
    if (InterlockedCompareExchange(&DxgkpFrameGapBusy, TRUE, FALSE) != FALSE)
    {
        KeLeaveCriticalRegion();
        return;
    }

    Now = DxgkFrameGapTime();
    Program = DxgkpFrameGapFind(PsGetCurrentProcessId(), Now);
    Program->LastUse = Now;
    Program->Requests++;
    Program->AllRequests++;
    DxgkpFrameGapLonger(&Program->Longest, Code, Operation, Now - Start);
    DxgkpFrameGapLonger(DxgkpFrameGapIsWait(Code) ? &Program->SummaryWait : &Program->SummaryCall, Code, Operation, Now - Start);

    if (Code == IOCTL_D3DKMT_PRESENT || Code == IOCTL_D3DKMT_PRESENTOVERLAYS)
    {
        if (Program->Presents++ != 0)
            Program->PresentGap = max(Program->PresentGap, Now - Program->LastPresent);
        Program->LastPresent = Now;
    }

    if (DxgkpFrameGapIsWork(Code))
    {
        Gap = Now - Program->LastSubmit;
        if (Program->Submits++ != 0)
            Program->SubmitGap = max(Program->SubmitGap, Gap);
        if (Gap < FRAME_GAP_LEAST_MS)
        {
            if (Program->Steady < FRAME_GAP_STEADY)
                Program->Steady++;
        }
        else
        {
            if (Gap <= FRAME_GAP_MOST_MS && Program->Steady >= FRAME_GAP_STEADY && Program->Sampled &&
                (Program->Lines < FRAME_GAP_LINES || Now - Program->LastLine >= FRAME_GAP_REST_MS) &&
                DxgkpFrameGapSample(&DxgkpFrameGapNow))
            {
                Program->Lines++;
                Program->LastLine = Now;
                DxgkpFrameGapWrite(Program, &DxgkpFrameGapNow, Gap, Now - Program->LastSample);
            }
#ifdef _M_AMD64
            if (Gap >= FRAME_WATCH_LONG_MS && Gap <= FRAME_GAP_MOST_MS && Program->Steady >= FRAME_GAP_STEADY &&
                Program->Watches < FRAME_WATCH_PER_PROGRAM && (Program->Watches == 0 || Now - Program->LastWatch >= FRAME_WATCH_REST_MS))
            {
                if (Program->LongGaps == 0 || Now - Program->FirstLongGap > FRAME_WATCH_WITHIN_MS)
                {
                    Program->LongGaps = 0;
                    Program->FirstLongGap = Now;
                }
                if (++Program->LongGaps >= FRAME_WATCH_GAPS)
                {
                    Program->LongGaps = 0;
                    Program->LastWatch = Now;
                    Program->Watches++;
                    DxgkpFrameWatchStart(Program);
                }
            }
#endif
            Program->Steady = 0;
        }
        if (!Program->Sampled || Now - Program->LastSample >= FRAME_GAP_SAMPLE_MS)
        {
            Program->Sampled = DxgkpFrameGapSample(&Program->Last);
            Program->LastSample = Now;
        }
        Program->LastSubmit = Now;
        Program->SubmitThread = PsGetCurrentThreadId();
        Program->Requests = 0;
        RtlZeroMemory(&Program->Longest, sizeof(Program->Longest));
    }
    DxgkpFrameGapSummary(Program, Now);

    InterlockedExchange(&DxgkpFrameGapBusy, FALSE);
    KeLeaveCriticalRegion();
}
