/*
 * PROJECT:     LinOS NT storage
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     NVMe controllers that another PCI function hides
 * COPYRIGHT:   Copyright 2026 LinOS NT contributors
 */

#pragma once

#include "stornvme.h"

/*
 * Intel puts NVMe controllers out of sight of a plain PCI scan in two ways:
 * behind a Volume Management Device, or inside BAR5 of the SATA function in
 * RAID mode. Either way one Storport adapter has to drive several controllers.
 * Each one answers on its own path, starting at FirstPath.
 */
#define NVME_HUB_MAX        8

typedef struct _NVME_HUB
{
    PVOID Adapter;
    PCSTR Name;
    ULONG Count;
    ULONG FirstPath;
    ULONG MemorySize;
    ULONG MemoryNeeded[NVME_HUB_MAX];
    PNVME_DEVICE_EXTENSION Controllers[NVME_HUB_MAX];
    /* Interrupts of these controllers travel a way that cannot be verified on every machine; a timer looks after
     * outstanding requests until enough interrupts have arrived. */
    PVOID WatchTimer;
    volatile LONG WatchArmed;
    volatile LONG Interrupts;
    ULONG Rescued;
} NVME_HUB, *PNVME_HUB;

VOID NvmeHubSetup(_Out_ PNVME_HUB Hub, _In_ PVOID Adapter, _In_ PCSTR Name);
BOOLEAN NvmeHubAdd(_Inout_ PNVME_HUB Hub, _In_ PUCHAR Registers, _In_ ULONG RegisterLength);
VOID NvmeHubAttach(_Inout_ PNVME_HUB Hub, _In_ PUCHAR Uncached);
ULONG NvmeHubTransferLimit(_In_ PNVME_HUB Hub);
VOID NvmeHubInitialize(_Inout_ PNVME_HUB Hub, _In_ ULONG MessageCount);
PNVME_DEVICE_EXTENSION NvmeHubFind(_In_ PNVME_HUB Hub, _In_ ULONG PathId);
VOID NvmeHubStartIo(_Inout_ PNVME_HUB Hub, _In_ PNVME_DEVICE_EXTENSION Device, _In_ PSCSI_REQUEST_BLOCK Srb);
BOOLEAN NvmeHubInterrupt(_Inout_ PNVME_HUB Hub);
BOOLEAN NvmeHubMessage(_Inout_ PNVME_HUB Hub, _In_ ULONG MessageId);
VOID NvmeHubStop(_Inout_ PNVME_HUB Hub);
VOID NvmeHubRestart(_Inout_ PNVME_HUB Hub);
