/*
 * PROJECT:     LinOS NT polled network adapter drivers
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Buffer handling shared by the simple adapter drivers
 * COPYRIGHT:   Copyright 2026 LinOS contributors
 */

#pragma once

#define NOEXTAPI
#include <ntifs.h>
#include <kdnetextensibility.h>
#include "basicnic.h"

#define SIMPLENIC_RX_COUNT      256
#define SIMPLENIC_TX_COUNT      32
#define SIMPLENIC_BUFFER_SIZE   2048
#define SIMPLENIC_RING_SIZE     0x4000
#define SIMPLENIC_MAX_FRAME     1514
#define SIMPLENIC_MIN_FRAME     60
#define SIMPLENIC_CRC_SIZE      4

typedef enum _SIMPLENIC_RECEIVE
{
    SimpleNicNoFrame,
    SimpleNicFrame,
    SimpleNicBadFrame
} SIMPLENIC_RECEIVE;

struct _SIMPLENIC;

/* The buffer of descriptor i is always buffer i; frames are released in the order they came. */
typedef struct _SIMPLENIC_OPS
{
    /* Fills in the address of the adapter and starts it; the ring memory is zeroed */
    NTSTATUS (*Start)(_Inout_ struct _SIMPLENIC *Nic, _Out_writes_(MAC_ADDRESS_SIZE) PUCHAR Address);
    VOID (*Stop)(_Inout_ struct _SIMPLENIC *Nic);
    VOID (*UpdateLink)(_Inout_ struct _SIMPLENIC *Nic);
    SIMPLENIC_RECEIVE (*Receive)(_Inout_ struct _SIMPLENIC *Nic, _In_ ULONG Index, _Out_ PULONG Length);
    VOID (*Rearm)(_Inout_ struct _SIMPLENIC *Nic, _In_ ULONG Index);
    BOOLEAN (*TransmitBusy)(_Inout_ struct _SIMPLENIC *Nic, _In_ ULONG Index);
    VOID (*Transmit)(_Inout_ struct _SIMPLENIC *Nic, _In_ ULONG Index, _In_ ULONG Length);
} SIMPLENIC_OPS;

typedef struct _SIMPLENIC
{
    const SIMPLENIC_OPS *Ops;
    PKDNET_SHARED_DATA KdNet;
    PUCHAR Base;
    USHORT DeviceId;
    USHORT SubVendorId;
    USHORT SubDeviceId;
    UCHAR Revision;
    BOOLEAN Started;
    ULONG Flags;
    ULONG State[8];
    PUCHAR Ring;
    ULONG64 RingPhysical;
    PUCHAR RxBuffers;
    ULONG64 RxPhysical;
    PUCHAR TxBuffers;
    ULONG64 TxPhysical;
    ULONG RxNext;
    ULONG RxRelease;
    ULONG TxNext;
    ULONG LinkPoll;
    USHORT RxLength[SIMPLENIC_RX_COUNT];
    BOOLEAN RxReleased[SIMPLENIC_RX_COUNT];
    BOOLEAN TxSubmitted[SIMPLENIC_TX_COUNT];
} SIMPLENIC, *PSIMPLENIC;

const SIMPLENIC_OPS *
AtherosFindOps(
    _In_ USHORT DeviceId);

const SIMPLENIC_OPS *
NforceFindOps(
    _In_ USHORT DeviceId);

VOID
SimpleNicSetLink(
    _Inout_ PSIMPLENIC Nic,
    _In_ ULONG Speed,
    _In_ BOOLEAN FullDuplex);

VOID
SimpleNicReadConfig(
    _In_ PSIMPLENIC Nic,
    _In_ ULONG Offset,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length);

BOOLEAN
SimpleNicValidAddress(
    _In_reads_(MAC_ADDRESS_SIZE) const UCHAR *Address);

extern PKDNET_EXTENSIBILITY_IMPORTS KdNetExtensibilityImports;

FORCEINLINE
ULONG64
SimpleNicRxPhysical(
    _In_ PSIMPLENIC Nic,
    _In_ ULONG Index)
{
    return Nic->RxPhysical + (ULONG64)Index * SIMPLENIC_BUFFER_SIZE;
}

FORCEINLINE
ULONG64
SimpleNicTxPhysical(
    _In_ PSIMPLENIC Nic,
    _In_ ULONG Index)
{
    return Nic->TxPhysical + (ULONG64)Index * SIMPLENIC_BUFFER_SIZE;
}

FORCEINLINE
ULONG
NicRead32(
    _In_ PSIMPLENIC Nic,
    _In_ ULONG Register)
{
    return KdNetExtensibilityImports->ReadRegisterULong((PULONG)(Nic->Base + Register));
}

FORCEINLINE
USHORT
NicRead16(
    _In_ PSIMPLENIC Nic,
    _In_ ULONG Register)
{
    return KdNetExtensibilityImports->ReadRegisterUShort((PUSHORT)(Nic->Base + Register));
}

FORCEINLINE
VOID
NicWrite32(
    _In_ PSIMPLENIC Nic,
    _In_ ULONG Register,
    _In_ ULONG Value)
{
    KdNetExtensibilityImports->WriteRegisterULong((PULONG)(Nic->Base + Register), Value);
}

FORCEINLINE
VOID
NicWrite16(
    _In_ PSIMPLENIC Nic,
    _In_ ULONG Register,
    _In_ USHORT Value)
{
    KdNetExtensibilityImports->WriteRegisterUShort((PUSHORT)(Nic->Base + Register), Value);
}

FORCEINLINE
VOID
NicStall(
    _In_ ULONG Microseconds)
{
    while (Microseconds > 50)
    {
        KdNetExtensibilityImports->StallExecutionProcessor(50);
        Microseconds -= 50;
    }
    KdNetExtensibilityImports->StallExecutionProcessor(Microseconds);
}
