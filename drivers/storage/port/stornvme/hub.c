/*
 * PROJECT:     LinOS NT storage
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     NVMe controllers that another PCI function hides
 * COPYRIGHT:   Copyright 2026 LinOS NT contributors
 */

#include "hub.h"
#include "intelraid.h"

#define NVME_HUB_TAG            'huvN'
#define NVME_HUB_TRUSTED        256
#define NVME_HUB_WATCH_US       20000
#define NVME_HUB_WATCH_FAST_US  1000

VOID
NvmeHubSetup(_Out_ PNVME_HUB Hub, _In_ PVOID Adapter, _In_ PCSTR Name)
{
    RtlZeroMemory(Hub, sizeof(*Hub));
    Hub->Adapter = Adapter;
    Hub->Name = Name;
}

BOOLEAN
NvmeHubAdd(_Inout_ PNVME_HUB Hub, _In_ PUCHAR Registers, _In_ ULONG RegisterLength)
{
    PNVME_DEVICE_EXTENSION Device;
    PVOID Memory = NULL;
    ULONG Needed;

    if (Hub->Count >= NVME_HUB_MAX)
        return FALSE;
    if (StorPortAllocatePool(Hub->Adapter, sizeof(*Device), NVME_HUB_TAG, &Memory) != STOR_STATUS_SUCCESS)
        return FALSE;

    Device = (PNVME_DEVICE_EXTENSION)Memory;
    RtlZeroMemory(Device, sizeof(*Device));
    Device->Adapter = Hub->Adapter;
    Device->Hidden = TRUE;
    Device->Bar0 = Registers;
    Needed = NvmePrepareController(Device, RegisterLength, 1);
    if (Needed == 0)
    {
        StorPortFreePool(Hub->Adapter, Device);
        return FALSE;
    }

    Hub->MemoryNeeded[Hub->Count] = Needed;
    Hub->MemorySize += Needed;
    Hub->Controllers[Hub->Count++] = Device;
    return TRUE;
}

/* Uncached is page aligned and MemorySize long. A controller that does not start keeps its path but has no disk. */
VOID
NvmeHubAttach(_Inout_ PNVME_HUB Hub, _In_ PUCHAR Uncached)
{
    ULONG Index;

    ASSERT(((ULONG_PTR)Uncached & (PAGE_SIZE - 1)) == 0);
    for (Index = 0; Index < Hub->Count; Index++)
    {
        PNVME_DEVICE_EXTENSION Device = Hub->Controllers[Index];

        Device->PathId = (UCHAR)(Hub->FirstPath + Index);
        if (!NvmeAttachMemory(Device, Uncached, Hub->MemoryNeeded[Index]))
            DPRINT1("%s: controller %lu did not start\n", Hub->Name, Index);
        Uncached += Hub->MemoryNeeded[Index];
    }

    if (Hub->Count != 0 && StorPortInitializeTimer(Hub->Adapter, &Hub->WatchTimer) != STOR_STATUS_SUCCESS)
        Hub->WatchTimer = NULL;
}

ULONG
NvmeHubTransferLimit(_In_ PNVME_HUB Hub)
{
    ULONG Limit = NVME_MAX_TRANSFER;
    ULONG Index;

    for (Index = 0; Index < Hub->Count; Index++)
    {
        if (Hub->Controllers[Index]->ControllerStarted)
            Limit = min(Limit, Hub->Controllers[Index]->MaximumTransferLength);
    }
    return Limit;
}

/* A member of a RAID volume stays invisible; so does a disk whose metadata block cannot be read. */
static
VOID
NvmeHubHideRaidMembers(_In_ PNVME_HUB Hub, _In_ PNVME_DEVICE_EXTENSION Device)
{
    ULONG Index;

    for (Index = 0; Index < Device->NamespaceCount; Index++)
    {
        PNVME_NAMESPACE Namespace = &Device->Namespaces[Index];

        if (!Namespace->Ready || Namespace->Blocks <= INTEL_RAID_BLOCKS_FROM_END)
            continue;
        if (!NvmeReadBlockEarly(Device, Namespace, Namespace->Blocks - INTEL_RAID_BLOCKS_FROM_END))
        {
            DPRINT1("%s: '%s' is hidden, its RAID metadata block could not be read\n", Hub->Name, Device->Model);
            Namespace->Ready = FALSE;
        }
        else if (IntelRaidIsMember((const UCHAR *)Device->IdentifyBuffer))
        {
            DPRINT1("%s: '%s' is hidden, it belongs to an Intel RAID volume\n", Hub->Name, Device->Model);
            Namespace->Ready = FALSE;
        }
    }
}

static
VOID
NvmeHubGoLive(_In_ PNVME_DEVICE_EXTENSION Device)
{
    NVME_LOCK Lock;

    Device->LineMasked = FALSE;
    NvmeWriteRegister(Device, NVME_REG_INTMC, 0xFFFFFFFF);
    NvmeAcquireLock(Device, 0, &Lock);
    NvmeArmAerLocked(Device);
    NvmeKickSmartLocked(Device);
    NvmeReleaseLock(Device, &Lock);
}

/* Runs inside HwInitialize. MessageCount is what the adapter was given, 0 for a wired interrupt. */
VOID
NvmeHubInitialize(_Inout_ PNVME_HUB Hub, _In_ ULONG MessageCount)
{
    ULONG Index;

    for (Index = 0; Index < Hub->Count; Index++)
    {
        PNVME_DEVICE_EXTENSION Device = Hub->Controllers[Index];

        if (!Device->ControllerStarted)
            continue;

        Device->MessageInterrupts = MessageCount != 0;
        Device->MessageCount = MessageCount != 0 ? 1 : 0;
        /* The first message is the hiding function's own. */
        Device->SharedMessage = MessageCount > 1 ? 1 + Index % (MessageCount - 1) : 0;
        StorPortInitializeDpc(Hub->Adapter, &Device->AdminQueue.Dpc, NvmeAdminDpc);
        StorPortInitializeDpc(Hub->Adapter, &Device->IoQueues[0].Dpc, NvmeIoQueueDpc);

        /* Interrupts stay out until the polled part is over. */
        if (!NvmeCreateIoQueues(Device))
        {
            DPRINT1("%s: controller %lu has no I/O queue\n", Hub->Name, Index);
            continue;
        }
        NvmeHubHideRaidMembers(Hub, Device);
        Device->InHwInitialize = TRUE;
        Device->InterruptsLive = TRUE;
        NvmeHubGoLive(Device);
        Device->InHwInitialize = FALSE;
    }
}

PNVME_DEVICE_EXTENSION
NvmeHubFind(_In_ PNVME_HUB Hub, _In_ ULONG PathId)
{
    if (PathId < Hub->FirstPath || PathId - Hub->FirstPath >= Hub->Count)
        return NULL;
    return Hub->Controllers[PathId - Hub->FirstPath];
}

static HW_TIMER_EX NvmeHubWatch;

static
VOID
NvmeHubArmWatch(_Inout_ PNVME_HUB Hub)
{
    ULONG Delay;

    if (Hub->WatchTimer == NULL || Hub->Interrupts >= NVME_HUB_TRUSTED)
        return;
    if (InterlockedCompareExchange(&Hub->WatchArmed, 1, 0) != 0)
        return;
    Delay = (Hub->Interrupts == 0 && Hub->Rescued != 0) ? NVME_HUB_WATCH_FAST_US : NVME_HUB_WATCH_US;
    if (StorPortRequestTimer(Hub->Adapter, Hub->WatchTimer, NvmeHubWatch, Hub, Delay, 0) != STOR_STATUS_SUCCESS)
        InterlockedExchange(&Hub->WatchArmed, 0);
}

static
VOID
NTAPI
NvmeHubWatch(_In_ PVOID DeviceExtension, _In_opt_ PVOID Context)
{
    PNVME_HUB Hub = (PNVME_HUB)Context;
    BOOLEAN Waiting = FALSE;
    ULONG Index;
    ULONG Slot;

    UNREFERENCED_PARAMETER(DeviceExtension);

    InterlockedExchange(&Hub->WatchArmed, 0);
    for (Index = 0; Index < Hub->Count; Index++)
    {
        PNVME_DEVICE_EXTENSION Device = Hub->Controllers[Index];
        PNVME_QUEUE Queue = &Device->IoQueues[0];

        if (!Device->ControllerStarted || !Queue->Created || !Device->InterruptsLive)
            continue;
        if (Hub->Interrupts == 0 && NVME_COMPLETION_PHASE(&Queue->Cq[Queue->CqHead]) == Queue->Phase)
        {
            if (Hub->Rescued++ == 0)
                DPRINT1("%s: a request finished without an interrupt, completions are polled\n", Hub->Name);
        }
        NvmeDrainAdminQueue(Device);
        NvmeDrainIoQueue(Device, Queue);
        for (Slot = 0; Slot < Queue->Entries && !Waiting; Slot++)
            Waiting = Queue->Outstanding[Slot] != NULL;
    }
    if (Waiting)
        NvmeHubArmWatch(Hub);
}

VOID
NvmeHubStartIo(_Inout_ PNVME_HUB Hub, _In_ PNVME_DEVICE_EXTENSION Device, _In_ PSCSI_REQUEST_BLOCK Srb)
{
    NvmeHwStartIo(Device, Srb);
    NvmeHubArmWatch(Hub);
}

static
VOID
NvmeHubCountInterrupt(_Inout_ PNVME_HUB Hub)
{
    if (Hub->Interrupts < NVME_HUB_TRUSTED)
        InterlockedIncrement(&Hub->Interrupts);
}

/* The wired interrupt, under the adapter's interrupt lock. */
BOOLEAN
NvmeHubInterrupt(_Inout_ PNVME_HUB Hub)
{
    BOOLEAN Handled = FALSE;
    ULONG Index;

    for (Index = 0; Index < Hub->Count; Index++)
    {
        if (NvmeHwInterrupt(Hub->Controllers[Index]))
            Handled = TRUE;
    }
    if (Handled)
        NvmeHubCountInterrupt(Hub);
    return Handled;
}

BOOLEAN
NvmeHubMessage(_Inout_ PNVME_HUB Hub, _In_ ULONG MessageId)
{
    BOOLEAN Handled = FALSE;
    ULONG Index;

    for (Index = 0; Index < Hub->Count; Index++)
    {
        PNVME_DEVICE_EXTENSION Device = Hub->Controllers[Index];

        /* Each hidden controller sees a single message, its number 0. */
        if (Device->MessageInterrupts && Device->SharedMessage == MessageId && NvmeHwMSInterrupt(Device, 0))
            Handled = TRUE;
    }
    if (Handled)
        NvmeHubCountInterrupt(Hub);
    return Handled;
}

VOID
NvmeHubStop(_Inout_ PNVME_HUB Hub)
{
    ULONG Index;

    for (Index = 0; Index < Hub->Count; Index++)
    {
        if (Hub->Controllers[Index]->ControllerStarted)
            NvmeShutdownController(Hub->Controllers[Index]);
    }
}

VOID
NvmeHubRestart(_Inout_ PNVME_HUB Hub)
{
    ULONG Index;

    for (Index = 0; Index < Hub->Count; Index++)
    {
        PNVME_DEVICE_EXTENSION Device = Hub->Controllers[Index];

        if (!Device->InterruptsLive)
            continue;
        if (NvmeStartController(Device, FALSE) && NvmeCreateIoQueues(Device))
            NvmeHubGoLive(Device);
        else
            DPRINT1("%s: controller %lu did not come back\n", Hub->Name, Index);
    }
}
