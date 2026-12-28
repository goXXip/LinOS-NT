/*
 * PROJECT:     LinOS NT polled network adapter drivers
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Buffer handling shared by the simple adapter drivers
 * COPYRIGHT:   Copyright 2026 LinOS contributors
 */

#include "simplenic.h"

/* Rings of the adapters need up to 4 KB alignment */
#define SIMPLENIC_ALIGN 0x1000
#define SIMPLENIC_CONTEXT_SIZE ((sizeof(SIMPLENIC) + SIMPLENIC_ALIGN - 1) & ~(SIMPLENIC_ALIGN - 1))
#define SIMPLENIC_MEMORY_SIZE \
    (SIMPLENIC_ALIGN + SIMPLENIC_CONTEXT_SIZE + SIMPLENIC_RING_SIZE + \
     (SIMPLENIC_RX_COUNT + SIMPLENIC_TX_COUNT) * SIMPLENIC_BUFFER_SIZE)

static const SIMPLENIC_OPS *SimpleNicFindOps(_In_ USHORT VendorId, _In_ USHORT DeviceId);

static
ULONG64
SimpleNicPhysical(
    _In_ PVOID Address)
{
    return (ULONG64)KdNetExtensibilityImports->GetPhysicalAddress(Address).QuadPart;
}

BOOLEAN
SimpleNicValidAddress(
    _In_reads_(MAC_ADDRESS_SIZE) const UCHAR *Address)
{
    ULONG i;
    UCHAR Any = 0;

    for (i = 0; i < MAC_ADDRESS_SIZE; i++)
        Any |= Address[i];

    return Any && !(Address[0] & 1);
}

VOID
SimpleNicReadConfig(
    _In_ PSIMPLENIC Nic,
    _In_ ULONG Offset,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    PDEBUG_DEVICE_DESCRIPTOR Device = Nic->KdNet->Device;

    KdNetExtensibilityImports->GetPciDataByOffset(Device->Bus, Device->Slot, Buffer, Offset, Length);
}

VOID
SimpleNicSetLink(
    _Inout_ PSIMPLENIC Nic,
    _In_ ULONG Speed,
    _In_ BOOLEAN FullDuplex)
{
    if (Speed)
    {
        Nic->KdNet->LinkSpeed = Speed;
        Nic->KdNet->LinkDuplex = FullDuplex;
    }
    *Nic->KdNet->LinkState = Speed != 0;
}

static
NTSTATUS
NTAPI
SimpleNicInitializeController(
    _In_ PKDNET_SHARED_DATA KdNet)
{
    PDEBUG_DEVICE_DESCRIPTOR Device = KdNet->Device;
    PSIMPLENIC Nic = KdNet->Hardware;
    UCHAR Address[MAC_ADDRESS_SIZE];
    PCI_COMMON_HEADER Config;
    PUCHAR Base = NULL, Memory;
    USHORT Command;
    NTSTATUS Status;
    ULONG i;

    for (i = 0; i < MAXIMUM_DEBUG_BARS && !Base; i++)
    {
        if (Device->BaseAddress[i].Valid && Device->BaseAddress[i].Type == CmResourceTypeMemory)
            Base = Device->BaseAddress[i].TranslatedAddress;
    }
    if (!Base)
        return STATUS_NO_SUCH_DEVICE;

    for (i = 0; i < SIMPLENIC_MEMORY_SIZE; i += sizeof(ULONG))
        *(volatile ULONG *)((PUCHAR)KdNet->Hardware + i) = 0;

    KdNetExtensibilityImports->GetPciDataByOffset(Device->Bus, Device->Slot, &Config, 0, PCI_COMMON_HDR_LENGTH);
    Nic->KdNet = KdNet;
    Nic->Base = Base;
    Nic->DeviceId = Config.DeviceID;
    Nic->Revision = Config.RevisionID;
    Nic->SubVendorId = Config.u.type0.SubVendorID;
    Nic->SubDeviceId = Config.u.type0.SubSystemID;
    Nic->Ops = SimpleNicFindOps(Config.VendorID, Config.DeviceID);
    if (!Nic->Ops)
        return STATUS_NOT_SUPPORTED;

    /* Align the address the adapter sees */
    Memory = (PUCHAR)KdNet->Hardware + SIMPLENIC_CONTEXT_SIZE;
    Memory += (SIMPLENIC_ALIGN - (ULONG)(SimpleNicPhysical(Memory) & (SIMPLENIC_ALIGN - 1))) & (SIMPLENIC_ALIGN - 1);
    Nic->Ring = Memory;
    Nic->RingPhysical = SimpleNicPhysical(Memory);
    Nic->RxBuffers = Memory + SIMPLENIC_RING_SIZE;
    Nic->RxPhysical = Nic->RingPhysical + SIMPLENIC_RING_SIZE;
    Nic->TxBuffers = Nic->RxBuffers + SIMPLENIC_RX_COUNT * SIMPLENIC_BUFFER_SIZE;
    Nic->TxPhysical = Nic->RxPhysical + SIMPLENIC_RX_COUNT * SIMPLENIC_BUFFER_SIZE;

    /* These adapters take only one upper half for all of their addresses */
    if ((Nic->RingPhysical >> 32) !=
        ((Nic->TxPhysical + SIMPLENIC_TX_COUNT * SIMPLENIC_BUFFER_SIZE - 1) >> 32))
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Command = Config.Command | PCI_ENABLE_MEMORY_SPACE | PCI_ENABLE_BUS_MASTER;
    KdNetExtensibilityImports->SetPciDataByOffset(Device->Bus, Device->Slot, &Command,
                                                  FIELD_OFFSET(PCI_COMMON_HEADER, Command), sizeof(Command));

    *KdNet->LinkState = 0;
    Status = Nic->Ops->Start(Nic, Address);
    if (!NT_SUCCESS(Status))
        return Status;

    for (i = 0; i < MAC_ADDRESS_SIZE; i++)
        KdNet->TargetMacAddress[i] = Address[i];
    Nic->Started = TRUE;
    Nic->Ops->UpdateLink(Nic);
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
SimpleNicShutdownController(
    _In_ PVOID Context)
{
    PSIMPLENIC Nic = Context;
    ULONG i, Index;

    if (!Nic->Started)
        return;

    for (i = 0; i < 1000; i++)
    {
        for (Index = 0; Index < SIMPLENIC_TX_COUNT; Index++)
        {
            if (Nic->TxSubmitted[Index] && Nic->Ops->TransmitBusy(Nic, Index))
                break;
        }
        if (Index == SIMPLENIC_TX_COUNT)
            break;
        NicStall(10);
    }

    Nic->Started = FALSE;
    Nic->Ops->Stop(Nic);
    *Nic->KdNet->LinkState = 0;
}

static
VOID
SimpleNicRelease(
    _Inout_ PSIMPLENIC Nic,
    _In_ ULONG Index)
{
    Nic->RxReleased[Index] = TRUE;
    while (Nic->RxReleased[Nic->RxRelease])
    {
        Nic->RxReleased[Nic->RxRelease] = FALSE;
        Nic->Ops->Rearm(Nic, Nic->RxRelease);
        Nic->RxRelease = (Nic->RxRelease + 1) % SIMPLENIC_RX_COUNT;
    }
}

static
NTSTATUS
NTAPI
SimpleNicGetRxPacket(
    _In_ PVOID Context,
    _Out_ PULONG Handle,
    _Out_ PVOID *Packet,
    _Out_ PULONG Length)
{
    PSIMPLENIC Nic = Context;
    SIMPLENIC_RECEIVE Result;
    ULONG Index, Count, Size;

    for (Count = 0; Count < SIMPLENIC_RX_COUNT; Count++)
    {
        /* A full circle of frames that the caller still holds */
        if (((Nic->RxNext + 1) % SIMPLENIC_RX_COUNT) == Nic->RxRelease)
            break;

        Index = Nic->RxNext;
        Size = 0;
        Result = Nic->Ops->Receive(Nic, Index, &Size);
        if (Result == SimpleNicNoFrame)
            break;

        Nic->RxNext = (Index + 1) % SIMPLENIC_RX_COUNT;
        if (Result == SimpleNicFrame && Size >= 14 && Size <= SIMPLENIC_BUFFER_SIZE)
        {
            Nic->RxLength[Index] = (USHORT)Size;
            *Handle = Index;
            *Packet = Nic->RxBuffers + Index * SIMPLENIC_BUFFER_SIZE;
            *Length = Size;
            return STATUS_SUCCESS;
        }

        SimpleNicRelease(Nic, Index);
    }

    if ((Nic->LinkPoll++ & 0x7F) == 0)
        Nic->Ops->UpdateLink(Nic);

    return STATUS_IO_TIMEOUT;
}

static
VOID
NTAPI
SimpleNicReleaseRxPacket(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    ULONG Index = Handle & ~HANDLE_FLAGS;

    if (Index < SIMPLENIC_RX_COUNT)
        SimpleNicRelease(Context, Index);
}

static
NTSTATUS
NTAPI
SimpleNicGetTxPacket(
    _In_ PVOID Context,
    _Out_ PULONG Handle)
{
    PSIMPLENIC Nic = Context;
    ULONG Index = Nic->TxNext;

    /* The buffer after this one stays free, so that a full ring never looks like an empty one */
    if ((Nic->TxSubmitted[Index] && Nic->Ops->TransmitBusy(Nic, Index)) ||
        (Nic->TxSubmitted[(Index + 1) % SIMPLENIC_TX_COUNT] &&
         Nic->Ops->TransmitBusy(Nic, (Index + 1) % SIMPLENIC_TX_COUNT)))
    {
        return STATUS_IO_TIMEOUT;
    }

    Nic->TxSubmitted[Index] = FALSE;
    Nic->TxSubmitted[(Index + 1) % SIMPLENIC_TX_COUNT] = FALSE;
    Nic->TxNext = (Index + 1) % SIMPLENIC_TX_COUNT;
    *Handle = Index | TRANSMIT_HANDLE;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
SimpleNicSendTxPacket(
    _In_ PVOID Context,
    _In_ ULONG Handle,
    _In_ ULONG Length)
{
    PSIMPLENIC Nic = Context;
    ULONG Index = Handle & ~HANDLE_FLAGS, i;
    PUCHAR Buffer;

    if (!(Handle & TRANSMIT_HANDLE) || Index >= SIMPLENIC_TX_COUNT || Length > SIMPLENIC_MAX_FRAME)
        return STATUS_INVALID_PARAMETER;

    Buffer = Nic->TxBuffers + Index * SIMPLENIC_BUFFER_SIZE;
    while (Length < SIMPLENIC_MIN_FRAME)
        Buffer[Length++] = 0;

    KeMemoryBarrier();
    Nic->TxSubmitted[Index] = TRUE;
    Nic->Ops->Transmit(Nic, Index, Length);

    if (Handle & TRANSMIT_ASYNC)
        return STATUS_SUCCESS;

    for (i = 0; i < 10000; i++)
    {
        if (!Nic->Ops->TransmitBusy(Nic, Index))
            return STATUS_SUCCESS;
        NicStall(10);
    }

    return STATUS_IO_TIMEOUT;
}

static
PVOID
NTAPI
SimpleNicGetPacketAddress(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PSIMPLENIC Nic = Context;
    ULONG Index = Handle & ~HANDLE_FLAGS;

    if (Handle & TRANSMIT_HANDLE)
        return Index < SIMPLENIC_TX_COUNT ? Nic->TxBuffers + Index * SIMPLENIC_BUFFER_SIZE : NULL;

    return Index < SIMPLENIC_RX_COUNT ? Nic->RxBuffers + Index * SIMPLENIC_BUFFER_SIZE : NULL;
}

static
ULONG
NTAPI
SimpleNicGetPacketLength(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PSIMPLENIC Nic = Context;
    ULONG Index = Handle & ~HANDLE_FLAGS;

    if (Handle & TRANSMIT_HANDLE)
        return SIMPLENIC_MAX_FRAME;

    return Index < SIMPLENIC_RX_COUNT ? Nic->RxLength[Index] : 0;
}

static
ULONG
NTAPI
SimpleNicGetHardwareContextSize(
    _In_ PDEBUG_DEVICE_DESCRIPTOR Device)
{
    UNREFERENCED_PARAMETER(Device);

    return SIMPLENIC_MEMORY_SIZE;
}

static
const SIMPLENIC_OPS *
SimpleNicFindOps(
    _In_ USHORT VendorId,
    _In_ USHORT DeviceId)
{
    if (VendorId == 0x1969)
        return AtherosFindOps(DeviceId);
    if (VendorId == 0x10DE)
        return NforceFindOps(DeviceId);

    return NULL;
}

BOOLEAN
BasicNicBindSimple(
    _Inout_ PDEBUG_DEVICE_DESCRIPTOR Device,
    _Inout_ PKDNET_EXTENSIBILITY_EXPORTS Exports)
{
    if (!SimpleNicFindOps(Device->VendorID, Device->DeviceID))
        return FALSE;

    Exports->KdInitializeController = SimpleNicInitializeController;
    Exports->KdShutdownController = SimpleNicShutdownController;
    Exports->KdGetRxPacket = SimpleNicGetRxPacket;
    Exports->KdReleaseRxPacket = SimpleNicReleaseRxPacket;
    Exports->KdGetTxPacket = SimpleNicGetTxPacket;
    Exports->KdSendTxPacket = SimpleNicSendTxPacket;
    Exports->KdGetPacketAddress = SimpleNicGetPacketAddress;
    Exports->KdGetPacketLength = SimpleNicGetPacketLength;
    Exports->KdGetHardwareContextSize = SimpleNicGetHardwareContextSize;
    Device->Memory.Length = SIMPLENIC_MEMORY_SIZE;
    return TRUE;
}
