/*
 * PROJECT:     LinOS NT Intel Wireless Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The kernel services the OpenBSD iwm(4) and iwx(4) hardware code expects, on top of NT
 * COPYRIGHT:   Copyright 2026 LinOS Team
 */

#include "bsd.h"
#include "iwm_port.h"
#include <ntstrsafe.h>

/* Services of bsd.h **********************************************************/

typedef struct _IWM_SLEEPER
{
    LIST_ENTRY Entry;
    const volatile void *Channel;
    BOOLEAN Woken;
    KEVENT Event;
} IWM_SLEEPER;

static KSPIN_LOCK IwmLock;
static PKTHREAD volatile IwmLockOwner;
static ULONG IwmLockCpu;
static ULONG IwmLockDepth;
static KIRQL IwmLockIrql;
static LIST_ENTRY IwmSleepers;

void
iwm_port_init(void)
{
    KeInitializeSpinLock(&IwmLock);
    InitializeListHead(&IwmSleepers);
}

int
splnet(void)
{
    KIRQL Irql;

    /* At DISPATCH_LEVEL the owner cannot leave its processor, and a DPC on it cannot get in between */
    if (IwmLockOwner == KeGetCurrentThread() && KeGetCurrentIrql() >= DISPATCH_LEVEL &&
        IwmLockCpu == KeGetCurrentProcessorNumber())
    {
        IwmLockDepth++;
        return 0;
    }
    KeAcquireSpinLock(&IwmLock, &Irql);
    IwmLockCpu = KeGetCurrentProcessorNumber();
    IwmLockIrql = Irql;
    IwmLockDepth = 1;
    IwmLockOwner = KeGetCurrentThread();
    return 0;
}

void
splx(int s)
{
    KIRQL Irql = IwmLockIrql;

    UNREFERENCED_PARAMETER(s);
    ASSERT(IwmLockOwner == KeGetCurrentThread() && IwmLockDepth);
    if (--IwmLockDepth)
        return;
    IwmLockOwner = NULL;
    KeReleaseSpinLock(&IwmLock, Irql);
}

/* Give the lock up completely, for work that needs PASSIVE_LEVEL */
ULONG
IwmDropLock(void)
{
    ULONG Depth;

    if (KeGetCurrentIrql() < DISPATCH_LEVEL)
        return 0;
    Depth = IwmLockDepth;
    IwmLockDepth = 1;
    splx(0);
    return Depth;
}

void
IwmRetakeLock(ULONG Depth)
{
    if (!Depth)
        return;
    splnet();
    IwmLockDepth = Depth;
}

int
tsleep_nsec(const volatile void *Channel, int Priority, const char *Name, uint64_t Nanoseconds)
{
    IWM_SLEEPER Sleeper;
    LARGE_INTEGER Timeout;
    NTSTATUS Status;
    ULONG Depth;

    UNREFERENCED_PARAMETER(Priority);
    UNREFERENCED_PARAMETER(Name);

    Sleeper.Channel = Channel;
    Sleeper.Woken = FALSE;
    KeInitializeEvent(&Sleeper.Event, NotificationEvent, FALSE);
    splnet();
    InsertTailList(&IwmSleepers, &Sleeper.Entry);
    splx(0);

    /* A caller without the lock runs below DISPATCH_LEVEL */
    Depth = IwmDropLock();
    ASSERT(KeGetCurrentIrql() < DISPATCH_LEVEL);
    Timeout.QuadPart = -(LONGLONG)(Nanoseconds / 100);
    Status = KeWaitForSingleObject(&Sleeper.Event, Executive, KernelMode, FALSE,
                                   Nanoseconds == INFSLP ? NULL : &Timeout);
    splnet();
    RemoveEntryList(&Sleeper.Entry);
    if (Sleeper.Woken)
        Status = STATUS_SUCCESS;
    splx(0);
    IwmRetakeLock(Depth);
    return Status == STATUS_SUCCESS ? 0 : EWOULDBLOCK;
}

void
wakeup(const volatile void *Channel)
{
    PLIST_ENTRY Entry;

    splnet();
    for (Entry = IwmSleepers.Flink; Entry != &IwmSleepers; Entry = Entry->Flink)
    {
        IWM_SLEEPER *Sleeper = CONTAINING_RECORD(Entry, IWM_SLEEPER, Entry);

        if (Sleeper->Channel == Channel && !Sleeper->Woken)
        {
            Sleeper->Woken = TRUE;
            KeSetEvent(&Sleeper->Event, IO_NETWORK_INCREMENT, FALSE);
        }
    }
    splx(0);
}

void
DELAY(unsigned int Microseconds)
{
    if (Microseconds >= 1000 && KeGetCurrentIrql() == PASSIVE_LEVEL)
    {
        LARGE_INTEGER Interval;

        Interval.QuadPart = -(LONGLONG)Microseconds * 10;
        KeDelayExecutionThread(KernelMode, FALSE, &Interval);
        return;
    }
    while (Microseconds)
    {
        unsigned int Step = MIN(Microseconds, 50);

        KeStallExecutionProcessor(Step);
        Microseconds -= Step;
    }
}

void *
IwmAlloc(size_t Size)
{
    void *Buffer = ExAllocatePoolWithTag(NonPagedPool, Size ? Size : 1, IWM_TAG);

    if (Buffer)
        RtlZeroMemory(Buffer, Size);
    return Buffer;
}

void
IwmFree(void *Pointer)
{
    if (Pointer)
        ExFreePoolWithTag(Pointer, IWM_TAG);
}

static int
IwmLoadFile(const char *Name, u_char **Buffer, size_t *Size)
{
    WCHAR Path[128];
    UNICODE_STRING PathString;
    OBJECT_ATTRIBUTES Attributes;
    FILE_STANDARD_INFORMATION Info;
    IO_STATUS_BLOCK Iosb;
    LARGE_INTEGER Offset;
    NTSTATUS Status;
    HANDLE File;
    u_char *Data = NULL;

    /* Only the names of other files than firmware come with an extension */
    if (!NT_SUCCESS(RtlStringCbPrintfW(Path, sizeof(Path), L"\\SystemRoot\\System32\\drivers\\iwlwifi\\%S%s",
                                       Name, strchr(Name, '.') ? L"" : L".ucode")))
        return EINVAL;
    RtlInitUnicodeString(&PathString, Path);
    InitializeObjectAttributes(&Attributes, &PathString, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateFile(&File, GENERIC_READ | SYNCHRONIZE, &Attributes, &Iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                          FILE_SHARE_READ, FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
    if (!NT_SUCCESS(Status))
        return EIO;
    Status = ZwQueryInformationFile(File, &Iosb, &Info, sizeof(Info), FileStandardInformation);
    if (NT_SUCCESS(Status) && Info.EndOfFile.QuadPart >= 256 && Info.EndOfFile.QuadPart <= 4 * 1024 * 1024)
        Data = IwmAlloc((size_t)Info.EndOfFile.QuadPart);
    if (Data)
    {
        Offset.QuadPart = 0;
        Status = ZwReadFile(File, NULL, NULL, NULL, &Iosb, Data, (ULONG)Info.EndOfFile.QuadPart, &Offset, NULL);
        if (!NT_SUCCESS(Status) || Iosb.Information != (ULONG_PTR)Info.EndOfFile.QuadPart)
        {
            IwmFree(Data);
            Data = NULL;
        }
    }
    ZwClose(File);
    if (!Data)
        return ENOMEM;
    *Buffer = Data;
    *Size = (size_t)Info.EndOfFile.QuadPart;
    return 0;
}

int
loadfirmware(const char *Name, u_char **Buffer, size_t *Size)
{
    ULONG Depth = IwmDropLock();
    int Error = IwmLoadFile(Name, Buffer, Size);

    IwmRetakeLock(Depth);
    return Error;
}

unsigned int
ieee80211_ieee2mhz(unsigned int Channel, unsigned int Flags)
{
    if (Flags & IEEE80211_CHAN_2GHZ)
        return Channel == 14 ? 2484 : 2407 + Channel * 5;
    return 5000 + Channel * 5;
}

unsigned int
ieee80211_mhz2ieee(unsigned int Frequency, unsigned int Flags)
{
    UNREFERENCED_PARAMETER(Flags);
    if (Frequency == 2484)
        return 14;
    return Frequency < 5000 ? (Frequency - 2407) / 5 : (Frequency - 5000) / 5;
}

uint8_t *
ieee80211_add_rates(uint8_t *Out, const struct ieee80211_rateset *Rates)
{
    uint8_t Count = MIN(Rates->rs_nrates, IEEE80211_RATE_SIZE);

    *Out++ = 1;
    *Out++ = Count;
    memcpy(Out, Rates->rs_rates, Count);
    return Out + Count;
}

uint8_t *
ieee80211_add_xrates(uint8_t *Out, const struct ieee80211_rateset *Rates)
{
    uint8_t Count = Rates->rs_nrates - IEEE80211_RATE_SIZE;

    *Out++ = 50;
    *Out++ = Count;
    memcpy(Out, Rates->rs_rates + IEEE80211_RATE_SIZE, Count);
    return Out + Count;
}
