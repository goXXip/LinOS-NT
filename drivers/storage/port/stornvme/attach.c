/*
 * PROJECT:     LiberNT Storport NVMe miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Controller limits, queue memory and early reads, for every way to reach a controller
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include "stornvme.h"

static
VOID
NvmeQueueBytes(_In_ PNVME_DEVICE_EXTENSION Device, _Out_ PULONG SqBytes, _Out_ PULONG CqBytes)
{
    *SqBytes = (ULONG)ROUND_TO_PAGES(Device->MaxQueueEntries << Device->IoSqEntryShift);
    *CqBytes = (ULONG)ROUND_TO_PAGES(Device->MaxQueueEntries * sizeof(NVME_COMPLETION));
}

/* Reads the controller's limits and returns the shared memory it needs, or 0 when it cannot be driven. */
ULONG
NvmePrepareController(_In_ PNVME_DEVICE_EXTENSION Device, _In_ ULONG RegisterLength, _In_ ULONG QueueLimit)
{
    ULONG CapLow;
    ULONG CapHigh;
    ULONG QueueCapacity;
    ULONG IoEntries;
    ULONG Processors;
    ULONG SqBytes;
    ULONG CqBytes;

    ASSERT(QueueLimit != 0 && QueueLimit <= NVME_MAX_IO_QUEUES);

    CapLow = NvmeReadRegister(Device, NVME_REG_CAP);
    CapHigh = NvmeReadRegister(Device, NVME_REG_CAP + 4);
    if (CapLow == MAXULONG && CapHigh == MAXULONG)
    {
        DPRINT1("stornvme: the controller registers read all ones\n");
        return 0;
    }
    Device->Version = NvmeReadRegister(Device, NVME_REG_VS);
    Device->DoorbellStride = 4 << NVME_CAP_HIGH_DSTRD(CapHigh);
    if ((NVME_CAP_HIGH_CSS(CapHigh) & 1) == 0 ||
        NVME_CAP_HIGH_MPSMIN(CapHigh) > PAGE_SHIFT - 12 ||
        NVME_CAP_HIGH_MPSMAX(CapHigh) < PAGE_SHIFT - 12)
    {
        DPRINT1("stornvme: controller does not support the NVM command set with %lu-byte pages\n", PAGE_SIZE);
        return 0;
    }

    /* CAP.TO is in 500 ms units; keep a floor for controllers reporting 0. */
    Device->TimeoutMilliseconds = NVME_CAP_LOW_TO(CapLow) * 500;
    if (Device->TimeoutMilliseconds < 1000)
        Device->TimeoutMilliseconds = 1000;
    if (Device->TimeoutMilliseconds > 30000)
        Device->TimeoutMilliseconds = 30000;

    QueueCapacity = NVME_CAP_LOW_MQES(CapLow) + 1;
    if (QueueCapacity < 2)
    {
        DPRINT1("stornvme: controller queue capacity is too small\n");
        return 0;
    }
    Device->AdminQueue.Entries = min(NVME_ADMIN_QUEUE_ENTRIES, QueueCapacity);
    IoEntries = min(NVME_IO_QUEUE_ENTRIES, QueueCapacity);
    Device->IoSqEntryShift = (Device->Quirks & NVME_QUIRK_128_BYTE_IO_SQES) ? NVME_SQES_128_BYTES : NVME_SQES_STANDARD;
    Device->IoCommandIdBase = 0;
    if (Device->Quirks & NVME_QUIRK_SHARED_COMMAND_IDS)
    {
        /* Identifiers stay unique across the admin queue and the one I/O queue, below the I/O queue size. */
        Device->IoCommandIdBase = NVME_ADMIN_QUEUE_ENTRIES;
        IoEntries = max(IoEntries, Device->IoCommandIdBase + 2);
    }
    ASSERT(IoEntries <= NVME_IO_QUEUE_ENTRIES);
    ASSERT(Device->IoCommandIdBase + 1 < IoEntries);
    Device->MaxQueueEntries = IoEntries;

    /* One I/O queue pair per processor, bounded by the doorbell window. */
    Processors = KeQueryActiveProcessorCount(NULL);
    if (Processors == 0)
        Processors = 1;
    Device->IoQueueCount = min(Processors, QueueLimit);
    if (Device->Quirks & NVME_QUIRK_SHARED_COMMAND_IDS)
        Device->IoQueueCount = 1;
    while (Device->IoQueueCount > 1 &&
           RegisterLength < NVME_CQ_DOORBELL(Device->DoorbellStride, Device->IoQueueCount) + sizeof(ULONG))
    {
        Device->IoQueueCount--;
    }
    if (RegisterLength < NVME_CQ_DOORBELL(Device->DoorbellStride, 1) + sizeof(ULONG))
    {
        DPRINT1("stornvme: BAR0 is too small for queue doorbells\n");
        return 0;
    }

    NvmeQueueBytes(Device, &SqBytes, &CqBytes);
    return PAGE_SIZE +                                  /* admin SQ */
           PAGE_SIZE +                                  /* admin CQ */
           Device->IoQueueCount * (SqBytes + CqBytes) +
           PAGE_SIZE +                                  /* identify/scratch */
           PAGE_SIZE;                                   /* SMART log */
}

/* Lays the queues out in the shared memory and starts the controller. */
BOOLEAN
NvmeAttachMemory(_In_ PNVME_DEVICE_EXTENSION Device, _In_ PUCHAR Uncached, _In_ ULONG UncachedSize)
{
    STOR_PHYSICAL_ADDRESS Physical;
    ULONG SqBytes;
    ULONG CqBytes;
    ULONG Length;
    ULONG Offset;
    ULONG Index;

    NvmeQueueBytes(Device, &SqBytes, &CqBytes);
    RtlZeroMemory(Uncached, UncachedSize);
    Device->UncachedBase = Uncached;
    Device->UncachedSize = UncachedSize;
    Physical = StorPortGetPhysicalAddress(Device->Adapter, NULL, Uncached, &Length);
    Device->UncachedPhysical = (ULONGLONG)Physical.QuadPart;
    if (Device->UncachedPhysical == 0 || (Device->UncachedPhysical & (PAGE_SIZE - 1)) != 0)
        return FALSE;

    Offset = 0;
    Device->AdminQueue.Sq = (PNVME_COMMAND)(Uncached + Offset);
    Device->AdminQueue.SqPhysical = Device->UncachedPhysical + Offset;
    Offset += PAGE_SIZE;
    Device->AdminQueue.Cq = (PNVME_COMPLETION)(Uncached + Offset);
    Device->AdminQueue.CqPhysical = Device->UncachedPhysical + Offset;
    Offset += PAGE_SIZE;
    for (Index = 0; Index < Device->IoQueueCount; Index++)
    {
        PNVME_QUEUE Queue = &Device->IoQueues[Index];

        Queue->Sq = (PNVME_COMMAND)(Uncached + Offset);
        Queue->SqPhysical = Device->UncachedPhysical + Offset;
        Offset += SqBytes;
        Queue->Cq = (PNVME_COMPLETION)(Uncached + Offset);
        Queue->CqPhysical = Device->UncachedPhysical + Offset;
        Offset += CqBytes;
        Queue->Entries = Device->MaxQueueEntries;
        Queue->SqEntryShift = Device->IoSqEntryShift;
        Queue->CommandIdBase = Device->IoCommandIdBase;
    }
    Device->IdentifyBuffer = Uncached + Offset;
    Device->IdentifyPhysical = Device->UncachedPhysical + Offset;
    Offset += PAGE_SIZE;
    Device->SmartLog = (PNVME_SMART_LOG)(Uncached + Offset);
    Device->SmartLogPhysical = Device->UncachedPhysical + Offset;
    ASSERT(Offset + PAGE_SIZE <= UncachedSize);

    Device->AdminQueue.QueueId = 0;
    Device->AdminQueue.Vector = 0;
    Device->AdminQueue.SqEntryShift = NVME_SQES_STANDARD;
    Device->AdminQueue.CommandIdBase = 0;
    ASSERT(Device->IoCommandIdBase == 0 || Device->AdminQueue.Entries <= Device->IoCommandIdBase);
    Device->AdminQueue.Phase = 1;
    Device->AdminQueue.SqDoorbell = NVME_SQ_DOORBELL(Device->DoorbellStride, 0);
    Device->AdminQueue.CqDoorbell = NVME_CQ_DOORBELL(Device->DoorbellStride, 0);

    return NvmeStartController(Device, TRUE);
}

/*
 * Reads one block into the identify page by polling the first I/O queue. Only
 * for the time between creating the queues and letting interrupts in.
 */
BOOLEAN
NvmeReadBlockEarly(_In_ PNVME_DEVICE_EXTENSION Device, _In_ PNVME_NAMESPACE Namespace, _In_ ULONGLONG Lba)
{
    PNVME_QUEUE Queue = &Device->IoQueues[0];
    PNVME_COMPLETION Completion;
    NVME_COMMAND Command;
    USHORT Status;
    ULONG Waited;

    ASSERT(!Device->InterruptsLive);
    if (!Queue->Created || Device->Transport || Namespace->ProtectionType != 0 || Namespace->BlockSize > PAGE_SIZE ||
        Lba >= Namespace->Blocks)
    {
        return FALSE;
    }

    RtlZeroMemory(Device->IdentifyBuffer, PAGE_SIZE);
    RtlZeroMemory(&Command, sizeof(Command));
    NVME_COMMAND_SET_OPCODE(&Command, NVME_NVM_READ, 0);
    Command.CDW0 = (Command.CDW0 & 0xFFFF) | (Queue->CommandIdBase << 16);
    Command.NSID = Namespace->Nsid;
    Command.PRP1 = Device->IdentifyPhysical;
    Command.CDW10 = (ULONG)Lba;
    Command.CDW11 = (ULONG)(Lba >> 32);

    *NvmeSqEntry(Queue, Queue->SqTail) = Command;
    KeMemoryBarrier();
    Queue->SqTail = (Queue->SqTail + 1) % Queue->Entries;
    NvmeWriteRegister(Device, Queue->SqDoorbell, Queue->SqTail);

    Completion = &Queue->Cq[Queue->CqHead];
    for (Waited = 0; NVME_COMPLETION_PHASE(Completion) != Queue->Phase; Waited++)
    {
        if (Waited >= Device->TimeoutMilliseconds * 10)
        {
            DPRINT1("stornvme: early read of block %I64u timed out\n", Lba);
            return FALSE;
        }
        StorPortStallExecution(100);
    }
    KeMemoryBarrier();
    Status = NVME_COMPLETION_STATUS(Completion);
    Queue->SqHead = NVME_COMPLETION_SQ_HEAD(Completion);
    Queue->CqHead = (Queue->CqHead + 1) % Queue->Entries;
    if (Queue->CqHead == 0)
        Queue->Phase ^= 1;
    NvmeWriteRegister(Device, Queue->CqDoorbell, Queue->CqHead);
    if (Status != 0)
        DPRINT1("stornvme: early read of block %I64u failed, status 0x%04x\n", Lba, Status);
    return Status == 0;
}
