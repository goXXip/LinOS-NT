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
            Program->Steady = 0;
        }
        if (!Program->Sampled || Now - Program->LastSample >= FRAME_GAP_SAMPLE_MS)
        {
            Program->Sampled = DxgkpFrameGapSample(&Program->Last);
            Program->LastSample = Now;
        }
        Program->LastSubmit = Now;
        Program->Requests = 0;
        RtlZeroMemory(&Program->Longest, sizeof(Program->Longest));
    }
    DxgkpFrameGapSummary(Program, Now);

    InterlockedExchange(&DxgkpFrameGapBusy, FALSE);
    KeLeaveCriticalRegion();
}
