/*
 * PROJECT:     LinOS NT Intel Wireless Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     PCI resources, interrupts, and frames between NDIS and the hardware code
 * COPYRIGHT:   Copyright 2026 LinOS Team
 *              Copyright 2026 Ahmed ARIF <arif.ing@outlook.com> (software CCMP, from rt2800usb)
 */

#include "iwmwifi.h"
#include <rsna_ccmp.h>
#include "tkip.h"

#define NDEBUG
#include <debug.h>

#define RT_RX_QUEUE_MAX 512

NTSTATUS RtMapResources(_In_ PRT_ADAPTER Adapter, _In_opt_ PNDIS_RESOURCE_LIST Resources);

static
ULONG
RtFrameHeaderLength(
    _In_reads_bytes_(Length) const UCHAR* Frame,
    _In_ ULONG Length)
{
    ULONG HeaderLength = DOT11_HEADER_LENGTH;

    if (Length < 2)
        return Length;

    if ((Frame[0] & DOT11_FC0_TYPE_MASK) == DOT11_FC0_TYPE_CTRL)
        return min(Length, 16);

    if ((Frame[0] & DOT11_FC0_TYPE_MASK) == DOT11_FC0_TYPE_DATA)
    {
        if ((Frame[1] & (DOT11_FC1_TODS | DOT11_FC1_FROMDS)) == (DOT11_FC1_TODS | DOT11_FC1_FROMDS))
            HeaderLength += RT_ADDRESS_LENGTH;
        if (Frame[0] & DOT11_QOS_SUBTYPE)
        {
            HeaderLength += 2;
            if (Frame[1] & 0x80)
                HeaderLength += 4;
        }
    }
    else if (Frame[1] & 0x80)
    {
        HeaderLength += 4;
    }

    return min(HeaderLength, Length);
}

static
BOOLEAN
RtSoftwareDecrypt(
    _In_ PRT_ADAPTER Adapter,
    _Inout_updates_bytes_(*Length) PUCHAR Frame,
    _Inout_ PULONG Length)
{
    ULONG HeaderLength = RtFrameHeaderLength(Frame, *Length);
    PUCHAR Body = Frame + HeaderLength;
    BOOLEAN Group = (Frame[4] & 0x01) != 0;
    ULONGLONG Pn = 0;
    UCHAR KeyId, Tk[24];
    BOOLEAN Valid, Tkip;
    INT Plain = 0;

    if (*Length < HeaderLength + RSNA_CCMP_HDR_LEN + RSNA_CCMP_MIC_LEN)
        return FALSE;
    KeyId = Body[3] >> 6;

    NdisAcquireSpinLock(&Adapter->Lock);
    Valid = Adapter->SoftwareCrypto && (Group ? Adapter->GroupKeyValid[KeyId] : Adapter->MgmtKeyValid);
    Tkip = Group && Adapter->GroupKeyTkip[KeyId];
    if (Valid && Group)
        RtlCopyMemory(Tk, Adapter->GroupKey[KeyId], sizeof(Tk));
    else if (Valid)
        RtlCopyMemory(Tk, Adapter->MgmtTk, sizeof(Adapter->MgmtTk));
    NdisReleaseSpinLock(&Adapter->Lock);
    if (!Valid)
        return FALSE;

    if (Tkip)
    {
        Plain = TkipDecryptGroup(Tk, Tk + 16, Frame, HeaderLength, Body, *Length - HeaderLength, &Pn);
        Valid = Plain >= 0;
    }
    else
    {
        Valid = RsnaCcmpDecrypt(Tk, Frame, HeaderLength, Body, *Length - HeaderLength, Body, &Pn) == 0;
        Plain = (INT)(*Length - HeaderLength - RSNA_CCMP_HDR_LEN - RSNA_CCMP_MIC_LEN);
    }
    RtlSecureZeroMemory(Tk, sizeof(Tk));
    if (!Valid)
        return FALSE;

    NdisAcquireSpinLock(&Adapter->Lock);
    if (Group)
    {
        Valid = Pn > Adapter->GroupRxPn[KeyId];
        if (Valid)
            Adapter->GroupRxPn[KeyId] = Pn;
    }
    else
    {
        Valid = Pn > Adapter->DataRxPn;
        if (Valid)
            Adapter->DataRxPn = Pn;
    }
    NdisReleaseSpinLock(&Adapter->Lock);
    if (!Valid)
        return FALSE;

    Frame[1] &= ~DOT11_FC1_PROTECTED;
    *Length = HeaderLength + (ULONG)Plain;
    return TRUE;
}

static
BOOLEAN
RtSoftwareEncrypt(
    _In_ PRT_ADAPTER Adapter,
    _Inout_updates_bytes_(*Length + RSNA_CCMP_HDR_LEN + RSNA_CCMP_MIC_LEN) PUCHAR Frame,
    _Inout_ PULONG Length)
{
    ULONG HeaderLength, BodyLength;
    ULONGLONG Pn = 0;
    UCHAR Tk[16];
    BOOLEAN Valid;

    if ((Frame[0] & DOT11_FC0_TYPE_MASK) != DOT11_FC0_TYPE_DATA || (Frame[4] & 0x01))
        return FALSE;

    NdisAcquireSpinLock(&Adapter->Lock);
    Valid = Adapter->SoftwareCrypto && Adapter->MgmtKeyValid;
    if (Valid)
    {
        Pn = ++Adapter->MgmtTxPn;
        RtlCopyMemory(Tk, Adapter->MgmtTk, sizeof(Tk));
    }
    NdisReleaseSpinLock(&Adapter->Lock);
    if (!Valid)
        return FALSE;

    HeaderLength = RtFrameHeaderLength(Frame, *Length);
    BodyLength = *Length - HeaderLength;
    RtlMoveMemory(Frame + HeaderLength + RSNA_CCMP_HDR_LEN, Frame + HeaderLength, BodyLength);
    Frame[1] |= DOT11_FC1_PROTECTED;
    RsnaCcmpEncrypt(Tk, Frame, HeaderLength, Pn, 0,
                    Frame + HeaderLength + RSNA_CCMP_HDR_LEN, BodyLength,
                    Frame + HeaderLength);
    RtlSecureZeroMemory(Tk, sizeof(Tk));
    *Length += RSNA_CCMP_HDR_LEN + RSNA_CCMP_MIC_LEN;
    return TRUE;
}

static
VOID
RtReceiveFrame(
    _In_ PRT_ADAPTER Adapter,
    _In_ PRT_RX_FRAME Rx)
{
    PUCHAR Frame = Rx->Data;
    ULONG Length = Rx->Length;

    Adapter->CurrentChannel = Rx->Channel;
    if ((Frame[0] & DOT11_FC0_TYPE_MASK) == DOT11_FC0_TYPE_MGMT)
    {
        RtMlmeReceive(Adapter, Frame, Length, Rx->Rssi, FALSE);
    }
    else if ((Frame[0] & DOT11_FC0_TYPE_MASK) == DOT11_FC0_TYPE_DATA)
    {
        if ((Frame[1] & DOT11_FC1_PROTECTED) && !RtSoftwareDecrypt(Adapter, Frame, &Length))
            return;
        RtReceiveData(Adapter, Frame, Length, Rx->Rssi, 0);
    }
}

/* Hand over what the hardware code collected. Only one processor at a time, to keep the order of the frames. */
static
VOID
RtDeliver(
    _In_ PRT_ADAPTER Adapter)
{
    PNET_BUFFER_LIST Done;
    PRT_RX_FRAME Rx;
    BOOLEAN Sent = FALSE;
    KIRQL Irql;

    KeRaiseIrql(DISPATCH_LEVEL, &Irql);
    NdisDprAcquireSpinLock(&Adapter->DoneLock);
    if (!Adapter->Delivering)
    {
        Adapter->Delivering = TRUE;
        for (;;)
        {
            Done = Adapter->TxDoneHead;
            Adapter->TxDoneHead = Adapter->TxDoneTail = NULL;
            Rx = NULL;
            if (!IsListEmpty(&Adapter->RxFrames))
            {
                Rx = CONTAINING_RECORD(RemoveHeadList(&Adapter->RxFrames), RT_RX_FRAME, Entry);
                Adapter->RxFrameCount--;
            }
            if (!Done && !Rx)
                break;
            NdisDprReleaseSpinLock(&Adapter->DoneLock);

            if (Done)
            {
                PNET_BUFFER_LIST Nbl;
                LONG Count = 0;

                for (Nbl = Done; Nbl; Nbl = NET_BUFFER_LIST_NEXT_NBL(Nbl))
                    Count++;
                NdisMSendNetBufferListsComplete(Adapter->MiniportAdapterHandle, Done,
                                                NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL);
                InterlockedExchangeAdd(&Adapter->TxPending, -Count);
                Sent = TRUE;
            }
            if (Rx)
            {
                if (!Adapter->Halting)
                    RtReceiveFrame(Adapter, Rx);
                RtFree(Rx);
            }
            NdisDprAcquireSpinLock(&Adapter->DoneLock);
        }
        Adapter->Delivering = FALSE;
    }
    NdisDprReleaseSpinLock(&Adapter->DoneLock);

    if (Sent && !Adapter->Halting)
        RtTxPump(Adapter, TRUE);
    KeLowerIrql(Irql);
}

/* Called by the hardware code with its lock held */
void
iwm_port_sent(
    struct iwm_softc *sc,
    void *Cookie,
    int Ok)
{
    PRT_ADAPTER Adapter = iwm_port_context(sc);
    PNET_BUFFER_LIST Nbl = Cookie;

    if (Ok)
        Adapter->TxOk++;
    else
        Adapter->TxError++;
    NET_BUFFER_LIST_STATUS(Nbl) = Ok ? NDIS_STATUS_SUCCESS : NDIS_STATUS_FAILURE;
    NET_BUFFER_LIST_NEXT_NBL(Nbl) = NULL;

    NdisDprAcquireSpinLock(&Adapter->DoneLock);
    if (Adapter->TxDoneTail)
        NET_BUFFER_LIST_NEXT_NBL(Adapter->TxDoneTail) = Nbl;
    else
        Adapter->TxDoneHead = Nbl;
    Adapter->TxDoneTail = Nbl;
    NdisDprReleaseSpinLock(&Adapter->DoneLock);
}

void
iwm_port_received(
    struct iwm_softc *sc,
    const UCHAR *Frame,
    ULONG Length,
    LONG Rssi,
    ULONG Channel)
{
    PRT_ADAPTER Adapter = iwm_port_context(sc);
    PRT_RX_FRAME Rx = NULL;

    if (Length > RT_MAX_80211_FRAME || (Frame[0] & DOT11_FC0_TYPE_MASK) == DOT11_FC0_TYPE_CTRL)
        return;
    if (Adapter->RxFrameCount < RT_RX_QUEUE_MAX)
        Rx = ExAllocatePoolWithTag(NonPagedPool, FIELD_OFFSET(RT_RX_FRAME, Data) + Length, RT_TAG);
    if (!Rx)
    {
        Adapter->RxError++;
        return;
    }
    Rx->Length = Length;
    Rx->Rssi = Rssi;
    Rx->Channel = Channel;
    RtlCopyMemory(Rx->Data, Frame, Length);

    NdisDprAcquireSpinLock(&Adapter->DoneLock);
    InsertTailList(&Adapter->RxFrames, &Rx->Entry);
    Adapter->RxFrameCount++;
    NdisDprReleaseSpinLock(&Adapter->DoneLock);
}

/* Sending ********************************************************************/

NTSTATUS
RtSendFrame(
    _In_ PRT_ADAPTER Adapter,
    _In_reads_bytes_(Length) const UCHAR* Frame,
    _In_ ULONG Length,
    _In_ BOOLEAN Management,
    _In_opt_ PNET_BUFFER_LIST Nbl)
{
    if (Length < DOT11_HEADER_LENGTH || Length > RT_MAX_80211_FRAME)
        return STATUS_INVALID_PARAMETER;

    if (Nbl)
        InterlockedIncrement(&Adapter->TxPending);
    if (iwm_port_transmit(Adapter->Hardware, Frame, RtFrameHeaderLength(Frame, Length), Length,
                          Management, Nbl) != 0)
    {
        if (Nbl)
            InterlockedDecrement(&Adapter->TxPending);
        return STATUS_DEVICE_BUSY;
    }
    Adapter->TxBytes += Length;
    return STATUS_PENDING;
}

NTSTATUS
RtSendNetBuffer(
    _In_ PRT_ADAPTER Adapter,
    _In_ PNET_BUFFER NetBuffer,
    _In_ BOOLEAN Exempt,
    _In_opt_ PNET_BUFFER_LIST Nbl)
{
    ULONG Length = NET_BUFFER_DATA_LENGTH(NetBuffer);
    NTSTATUS Status = STATUS_INVALID_PARAMETER;
    PUCHAR Data;
    BOOLEAN LowRate;

    if (Length < DOT11_HEADER_LENGTH || Length > RT_MAX_80211_FRAME)
        return STATUS_INVALID_PARAMETER;

    /* The lock keeps the packet numbers in the order in which the frames go out */
    iwm_port_lock();
    Data = NdisGetDataBuffer(NetBuffer, Length, Adapter->TxScratch, 1, 0);
    if (Data)
    {
        if (Data != Adapter->TxScratch)
            RtlCopyMemory(Adapter->TxScratch, Data, Length);
        /* The frames of the key exchange have to arrive */
        LowRate = Exempt || !Adapter->MgmtKeyValid;
        if (!Exempt)
            RtSoftwareEncrypt(Adapter, Adapter->TxScratch, &Length);
        if (Length <= RT_MAX_80211_FRAME)
            Status = RtSendFrame(Adapter, Adapter->TxScratch, Length, LowRate && Adapter->SoftwareCrypto, Nbl);
    }
    iwm_port_unlock();
    return Status;
}

ULONG
RtFreeTxCount(
    _In_ PRT_ADAPTER Adapter)
{
    return iwm_port_transmit_room(Adapter->Hardware);
}

/* Interrupts *****************************************************************/

static
BOOLEAN
NTAPI
RtInterrupt(
    _In_ NDIS_HANDLE MiniportInterruptContext,
    _Out_ PBOOLEAN QueueDefaultInterruptDpc,
    _Out_ PULONG TargetProcessors)
{
    PRT_ADAPTER Adapter = MiniportInterruptContext;

    *TargetProcessors = 0;
    *QueueDefaultInterruptDpc = iwm_port_interrupt_pending(Adapter->Hardware);
    return *QueueDefaultInterruptDpc;
}

static
VOID
NTAPI
RtInterruptDpc(
    _In_ NDIS_HANDLE MiniportInterruptContext,
    _In_ PVOID MiniportDpcContext,
    _In_ PVOID ReceiveThrottleParameters,
    _In_ PVOID NdisReserved2)
{
    PRT_ADAPTER Adapter = MiniportInterruptContext;

    UNREFERENCED_PARAMETER(MiniportDpcContext);
    UNREFERENCED_PARAMETER(ReceiveThrottleParameters);
    UNREFERENCED_PARAMETER(NdisReserved2);

    iwm_port_interrupt(Adapter->Hardware);
    RtDeliver(Adapter);
}

static
VOID
NTAPI
RtDisableInterrupt(
    _In_ NDIS_HANDLE MiniportInterruptContext)
{
    iwm_port_mask_interrupts(((PRT_ADAPTER)MiniportInterruptContext)->Hardware);
}

static
VOID
NTAPI
RtEnableInterrupt(
    _In_ NDIS_HANDLE MiniportInterruptContext)
{
    iwm_port_unmask_interrupts(((PRT_ADAPTER)MiniportInterruptContext)->Hardware);
}

static
BOOLEAN
NTAPI
RtMessageInterrupt(
    _In_ NDIS_HANDLE MiniportInterruptContext,
    _In_ ULONG MessageId,
    _Out_ PBOOLEAN QueueDefaultInterruptDpc,
    _Out_ PULONG TargetProcessors)
{
    UNREFERENCED_PARAMETER(MessageId);
    RtInterrupt(MiniportInterruptContext, QueueDefaultInterruptDpc, TargetProcessors);
    return TRUE;
}

static
VOID
NTAPI
RtMessageInterruptDpc(
    _In_ NDIS_HANDLE MiniportInterruptContext,
    _In_ ULONG MessageId,
    _In_ PVOID MiniportDpcContext,
    _In_ PVOID ReceiveThrottleParameters,
    _In_ PVOID NdisReserved2)
{
    UNREFERENCED_PARAMETER(MessageId);
    RtInterruptDpc(MiniportInterruptContext, MiniportDpcContext, ReceiveThrottleParameters, NdisReserved2);
}

static
VOID
NTAPI
RtDisableMessageInterrupt(
    _In_ NDIS_HANDLE MiniportInterruptContext,
    _In_ ULONG MessageId)
{
    UNREFERENCED_PARAMETER(MessageId);
    RtDisableInterrupt(MiniportInterruptContext);
}

static
VOID
NTAPI
RtEnableMessageInterrupt(
    _In_ NDIS_HANDLE MiniportInterruptContext,
    _In_ ULONG MessageId)
{
    UNREFERENCED_PARAMETER(MessageId);
    RtEnableInterrupt(MiniportInterruptContext);
}

/* Setup **********************************************************************/

NTSTATUS
RtMapResources(
    _In_ PRT_ADAPTER Adapter,
    _In_opt_ PNDIS_RESOURCE_LIST Resources)
{
    NDIS_MINIPORT_INTERRUPT_CHARACTERISTICS Interrupt;
    NDIS_SG_DMA_DESCRIPTION Dma;
    ULONG Id = 0, i;

    if (!Resources)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    for (i = 0; i < Resources->Count && !Adapter->Registers; i++)
    {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR Descriptor = &Resources->PartialDescriptors[i];

        if (Descriptor->Type != CmResourceTypeMemory || Descriptor->u.Memory.Length < 0x1000)
            continue;
        Adapter->RegisterLength = Descriptor->u.Memory.Length;
        Adapter->Registers = MmMapIoSpace(Descriptor->u.Memory.Start, Adapter->RegisterLength, MmNonCached);
    }
    if (!Adapter->Registers)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    (void)NdisMGetBusData(Adapter->MiniportAdapterHandle, PCI_WHICHSPACE_CONFIG, 0, &Id, sizeof(Id));
    if ((Id & 0xffff) != 0x8086)
        return STATUS_NO_SUCH_DEVICE;
    Adapter->DeviceId = (USHORT)(Id >> 16);

    /* Without the 64-bit flag all shared memory lies below 4 GB */
    RtlZeroMemory(&Dma, sizeof(Dma));
    Dma.Header.Type = NDIS_OBJECT_TYPE_SG_DMA_DESCRIPTION;
    Dma.Header.Revision = NDIS_SG_DMA_DESCRIPTION_REVISION_1;
    Dma.Header.Size = sizeof(NDIS_SG_DMA_DESCRIPTION);
    Dma.MaximumPhysicalMapping = RT_MAX_80211_FRAME;
    if (NdisMRegisterScatterGatherDma(Adapter->MiniportAdapterHandle, &Dma, &Adapter->DmaHandle) != NDIS_STATUS_SUCCESS)
    {
        Adapter->DmaHandle = NULL;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Adapter->Hardware = iwm_port_create(Adapter->MiniportAdapterHandle, Adapter->Registers, Adapter);
    if (!Adapter->Hardware)
        return STATUS_INSUFFICIENT_RESOURCES;
    iwm_port_mask_interrupts(Adapter->Hardware);

    RtlZeroMemory(&Interrupt, sizeof(Interrupt));
    Interrupt.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_INTERRUPT;
    Interrupt.Header.Revision = NDIS_MINIPORT_INTERRUPT_REVISION_1;
    Interrupt.Header.Size = NDIS_SIZEOF_MINIPORT_INTERRUPT_CHARACTERISTICS_REVISION_1;
    Interrupt.InterruptHandler = RtInterrupt;
    Interrupt.InterruptDpcHandler = RtInterruptDpc;
    Interrupt.DisableInterruptHandler = RtDisableInterrupt;
    Interrupt.EnableInterruptHandler = RtEnableInterrupt;
    Interrupt.MsiSupported = TRUE;
    Interrupt.MessageInterruptHandler = RtMessageInterrupt;
    Interrupt.MessageInterruptDpcHandler = RtMessageInterruptDpc;
    Interrupt.DisableMessageInterruptHandler = RtDisableMessageInterrupt;
    Interrupt.EnableMessageInterruptHandler = RtEnableMessageInterrupt;
    if (NdisMRegisterInterruptEx(Adapter->MiniportAdapterHandle, Adapter, &Interrupt,
                                 &Adapter->InterruptHandle) != NDIS_STATUS_SUCCESS)
    {
        Adapter->InterruptHandle = NULL;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    DPRINT1("IWMWIFI: device %04x, %s interrupt\n", Adapter->DeviceId,
            Interrupt.InterruptType == NDIS_CONNECT_MESSAGE_BASED ? "message" : "line");
    return STATUS_SUCCESS;
}

NTSTATUS
RtHardwareInitialize(
    _In_ PRT_ADAPTER Adapter)
{
    int Error = iwm_port_attach(Adapter->Hardware, Adapter->DeviceId);

    if (Error)
    {
        DPRINT1("IWMWIFI: setting up the card failed (error %d)\n", Error);
        return STATUS_DEVICE_DATA_ERROR;
    }
    iwm_port_get_address(Adapter->Hardware, Adapter->PermanentAddress);
    RtlCopyMemory(Adapter->CurrentAddress, Adapter->PermanentAddress, RT_ADDRESS_LENGTH);
    Adapter->DualBand = iwm_port_has_5ghz(Adapter->Hardware);
    Adapter->CurrentChannel = 1;
    return STATUS_SUCCESS;
}

VOID
RtHardwareShutdown(
    _In_ PRT_ADAPTER Adapter)
{
    if (Adapter->Hardware && Adapter->HardwareReady)
        iwm_port_stop(Adapter->Hardware);
    Adapter->HardwareReady = FALSE;

    if (Adapter->InterruptHandle)
    {
        iwm_port_mask_interrupts(Adapter->Hardware);
        NdisMDeregisterInterruptEx(Adapter->InterruptHandle);
        Adapter->InterruptHandle = NULL;
    }
    if (Adapter->Hardware)
    {
        RtDeliver(Adapter);
        iwm_port_detach(Adapter->Hardware);
        iwm_port_destroy(Adapter->Hardware);
        Adapter->Hardware = NULL;
    }
    if (Adapter->DmaHandle)
    {
        NdisMDeregisterScatterGatherDma(Adapter->DmaHandle);
        Adapter->DmaHandle = NULL;
    }
    if (Adapter->Registers)
    {
        MmUnmapIoSpace(Adapter->Registers, Adapter->RegisterLength);
        Adapter->Registers = NULL;
    }
}

/* Requests of the worker thread **********************************************/

/* Start the card, or start it again after its firmware failed or the radio switch was used */
VOID
RtHardwareCheck(
    _In_ PRT_ADAPTER Adapter)
{
    int Error;

    if (Adapter->HardwareReady)
    {
        if (!iwm_port_needs_reset(Adapter->Hardware))
            return;
        DPRINT1("IWMWIFI: starting the card again\n");
        Adapter->HardwareReady = FALSE;
        iwm_port_stop(Adapter->Hardware);
        RtDeliver(Adapter);
        Adapter->NextRestart = 0;
    }
    if (KeQueryInterruptTime() < Adapter->NextRestart)
        return;

    Error = iwm_port_start(Adapter->Hardware);
    RtDeliver(Adapter);
    if (Error)
    {
        DPRINT1("IWMWIFI: the card did not start (error %d)%s\n", Error,
                iwm_port_radio_blocked(Adapter->Hardware) ? ", its radio is switched off" : "");
        Adapter->NextRestart = KeQueryInterruptTime() + RT_RESTART_INTERVAL_MS * 10000ULL;
        return;
    }
    Adapter->HardwareReady = TRUE;
}

/* The card forgets its firmware while the system sleeps, so it is stopped before and started anew after */
VOID
RtHardwarePowerDown(
    _In_ PRT_ADAPTER Adapter)
{
    if (Adapter->HardwareReady)
    {
        Adapter->HardwareReady = FALSE;
        iwm_port_stop(Adapter->Hardware);
        RtDeliver(Adapter);
    }
    KeSetEvent(&Adapter->PoweredDownEvent, IO_NO_INCREMENT, FALSE);
}

VOID
RtHardwareSetPower(
    _In_ PRT_ADAPTER Adapter,
    _In_ NDIS_DEVICE_POWER_STATE State)
{
    LARGE_INTEGER Timeout;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    if (State == NdisDeviceStateD0)
    {
        if (!Adapter->PoweredDown)
            return;
        DPRINT1("IWMWIFI: the card has power again\n");
        Adapter->NextRestart = 0;
        Adapter->PoweredDown = FALSE;
        KeSetEvent(&Adapter->WorkerEvent, IO_NO_INCREMENT, FALSE);
        return;
    }

    KeClearEvent(&Adapter->PoweredDownEvent);
    Adapter->PoweredDown = TRUE;
    KeSetEvent(&Adapter->WorkerEvent, IO_NO_INCREMENT, FALSE);
    Timeout.QuadPart = -5 * 10000000LL;
    if (KeWaitForSingleObject(&Adapter->PoweredDownEvent, Executive, KernelMode, FALSE, &Timeout) != STATUS_SUCCESS)
        DPRINT1("IWMWIFI: the card was still busy when its power went\n");
}

VOID
RtHardwareScan(
    _In_ PRT_ADAPTER Adapter,
    _In_opt_ PDOT11_SSID Ssid)
{
    int Error;

    Error = iwm_port_scan(Adapter->Hardware, Ssid ? Ssid->ucSSID : NULL,
                          Ssid ? (UCHAR)min(Ssid->uSSIDLength, DOT11_SSID_MAX_LENGTH) : 0, &Adapter->WorkerStop);
    RtDeliver(Adapter);
    if (Error)
        DPRINT1("IWMWIFI: scan failed (error %d)\n", Error);
}

BOOLEAN
RtHardwareJoin(
    _In_ PRT_ADAPTER Adapter,
    _In_ PRT_BSS Bss)
{
    static const UCHAR RateIes[] = { DOT11_IE_RATES, DOT11_IE_EXT_RATES };
    const UCHAR* Ie;
    IWM_JOIN Join;
    ULONG i, j;
    int Error;

    RtlZeroMemory(&Join, sizeof(Join));
    RtlCopyMemory(Join.Bssid, Bss->Bssid, RT_ADDRESS_LENGTH);
    Join.Channel = (USHORT)Bss->Channel;
    Join.BeaconInterval = Bss->BeaconPeriod;
    Join.Capability = Bss->Capability;
    for (i = 0; i < RTL_NUMBER_OF(RateIes); i++)
    {
        Ie = RtFindIe(Bss->Ies, Bss->IeLength, RateIes[i]);
        for (j = 0; Ie && j < Ie[1] && Join.RateCount < sizeof(Join.Rates); j++)
            Join.Rates[Join.RateCount++] = Ie[2 + j];
    }
    Ie = RtFindIe(Bss->Ies, Bss->IeLength, 42);
    Join.Protection = Ie && Ie[1] >= 1 && (Ie[2] & 0x02);

    Error = iwm_port_join(Adapter->Hardware, &Join);
    RtDeliver(Adapter);
    if (Error)
        DPRINT1("IWMWIFI: tuning to channel %lu failed (error %d)\n", Bss->Channel, Error);
    return Error == 0;
}

BOOLEAN
RtHardwareAssociated(
    _In_ PRT_ADAPTER Adapter)
{
    int Error = iwm_port_associated(Adapter->Hardware, Adapter->MlmeAid);

    RtDeliver(Adapter);
    if (Error)
        DPRINT1("IWMWIFI: the firmware refused the association (error %d)\n", Error);
    return Error == 0;
}

VOID
RtHardwareLeave(
    _In_ PRT_ADAPTER Adapter)
{
    if (!Adapter->HardwareReady)
        return;
    iwm_port_leave(Adapter->Hardware);
    RtDeliver(Adapter);
}

VOID
RtRemoveKeys(
    _In_ PRT_ADAPTER Adapter)
{
    Adapter->PairwiseKeyInstalled = FALSE;
    Adapter->MgmtKeyValid = FALSE;
    Adapter->IgtkValid = FALSE;
    RtlSecureZeroMemory(Adapter->MgmtTk, sizeof(Adapter->MgmtTk));
    RtlSecureZeroMemory(Adapter->Igtk, sizeof(Adapter->Igtk));
    RtlZeroMemory(Adapter->GroupKeyValid, sizeof(Adapter->GroupKeyValid));
    RtlZeroMemory(Adapter->GroupKeyTkip, sizeof(Adapter->GroupKeyTkip));
    RtlSecureZeroMemory(Adapter->GroupKey, sizeof(Adapter->GroupKey));
}
