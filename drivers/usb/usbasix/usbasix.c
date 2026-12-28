/*
 * PROJECT:     LinOS NT ASIX USB Ethernet Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     NDIS miniport for the ASIX AX88772 family (USB 2.0, 100 Mbit/s) and the
 *              AX88178A/AX88179 family (USB 2.0/3.0, 1 Gbit/s)
 * COPYRIGHT:   Copyright 2026 LinOS Team
 *              Copyright 2026 Ahmed ARIF <arif.ing@outlook.com> (AX88772B miniport this one replaces)
 *
 * The start-up order and the frame layout of the gigabit chips follow the FreeBSD axge(4) driver:
 *
 * Copyright (c) 2013-2014 Kevin Lo
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

#include <ntddk.h>
#include <ndis.h>
#include <usbdi.h>
#include <usbbusif.h>
#include <usbdlib.h>
#include <debug.h>

#define USBASIX_TAG 'XASU'

/* AX88772 family: every register has its own request */
#define AX100_CMD_SOFT_MII          0x06
#define AX100_CMD_READ_PHY          0x07
#define AX100_CMD_WRITE_PHY         0x08
#define AX100_CMD_HARD_MII          0x0A
#define AX100_CMD_READ_EEPROM       0x0B
#define AX100_CMD_WRITE_RX_CTL      0x10
#define AX100_CMD_WRITE_IPG         0x12
#define AX100_CMD_READ_NODE_ID      0x13
#define AX100_CMD_WRITE_NODE_ID     0x14
#define AX100_CMD_READ_PHY_ADDR     0x19
#define AX100_CMD_WRITE_MEDIUM      0x1B
#define AX100_CMD_WRITE_GPIO        0x1F
#define AX100_CMD_WRITE_SW_RESET    0x20
#define AX100_CMD_WRITE_PHY_SELECT  0x22
#define AX100_CMD_WRITE_RX_BURST    0x2A

#define AX100_RX_CTL_PRO            0x0001
#define AX100_RX_CTL_AMALL          0x0002
#define AX100_RX_CTL_AB             0x0008
#define AX100_RX_CTL_SO             0x0080
#define AX100_RX_CTL_HEADER_1       0x0100  /* AX88772B: the header the older chips use */
#define AX100_RX_CTL_BURST_16K      0x0300  /* AX88772, AX88772A */

#define AX100_MEDIUM_FD             0x0002
#define AX100_MEDIUM_ALWAYS         0x0004
#define AX100_MEDIUM_RFC            0x0010
#define AX100_MEDIUM_TFC            0x0020
#define AX100_MEDIUM_RE             0x0100
#define AX100_MEDIUM_100            0x0200

#define AX100_SW_RESET_PRL          0x08
#define AX100_SW_RESET_IPRL         0x20
#define AX100_SW_RESET_IPPD         0x40

#define AX100_GPIO_RELOAD_EEPROM    0x80
#define AX100_GPIO_2_HIGH           0x30

#define AX100_PHY_SELECT_INTERNAL   0x01
#define AX100_PHY_SELECT_MAC_MODE   0x14

#define AX100_INTERNAL_PHY          0x10
#define AX100_EEPROM_NODE_ID        0x04
#define AX100_HEADER_SIZE           4

/* AX88178A/AX88179 family: requests address a register block, the value is the register */
#define AX1000_ACCESS_MAC           0x01
#define AX1000_ACCESS_PHY           0x02
#define AX1000_FW_MODE              0x08

#define AX1000_REG_LINK_STATUS      0x02
#define AX1000_LINK_USB_HS          0x02
#define AX1000_LINK_USB_SS          0x04
#define AX1000_REG_RX_CTL           0x0B
#define AX1000_RX_CTL_PRO           0x0001
#define AX1000_RX_CTL_AMALL         0x0002
#define AX1000_RX_CTL_AB            0x0008
#define AX1000_RX_CTL_START         0x0080
#define AX1000_RX_CTL_DROP_CRC      0x0100
#define AX1000_REG_NODE_ID          0x10
#define AX1000_REG_MEDIUM           0x22
#define AX1000_MEDIUM_GIGABIT       0x0001
#define AX1000_MEDIUM_FD            0x0002
#define AX1000_MEDIUM_125MHZ        0x0008
#define AX1000_MEDIUM_RFC           0x0010
#define AX1000_MEDIUM_TFC           0x0020
#define AX1000_MEDIUM_RE            0x0100
#define AX1000_MEDIUM_100           0x0200
#define AX1000_REG_MONITOR          0x24
#define AX1000_REG_PHY_POWER        0x26
#define AX1000_PHY_POWER_BZ         0x0010
#define AX1000_PHY_POWER_IPRL       0x0020
#define AX1000_REG_RX_BULK          0x2E
#define AX1000_REG_CLOCK            0x33
#define AX1000_CLOCK_BCS            0x01
#define AX1000_CLOCK_ACS            0x02
#define AX1000_REG_RX_CHECKSUM      0x34
#define AX1000_REG_TX_CHECKSUM      0x35
#define AX1000_REG_PAUSE_HIGH       0x54
#define AX1000_REG_PAUSE_LOW        0x55

#define AX1000_PHY                  0x03
#define AX1000_HEADER_SIZE          8
#define AX1000_TX_PADDING           0x80008000
#define AX1000_RX_LENGTH(Status)    (((Status) >> 16) & 0x1FFF)
#define AX1000_RX_BAD               0xA0000000  /* dropped, CRC error */

#define MII_BMCR                    0
#define MII_BMCR_AN_RESTART         0x1200
#define MII_BMSR                    1
#define MII_BMSR_LINK               0x0004
#define MII_BMSR_AN_COMPLETE        0x0020
#define MII_ANAR                    4
#define MII_ANLPAR                  5
#define MII_AN_SELECTOR             0x0001
#define MII_AN_10_FULL              0x0040
#define MII_AN_100_HALF             0x0080
#define MII_AN_100_FULL             0x0100
#define MII_AN_PAUSE                0x0400
#define MII_AN_ALL_100              (MII_AN_SELECTOR | 0x01E0 | MII_AN_PAUSE)
#define MII_GBCR                    9
#define MII_GBCR_FULL               0x0200
#define MII_GBSR                    10
#define MII_GBSR_FULL               0x0800

#define ASIX_MAC_LENGTH             6
#define ASIX_HEADER_LENGTH          14
#define ASIX_MIN_FRAME              60
#define ASIX_MAX_FRAME              1518
#define ASIX_MTU                    1500

/* The largest burst any of the chips is told to send is 24 KB, plus the frame that crosses it */
#define ASIX_RX_BUFFER_SIZE         32768
#define ASIX_RX_COUNT               4
#define ASIX_TX_BUFFER_SIZE         (AX1000_HEADER_SIZE + ASIX_MAX_FRAME + AX1000_HEADER_SIZE)
#define ASIX_TX_COUNT               16

#define ASIX_POLL_MS                1000
#define ASIX_TX_STALL_POLLS         5

typedef enum _ASIX_CHIP
{
    Ax88772,
    Ax88772A,
    Ax88772B,
    Ax88179
} ASIX_CHIP;

typedef struct _ASIX_DEVICE_ID
{
    USHORT Vendor;
    USHORT Product;
    ASIX_CHIP Chip;
} ASIX_DEVICE_ID;

/* Keep in step with usbasix.inf */
static const ASIX_DEVICE_ID AsixDevices[] =
{
    { 0x05AC, 0x1402, Ax88772 },    /* Apple USB Ethernet */
    { 0x0B95, 0x7720, Ax88772 },
    { 0x0B95, 0x772A, Ax88772A },
    { 0x0B95, 0x772B, Ax88772B },   /* AX88772B and AX88772C */
    { 0x0B95, 0x7E2B, Ax88772B },
    { 0x13B1, 0x0018, Ax88772A },   /* Linksys USB200M v2 */
    { 0x1557, 0x7720, Ax88772 },    /* OQO */
    { 0x17EF, 0x7203, Ax88772B },   /* Lenovo */
    { 0x2001, 0x1A02, Ax88772B },   /* D-Link DUB-E100 C1 */
    { 0x2001, 0x3C05, Ax88772 },    /* D-Link DUB-E100 B1 */
    { 0x050D, 0x0128, Ax88179 },    /* Belkin B2B128 */
    { 0x0B95, 0x178A, Ax88179 },
    { 0x0B95, 0x1790, Ax88179 },
    { 0x0DF6, 0x0072, Ax88179 },    /* Sitecom LN-032 */
    { 0x17EF, 0x304B, Ax88179 },    /* Lenovo */
    { 0x2001, 0x4A00, Ax88179 },    /* D-Link DUB-1312 */
};

typedef struct _ASIX_ADAPTER ASIX_ADAPTER, *PASIX_ADAPTER;

typedef struct _ASIX_RX
{
    PASIX_ADAPTER Adapter;
    PIRP Irp;
    PUCHAR Buffer;
    URB Urb;
    KDPC Dpc;
    LONG Active;
} ASIX_RX, *PASIX_RX;

typedef struct _ASIX_TX
{
    PASIX_ADAPTER Adapter;
    struct _ASIX_TX *Next;
    PIRP Irp;
    PUCHAR Buffer;
    PNET_BUFFER_LIST Nbl;
    BOOLEAN Busy;
    URB Urb;
} ASIX_TX, *PASIX_TX;

struct _ASIX_ADAPTER
{
    NDIS_HANDLE MiniportAdapterHandle;
    PDEVICE_OBJECT LowerDeviceObject;
    PUSB_DEVICE_DESCRIPTOR DeviceDescriptor;
    PUSB_CONFIGURATION_DESCRIPTOR ConfigurationDescriptor;
    USBD_PIPE_HANDLE BulkIn;
    USBD_PIPE_HANDLE BulkOut;
    USHORT BulkOutPacketSize;

    ASIX_CHIP Chip;
    UCHAR PhyAddress;
    UCHAR MacAddress[ASIX_MAC_LENGTH];
    ULONG PacketFilter;
    ULONG64 LinkSpeed;
    BOOLEAN FullDuplex;
    BOOLEAN FlowControl;
    BOOLEAN Connected;

    /* Running: transfers may be started. Removed: the device no longer answers. */
    BOOLEAN Running;
    BOOLEAN Removed;
    BOOLEAN StopThread;
    LONG FilterChanged;
    LONG RxFailed;
    LONG TxFailed;
    KEVENT WakeEvent;
    PKTHREAD Thread;

    /* Transfers handed to the USB stack */
    LONG PendingIo;
    KEVENT IdleEvent;

    NDIS_HANDLE NblPool;
    ASIX_RX Rx[ASIX_RX_COUNT];
    ASIX_TX Tx[ASIX_TX_COUNT];

    /* Everything below is protected by TxLock */
    KSPIN_LOCK TxLock;
    PASIX_TX TxFree;
    PNET_BUFFER_LIST TxHead;
    PNET_BUFFER_LIST TxTail;
    BOOLEAN TxPumping;
    BOOLEAN TxPumpAgain;
    ULONG TxOutstanding;
    ULONG TxCompleted;

    ULONG64 XmitOk;
    ULONG64 RcvOk;
    ULONG64 XmitError;
    ULONG64 RcvError;
    ULONG64 RcvNoBuffer;
};

/* What is left of a NET_BUFFER_LIST in the send queue */
#define ASIX_NBL_COUNT(Nbl) (*(PULONG_PTR)&NET_BUFFER_LIST_MINIPORT_RESERVED(Nbl)[0])
#define ASIX_NBL_NEXT_NB(Nbl) (*(PNET_BUFFER *)&NET_BUFFER_LIST_MINIPORT_RESERVED(Nbl)[1])

static NDIS_HANDLE AsixDriverHandle;

static VOID AsixPumpTx(_Inout_ PASIX_ADAPTER Adapter);

/* USB ***********************************************************************/

static
PVOID
AsixAllocate(
    _In_ SIZE_T Size)
{
    PVOID Buffer = ExAllocatePoolWithTag(NonPagedPool, Size, USBASIX_TAG);

    if (Buffer)
        RtlZeroMemory(Buffer, Size);
    return Buffer;
}

static
VOID
AsixFree(
    _In_opt_ PVOID Buffer)
{
    if (Buffer)
        ExFreePoolWithTag(Buffer, USBASIX_TAG);
}

static
NTSTATUS
AsixSubmitSync(
    _In_ PASIX_ADAPTER Adapter,
    _Inout_ PURB Urb)
{
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;
    KEVENT Event;
    PIRP Irp;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    if (Adapter->Removed)
        return STATUS_DEVICE_NOT_CONNECTED;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildDeviceIoControlRequest(IOCTL_INTERNAL_USB_SUBMIT_URB, Adapter->LowerDeviceObject,
                                        NULL, 0, NULL, 0, TRUE, &Event, &IoStatus);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;

    IoGetNextIrpStackLocation(Irp)->Parameters.Others.Argument1 = Urb;
    Status = IoCallDriver(Adapter->LowerDeviceObject, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }
    return Status;
}

static
NTSTATUS
AsixControl(
    _In_ PASIX_ADAPTER Adapter,
    _In_ BOOLEAN Read,
    _In_ UCHAR Request,
    _In_ USHORT Value,
    _In_ USHORT Index,
    _Inout_updates_bytes_opt_(Length) PVOID Buffer,
    _In_ USHORT Length)
{
    NTSTATUS Status;
    URB Urb;

    RtlZeroMemory(&Urb, sizeof(Urb));
    UsbBuildVendorRequest(&Urb,
                          URB_FUNCTION_VENDOR_DEVICE,
                          sizeof(struct _URB_CONTROL_VENDOR_OR_CLASS_REQUEST),
                          Read ? (USBD_TRANSFER_DIRECTION_IN | USBD_SHORT_TRANSFER_OK) : USBD_TRANSFER_DIRECTION_OUT,
                          0,
                          Request,
                          Value,
                          Index,
                          Buffer,
                          NULL,
                          Length,
                          NULL);
    Status = AsixSubmitSync(Adapter, &Urb);
    if (NT_SUCCESS(Status) && Read && Urb.UrbControlVendorClassRequest.TransferBufferLength != Length)
        Status = STATUS_DEVICE_DATA_ERROR;
    return Status;
}

static
NTSTATUS
AsixGetDescriptor(
    _In_ PASIX_ADAPTER Adapter,
    _In_ UCHAR Type,
    _In_ ULONG Length,
    _Outptr_ PVOID *Descriptor)
{
    NTSTATUS Status;
    PVOID Buffer;
    URB Urb;

    *Descriptor = NULL;
    Buffer = AsixAllocate(Length);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(&Urb, sizeof(Urb));
    UsbBuildGetDescriptorRequest(&Urb, sizeof(struct _URB_CONTROL_DESCRIPTOR_REQUEST),
                                 Type, 0, 0, Buffer, NULL, Length, NULL);
    Status = AsixSubmitSync(Adapter, &Urb);
    if (NT_SUCCESS(Status) && Urb.UrbControlDescriptorRequest.TransferBufferLength < Length)
        Status = STATUS_DEVICE_DATA_ERROR;
    if (!NT_SUCCESS(Status))
    {
        AsixFree(Buffer);
        return Status;
    }
    *Descriptor = Buffer;
    return STATUS_SUCCESS;
}

static
NTSTATUS
AsixIdentify(
    _Inout_ PASIX_ADAPTER Adapter)
{
    PUSB_CONFIGURATION_DESCRIPTOR Header;
    NTSTATUS Status;
    USHORT Length;
    ULONG Index;

    Status = AsixGetDescriptor(Adapter, USB_DEVICE_DESCRIPTOR_TYPE, sizeof(USB_DEVICE_DESCRIPTOR),
                               (PVOID *)&Adapter->DeviceDescriptor);
    if (!NT_SUCCESS(Status))
        return Status;

    for (Index = 0; Index < RTL_NUMBER_OF(AsixDevices); Index++)
    {
        if (AsixDevices[Index].Vendor == Adapter->DeviceDescriptor->idVendor &&
            AsixDevices[Index].Product == Adapter->DeviceDescriptor->idProduct)
        {
            break;
        }
    }
    if (Index == RTL_NUMBER_OF(AsixDevices))
        return STATUS_NOT_SUPPORTED;
    Adapter->Chip = AsixDevices[Index].Chip;

    Status = AsixGetDescriptor(Adapter, USB_CONFIGURATION_DESCRIPTOR_TYPE, sizeof(USB_CONFIGURATION_DESCRIPTOR),
                               (PVOID *)&Header);
    if (!NT_SUCCESS(Status))
        return Status;
    Length = Header->wTotalLength;
    AsixFree(Header);
    if (Length < sizeof(USB_CONFIGURATION_DESCRIPTOR))
        return STATUS_DEVICE_DATA_ERROR;

    return AsixGetDescriptor(Adapter, USB_CONFIGURATION_DESCRIPTOR_TYPE, Length,
                             (PVOID *)&Adapter->ConfigurationDescriptor);
}

static
NTSTATUS
AsixSelectConfiguration(
    _Inout_ PASIX_ADAPTER Adapter)
{
    USBD_INTERFACE_LIST_ENTRY Interfaces[2];
    NTSTATUS Status;
    ULONG Index;
    PURB Urb;

    RtlZeroMemory(Interfaces, sizeof(Interfaces));
    Interfaces[0].InterfaceDescriptor = USBD_ParseConfigurationDescriptorEx(Adapter->ConfigurationDescriptor,
                                                                            Adapter->ConfigurationDescriptor,
                                                                            0, 0, -1, -1, -1);
    if (!Interfaces[0].InterfaceDescriptor)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    Urb = USBD_CreateConfigurationRequestEx(Adapter->ConfigurationDescriptor, Interfaces);
    if (!Urb)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = AsixSubmitSync(Adapter, Urb);
    if (NT_SUCCESS(Status) && Interfaces[0].Interface)
    {
        for (Index = 0; Index < Interfaces[0].Interface->NumberOfPipes; Index++)
        {
            PUSBD_PIPE_INFORMATION Pipe = &Interfaces[0].Interface->Pipes[Index];

            if (Pipe->PipeType != UsbdPipeTypeBulk)
                continue;
            if (USB_ENDPOINT_DIRECTION_IN(Pipe->EndpointAddress))
            {
                Adapter->BulkIn = Pipe->PipeHandle;
            }
            else
            {
                Adapter->BulkOut = Pipe->PipeHandle;
                Adapter->BulkOutPacketSize = Pipe->MaximumPacketSize;
            }
        }
    }
    ExFreePool(Urb);

    if (!NT_SUCCESS(Status))
        return Status;
    if (!Adapter->BulkIn || !Adapter->BulkOut || !Adapter->BulkOutPacketSize)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    return STATUS_SUCCESS;
}

static
VOID
AsixResetPipe(
    _In_ PASIX_ADAPTER Adapter,
    _In_ USBD_PIPE_HANDLE Pipe)
{
    NTSTATUS Status;
    URB Urb;

    /* A pipe with transfers waiting behind the failed one refuses to be reset */
    RtlZeroMemory(&Urb, sizeof(Urb));
    Urb.UrbPipeRequest.Hdr.Length = sizeof(struct _URB_PIPE_REQUEST);
    Urb.UrbPipeRequest.Hdr.Function = URB_FUNCTION_ABORT_PIPE;
    Urb.UrbPipeRequest.PipeHandle = Pipe;
    AsixSubmitSync(Adapter, &Urb);

    RtlZeroMemory(&Urb, sizeof(Urb));
    Urb.UrbPipeRequest.Hdr.Length = sizeof(struct _URB_PIPE_REQUEST);
    Urb.UrbPipeRequest.Hdr.Function = URB_FUNCTION_RESET_PIPE;
    Urb.UrbPipeRequest.PipeHandle = Pipe;
    Status = AsixSubmitSync(Adapter, &Urb);
    if (!NT_SUCCESS(Status))
        DPRINT1("USBASIX: a pipe could not be reset (0x%08lx)\n", Status);
}

/* CHIP **********************************************************************/

static
BOOLEAN
AsixIsGigabit(
    _In_ PASIX_ADAPTER Adapter)
{
    return Adapter->Chip == Ax88179;
}

static
NTSTATUS
AsixWrite100(
    _In_ PASIX_ADAPTER Adapter,
    _In_ UCHAR Request,
    _In_ USHORT Value,
    _In_ USHORT Index)
{
    return AsixControl(Adapter, FALSE, Request, Value, Index, NULL, 0);
}

/* The index of a register block access is the number of bytes */
static
NTSTATUS
AsixWriteMac(
    _In_ PASIX_ADAPTER Adapter,
    _In_ UCHAR Register,
    _In_ USHORT Value,
    _In_ UCHAR Length)
{
    UCHAR Data[2];

    Data[0] = (UCHAR)Value;
    Data[1] = (UCHAR)(Value >> 8);
    return AsixControl(Adapter, FALSE, AX1000_ACCESS_MAC, Register, Length, Data, Length);
}

static
NTSTATUS
AsixReadPhy(
    _In_ PASIX_ADAPTER Adapter,
    _In_ UCHAR Register,
    _Out_ PUSHORT Value)
{
    UCHAR Data[2] = { 0, 0 };
    NTSTATUS Status;

    if (AsixIsGigabit(Adapter))
    {
        Status = AsixControl(Adapter, TRUE, AX1000_ACCESS_PHY, Adapter->PhyAddress, Register, Data, sizeof(Data));
    }
    else
    {
        AsixWrite100(Adapter, AX100_CMD_SOFT_MII, 0, 0);
        Status = AsixControl(Adapter, TRUE, AX100_CMD_READ_PHY, Adapter->PhyAddress, Register, Data, sizeof(Data));
        AsixWrite100(Adapter, AX100_CMD_HARD_MII, 0, 0);
    }
    *Value = Data[0] | (Data[1] << 8);
    return Status;
}

static
NTSTATUS
AsixWritePhy(
    _In_ PASIX_ADAPTER Adapter,
    _In_ UCHAR Register,
    _In_ USHORT Value)
{
    NTSTATUS Status;
    UCHAR Data[2];

    Data[0] = (UCHAR)Value;
    Data[1] = (UCHAR)(Value >> 8);
    if (AsixIsGigabit(Adapter))
        return AsixControl(Adapter, FALSE, AX1000_ACCESS_PHY, Adapter->PhyAddress, Register, Data, sizeof(Data));

    AsixWrite100(Adapter, AX100_CMD_SOFT_MII, 0, 0);
    Status = AsixControl(Adapter, FALSE, AX100_CMD_WRITE_PHY, Adapter->PhyAddress, Register, Data, sizeof(Data));
    AsixWrite100(Adapter, AX100_CMD_HARD_MII, 0, 0);
    return Status;
}

static
BOOLEAN
AsixIsValidMac(
    _In_reads_(ASIX_MAC_LENGTH) const UCHAR *Mac)
{
    return !(Mac[0] & 0x01) && (Mac[0] | Mac[1] | Mac[2] | Mac[3] | Mac[4] | Mac[5]) != 0;
}

static
NTSTATUS
AsixReadMacAddress(
    _Inout_ PASIX_ADAPTER Adapter)
{
    NTSTATUS Status;
    USHORT Word;

    if (AsixIsGigabit(Adapter))
    {
        Status = AsixControl(Adapter, TRUE, AX1000_ACCESS_MAC, AX1000_REG_NODE_ID, ASIX_MAC_LENGTH,
                             Adapter->MacAddress, ASIX_MAC_LENGTH);
    }
    else
    {
        Status = AsixControl(Adapter, TRUE, AX100_CMD_READ_NODE_ID, 0, 0, Adapter->MacAddress, ASIX_MAC_LENGTH);
        if (NT_SUCCESS(Status) && !AsixIsValidMac(Adapter->MacAddress))
        {
            /* AX88772B leaves the register zero: the address is in its EEPROM */
            for (Word = 0; NT_SUCCESS(Status) && Word < ASIX_MAC_LENGTH / 2; Word++)
            {
                Status = AsixControl(Adapter, TRUE, AX100_CMD_READ_EEPROM, AX100_EEPROM_NODE_ID + Word, 0,
                                     &Adapter->MacAddress[Word * 2], 2);
            }
        }
    }
    if (NT_SUCCESS(Status) && !AsixIsValidMac(Adapter->MacAddress))
        Status = STATUS_DEVICE_DATA_ERROR;
    return Status;
}

/* Multicast frames are not filtered by the chip: the protocols drop those they did not ask for */
static
NTSTATUS
AsixApplyPacketFilter(
    _In_ PASIX_ADAPTER Adapter)
{
    ULONG Filter = Adapter->PacketFilter;
    USHORT Control;

    if (AsixIsGigabit(Adapter))
    {
        Control = AX1000_RX_CTL_START | AX1000_RX_CTL_DROP_CRC;
        if (Filter & (NDIS_PACKET_TYPE_BROADCAST | NDIS_PACKET_TYPE_PROMISCUOUS))
            Control |= AX1000_RX_CTL_AB;
        if (Filter & (NDIS_PACKET_TYPE_MULTICAST | NDIS_PACKET_TYPE_ALL_MULTICAST | NDIS_PACKET_TYPE_PROMISCUOUS))
            Control |= AX1000_RX_CTL_AMALL;
        if (Filter & NDIS_PACKET_TYPE_PROMISCUOUS)
            Control |= AX1000_RX_CTL_PRO;
        return AsixWriteMac(Adapter, AX1000_REG_RX_CTL, Control, 2);
    }

    Control = AX100_RX_CTL_SO | (Adapter->Chip == Ax88772B ? AX100_RX_CTL_HEADER_1 : AX100_RX_CTL_BURST_16K);
    if (Filter & (NDIS_PACKET_TYPE_BROADCAST | NDIS_PACKET_TYPE_PROMISCUOUS))
        Control |= AX100_RX_CTL_AB;
    if (Filter & (NDIS_PACKET_TYPE_MULTICAST | NDIS_PACKET_TYPE_ALL_MULTICAST | NDIS_PACKET_TYPE_PROMISCUOUS))
        Control |= AX100_RX_CTL_AMALL;
    if (Filter & NDIS_PACKET_TYPE_PROMISCUOUS)
        Control |= AX100_RX_CTL_PRO;
    return AsixWrite100(Adapter, AX100_CMD_WRITE_RX_CTL, Control, 0);
}

static
NTSTATUS
AsixStart100(
    _Inout_ PASIX_ADAPTER Adapter)
{
    static const struct
    {
        UCHAR Value;
        USHORT Milliseconds;
    } Resets[] =
    {
        { AX100_SW_RESET_IPPD | AX100_SW_RESET_PRL, 250 },
        { AX100_SW_RESET_IPRL | AX100_SW_RESET_PRL, 600 },
        { 0, 40 },
        { AX100_SW_RESET_IPRL | AX100_SW_RESET_PRL, 40 },
    };
    UCHAR PhyAddresses[2];
    BOOLEAN Internal;
    NTSTATUS Status;
    ULONG Index;

    Status = AsixWrite100(Adapter, AX100_CMD_WRITE_GPIO,
                          AX100_GPIO_RELOAD_EEPROM | (Adapter->Chip == Ax88772 ? AX100_GPIO_2_HIGH : 0), 0);
    if (!NT_SUCCESS(Status))
        return Status;
    NdisMSleep(40000);

    /* The second address is the primary PHY: 0x10 is the one inside the chip */
    Adapter->PhyAddress = AX100_INTERNAL_PHY;
    if (NT_SUCCESS(AsixControl(Adapter, TRUE, AX100_CMD_READ_PHY_ADDR, 0, 0, PhyAddresses, sizeof(PhyAddresses))) &&
        (PhyAddresses[1] & 0xE0) != 0xE0)
    {
        Adapter->PhyAddress = PhyAddresses[1] & 0x1F;
    }
    Internal = (Adapter->PhyAddress == AX100_INTERNAL_PHY);

    Status = AsixWrite100(Adapter, AX100_CMD_WRITE_PHY_SELECT,
                          (Internal ? AX100_PHY_SELECT_INTERNAL : 0) |
                              (Adapter->Chip == Ax88772 ? 0 : AX100_PHY_SELECT_MAC_MODE), 0);
    if (!NT_SUCCESS(Status))
        return Status;
    NdisMSleep(40000);

    for (Index = 0; Index < RTL_NUMBER_OF(Resets); Index++)
    {
        Status = AsixWrite100(Adapter, AX100_CMD_WRITE_SW_RESET, Resets[Index].Value, 0);
        if (!NT_SUCCESS(Status))
            return Status;
        NdisMSleep(Resets[Index].Milliseconds * 1000);
    }
    AsixWrite100(Adapter, AX100_CMD_WRITE_RX_CTL, 0, 0);

    Status = AsixReadMacAddress(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;
    AsixControl(Adapter, FALSE, AX100_CMD_WRITE_NODE_ID, 0, 0, Adapter->MacAddress, ASIX_MAC_LENGTH);
    AsixWrite100(Adapter, AX100_CMD_WRITE_IPG, 0x0C15, 0x0012);

    /* AX88772B has the burst size in a register of its own: 16 KB */
    if (Adapter->Chip == Ax88772B)
        AsixWrite100(Adapter, AX100_CMD_WRITE_RX_BURST, 0x8400, 0x851E);

    AsixWritePhy(Adapter, MII_ANAR, MII_AN_ALL_100);
    return AsixWritePhy(Adapter, MII_BMCR, MII_BMCR_AN_RESTART);
}

static
NTSTATUS
AsixStart1000(
    _Inout_ PASIX_ADAPTER Adapter)
{
    NTSTATUS Status;
    UCHAR Zero = 0;

    Adapter->PhyAddress = AX1000_PHY;

    Status = AsixWriteMac(Adapter, AX1000_REG_PHY_POWER, 0, 2);
    if (NT_SUCCESS(Status))
        Status = AsixWriteMac(Adapter, AX1000_REG_PHY_POWER, AX1000_PHY_POWER_IPRL, 2);
    if (!NT_SUCCESS(Status))
        return Status;
    NdisMSleep(250000);
    Status = AsixWriteMac(Adapter, AX1000_REG_CLOCK, AX1000_CLOCK_ACS | AX1000_CLOCK_BCS, 1);
    if (!NT_SUCCESS(Status))
        return Status;
    NdisMSleep(100000);

    /* AX88179A: use the frame layout of the older chips */
    if (Adapter->DeviceDescriptor->idVendor == 0x0B95 && Adapter->DeviceDescriptor->idProduct == 0x1790 &&
        Adapter->DeviceDescriptor->bcdDevice >= 0x0200)
    {
        AsixControl(Adapter, FALSE, AX1000_FW_MODE, 0, 1, &Zero, sizeof(Zero));
    }

    Status = AsixReadMacAddress(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;
    AsixControl(Adapter, FALSE, AX1000_ACCESS_MAC, AX1000_REG_NODE_ID, ASIX_MAC_LENGTH,
                Adapter->MacAddress, ASIX_MAC_LENGTH);

    AsixWriteMac(Adapter, AX1000_REG_PAUSE_LOW, 0x34, 1);
    AsixWriteMac(Adapter, AX1000_REG_PAUSE_HIGH, 0x52, 1);
    AsixWriteMac(Adapter, AX1000_REG_TX_CHECKSUM, 0, 1);
    AsixWriteMac(Adapter, AX1000_REG_RX_CHECKSUM, 0, 1);
    AsixWriteMac(Adapter, AX1000_REG_MONITOR, 0, 1);
    AsixWriteMac(Adapter, AX1000_REG_MEDIUM,
                 AX1000_MEDIUM_GIGABIT | AX1000_MEDIUM_FD | AX1000_MEDIUM_RFC | AX1000_MEDIUM_TFC | AX1000_MEDIUM_RE, 2);

    AsixWritePhy(Adapter, MII_ANAR, MII_AN_ALL_100);
    AsixWritePhy(Adapter, MII_GBCR, MII_GBCR_FULL);
    return AsixWritePhy(Adapter, MII_BMCR, MII_BMCR_AN_RESTART);
}

static
VOID
AsixStopChip(
    _In_ PASIX_ADAPTER Adapter)
{
    if (AsixIsGigabit(Adapter))
    {
        AsixWriteMac(Adapter, AX1000_REG_RX_CTL, 0, 2);
        AsixWriteMac(Adapter, AX1000_REG_PHY_POWER, AX1000_PHY_POWER_BZ | AX1000_PHY_POWER_IPRL, 2);
        AsixWriteMac(Adapter, AX1000_REG_CLOCK, 0, 1);
    }
    else
    {
        AsixWrite100(Adapter, AX100_CMD_WRITE_RX_CTL, 0, 0);
    }
}

/* Tells the MAC what the PHY agreed on */
static
NTSTATUS
AsixApplyMedium(
    _In_ PASIX_ADAPTER Adapter)
{
    /* Bulk IN: control, timer (2), size in KB, gap */
    static UCHAR const BulkSettings[4][5] =
    {
        { 7, 0x4F, 0x00, 0x12, 0xFF },
        { 7, 0x20, 0x03, 0x16, 0xFF },
        { 7, 0xAE, 0x07, 0x18, 0xFF },
        { 7, 0xCC, 0x4C, 0x18, 0x08 },
    };
    UCHAR LinkStatus = 0, Bulk[5];
    USHORT Medium;
    ULONG Index;

    if (!AsixIsGigabit(Adapter))
    {
        Medium = AX100_MEDIUM_RE | AX100_MEDIUM_ALWAYS;
        if (Adapter->FullDuplex)
            Medium |= AX100_MEDIUM_FD;
        if (Adapter->FlowControl)
            Medium |= AX100_MEDIUM_RFC | AX100_MEDIUM_TFC;
        if (Adapter->LinkSpeed == 100000000ULL)
            Medium |= AX100_MEDIUM_100;
        return AsixWrite100(Adapter, AX100_CMD_WRITE_MEDIUM, Medium, 0);
    }

    AsixControl(Adapter, TRUE, AX1000_ACCESS_MAC, AX1000_REG_LINK_STATUS, 1, &LinkStatus, 1);
    Medium = AX1000_MEDIUM_RE;
    if (Adapter->FullDuplex)
        Medium |= AX1000_MEDIUM_FD;
    if (Adapter->FlowControl)
        Medium |= AX1000_MEDIUM_RFC | AX1000_MEDIUM_TFC;
    Index = 3;
    if (Adapter->LinkSpeed == 1000000000ULL)
    {
        Medium |= AX1000_MEDIUM_GIGABIT | AX1000_MEDIUM_125MHZ;
        if (LinkStatus & AX1000_LINK_USB_SS)
            Index = 0;
        else if (LinkStatus & AX1000_LINK_USB_HS)
            Index = 1;
    }
    else if (Adapter->LinkSpeed == 100000000ULL)
    {
        Medium |= AX1000_MEDIUM_100;
        if (LinkStatus & (AX1000_LINK_USB_SS | AX1000_LINK_USB_HS))
            Index = 2;
    }
    RtlCopyMemory(Bulk, BulkSettings[Index], sizeof(Bulk));
    AsixControl(Adapter, FALSE, AX1000_ACCESS_MAC, AX1000_REG_RX_BULK, sizeof(Bulk), Bulk, sizeof(Bulk));
    return AsixWriteMac(Adapter, AX1000_REG_MEDIUM, Medium, 2);
}

/* SEND **********************************************************************/

static
VOID
AsixIoStarted(
    _In_ PASIX_ADAPTER Adapter)
{
    if (InterlockedIncrement(&Adapter->PendingIo) == 1)
        KeClearEvent(&Adapter->IdleEvent);
}

static
VOID
AsixIoFinished(
    _In_ PASIX_ADAPTER Adapter)
{
    if (InterlockedDecrement(&Adapter->PendingIo) == 0)
        KeSetEvent(&Adapter->IdleEvent, IO_NO_INCREMENT, FALSE);
}

static
VOID
AsixSubmitBulk(
    _In_ PASIX_ADAPTER Adapter,
    _In_ PIRP Irp,
    _Inout_ PURB Urb,
    _In_ USBD_PIPE_HANDLE Pipe,
    _In_ PUCHAR Buffer,
    _In_ ULONG Length,
    _In_ BOOLEAN In,
    _In_ PIO_COMPLETION_ROUTINE Completion,
    _In_ PVOID Context)
{
    PIO_STACK_LOCATION Stack;

    RtlZeroMemory(Urb, sizeof(*Urb));
    UsbBuildInterruptOrBulkTransferRequest(Urb, sizeof(struct _URB_BULK_OR_INTERRUPT_TRANSFER), Pipe, Buffer, NULL,
                                           Length,
                                           In ? (USBD_TRANSFER_DIRECTION_IN | USBD_SHORT_TRANSFER_OK) :
                                                USBD_TRANSFER_DIRECTION_OUT,
                                           NULL);
    IoReuseIrp(Irp, STATUS_NOT_SUPPORTED);
    Stack = IoGetNextIrpStackLocation(Irp);
    Stack->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    Stack->Parameters.DeviceIoControl.IoControlCode = IOCTL_INTERNAL_USB_SUBMIT_URB;
    Stack->Parameters.Others.Argument1 = Urb;
    IoSetCompletionRoutine(Irp, Completion, Context, TRUE, TRUE, TRUE);
    IoCallDriver(Adapter->LowerDeviceObject, Irp);
}

static
VOID
AsixCompleteNbls(
    _In_ PASIX_ADAPTER Adapter,
    _In_opt_ PNET_BUFFER_LIST Nbls)
{
    if (Nbls)
    {
        NdisMSendNetBufferListsComplete(Adapter->MiniportAdapterHandle, Nbls,
                                        KeGetCurrentIrql() == DISPATCH_LEVEL ?
                                            NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL : 0);
    }
}

/* With TxLock held: Count buffers of the list are done. Returns TRUE if the caller has to complete it. */
static
BOOLEAN
AsixFinishBuffers(
    _Inout_ PNET_BUFFER_LIST Nbl,
    _In_ ULONG Count,
    _In_ NDIS_STATUS Status)
{
    if (Status != NDIS_STATUS_SUCCESS)
        NET_BUFFER_LIST_STATUS(Nbl) = Status;
    ASIX_NBL_COUNT(Nbl) -= Count;
    return ASIX_NBL_COUNT(Nbl) == 0;
}

/* Gives back what has not reached the USB stack yet */
static
VOID
AsixFlushTx(
    _Inout_ PASIX_ADAPTER Adapter,
    _In_ NDIS_STATUS Status)
{
    PNET_BUFFER_LIST Nbl, Done = NULL;
    PNET_BUFFER NetBuffer;
    ULONG Count;
    KIRQL Irql;

    KeAcquireSpinLock(&Adapter->TxLock, &Irql);
    while ((Nbl = Adapter->TxHead) != NULL)
    {
        Adapter->TxHead = NET_BUFFER_LIST_NEXT_NBL(Nbl);
        NET_BUFFER_LIST_NEXT_NBL(Nbl) = NULL;
        Count = 0;
        for (NetBuffer = ASIX_NBL_NEXT_NB(Nbl); NetBuffer; NetBuffer = NET_BUFFER_NEXT_NB(NetBuffer))
            Count++;
        if (AsixFinishBuffers(Nbl, Count, Status))
        {
            NET_BUFFER_LIST_NEXT_NBL(Nbl) = Done;
            Done = Nbl;
        }
    }
    Adapter->TxTail = NULL;
    KeReleaseSpinLock(&Adapter->TxLock, Irql);
    AsixCompleteNbls(Adapter, Done);
}

static
NTSTATUS
NTAPI
AsixTxComplete(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context)
{
    PASIX_TX Tx = Context;
    PASIX_ADAPTER Adapter = Tx->Adapter;
    NTSTATUS Status = Irp->IoStatus.Status;
    PNET_BUFFER_LIST Nbl;
    BOOLEAN Complete;
    KIRQL Irql;

    UNREFERENCED_PARAMETER(DeviceObject);

    KeAcquireSpinLock(&Adapter->TxLock, &Irql);
    Nbl = Tx->Nbl;
    Tx->Nbl = NULL;
    Tx->Busy = FALSE;
    Tx->Next = Adapter->TxFree;
    Adapter->TxFree = Tx;
    Adapter->TxOutstanding--;
    Adapter->TxCompleted++;
    if (NT_SUCCESS(Status))
        Adapter->XmitOk++;
    else
        Adapter->XmitError++;
    Complete = AsixFinishBuffers(Nbl, 1, NT_SUCCESS(Status) ? NDIS_STATUS_SUCCESS : NDIS_STATUS_FAILURE);
    KeReleaseSpinLock(&Adapter->TxLock, Irql);

    if (Complete)
        AsixCompleteNbls(Adapter, Nbl);

    if (!NT_SUCCESS(Status) && Status != STATUS_CANCELLED && Adapter->Running)
    {
        InterlockedExchange(&Adapter->TxFailed, 1);
        KeSetEvent(&Adapter->WakeEvent, IO_NO_INCREMENT, FALSE);
    }
    AsixPumpTx(Adapter);
    AsixIoFinished(Adapter);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static
BOOLEAN
AsixCopyNetBuffer(
    _In_ PNET_BUFFER NetBuffer,
    _Out_writes_bytes_(NetBuffer->DataLength) PUCHAR Destination)
{
    ULONG Offset = NET_BUFFER_CURRENT_MDL_OFFSET(NetBuffer);
    ULONG Left = NET_BUFFER_DATA_LENGTH(NetBuffer);
    PMDL Mdl = NET_BUFFER_CURRENT_MDL(NetBuffer);
    PUCHAR Source;
    ULONG Chunk;

    for (; Left && Mdl; Mdl = Mdl->Next)
    {
        Chunk = MmGetMdlByteCount(Mdl);
        if (Offset >= Chunk)
        {
            Offset -= Chunk;
            continue;
        }
        Source = MmGetSystemAddressForMdlSafe(Mdl, NormalPagePriority);
        if (!Source)
            return FALSE;
        Chunk = min(Chunk - Offset, Left);
        RtlCopyMemory(Destination, Source + Offset, Chunk);
        Destination += Chunk;
        Left -= Chunk;
        Offset = 0;
    }
    return Left == 0;
}

/* Builds the transfer of one frame; returns its length, 0 if the frame cannot be sent */
static
ULONG
AsixBuildFrame(
    _In_ PASIX_ADAPTER Adapter,
    _In_ PNET_BUFFER NetBuffer,
    _Out_writes_bytes_(ASIX_TX_BUFFER_SIZE) PUCHAR Buffer)
{
    ULONG Length = NET_BUFFER_DATA_LENGTH(NetBuffer);
    ULONG HeaderSize = AsixIsGigabit(Adapter) ? AX1000_HEADER_SIZE : AX100_HEADER_SIZE;
    PULONG Header = (PULONG)Buffer;
    ULONG Total;

    if (Length < ASIX_HEADER_LENGTH || Length > ASIX_MAX_FRAME || !AsixCopyNetBuffer(NetBuffer, Buffer + HeaderSize))
        return 0;
    if (Length < ASIX_MIN_FRAME)
    {
        RtlZeroMemory(Buffer + HeaderSize + Length, ASIX_MIN_FRAME - Length);
        Length = ASIX_MIN_FRAME;
    }

    Total = HeaderSize + Length;
    if (AsixIsGigabit(Adapter))
    {
        Header[0] = Length;
        Header[1] = 0;
        /* A transfer that ends with a full packet would need an empty one after it: an empty frame does the same */
        if (Total % Adapter->BulkOutPacketSize == 0)
        {
            Header = (PULONG)(Buffer + Total);
            RtlZeroMemory(Header, AX1000_HEADER_SIZE);
            ((UNALIGNED ULONG *)Header)[1] = AX1000_TX_PADDING;
            Total += AX1000_HEADER_SIZE;
        }
    }
    else
    {
        Header[0] = Length | ((~Length & 0xFFFF) << 16);
        if (Total % Adapter->BulkOutPacketSize == 0)
        {
            *(UNALIGNED ULONG *)(Buffer + Total) = 0xFFFF0000;
            Total += AX100_HEADER_SIZE;
        }
    }
    return Total;
}

/* Hands queued frames to the USB stack, from one processor at a time so that they stay in order */
static
VOID
AsixPumpTx(
    _Inout_ PASIX_ADAPTER Adapter)
{
    PNET_BUFFER_LIST Nbl, Done = NULL;
    PNET_BUFFER NetBuffer;
    ULONG Length;
    PASIX_TX Tx;
    KIRQL Irql;

    KeAcquireSpinLock(&Adapter->TxLock, &Irql);
    if (Adapter->TxPumping)
    {
        Adapter->TxPumpAgain = TRUE;
        KeReleaseSpinLock(&Adapter->TxLock, Irql);
        return;
    }
    Adapter->TxPumping = TRUE;
    do
    {
        Adapter->TxPumpAgain = FALSE;
        while (Adapter->Running && Adapter->Connected && (Nbl = Adapter->TxHead) != NULL &&
               (Tx = Adapter->TxFree) != NULL)
        {
            NetBuffer = ASIX_NBL_NEXT_NB(Nbl);
            ASIX_NBL_NEXT_NB(Nbl) = NET_BUFFER_NEXT_NB(NetBuffer);
            if (!ASIX_NBL_NEXT_NB(Nbl))
            {
                Adapter->TxHead = NET_BUFFER_LIST_NEXT_NBL(Nbl);
                if (!Adapter->TxHead)
                    Adapter->TxTail = NULL;
                NET_BUFFER_LIST_NEXT_NBL(Nbl) = NULL;
            }

            Length = AsixBuildFrame(Adapter, NetBuffer, Tx->Buffer);
            if (!Length)
            {
                Adapter->XmitError++;
                if (AsixFinishBuffers(Nbl, 1, NDIS_STATUS_INVALID_LENGTH))
                {
                    NET_BUFFER_LIST_NEXT_NBL(Nbl) = Done;
                    Done = Nbl;
                }
                continue;
            }

            Adapter->TxFree = Tx->Next;
            Adapter->TxOutstanding++;
            Tx->Nbl = Nbl;
            Tx->Busy = TRUE;
            AsixIoStarted(Adapter);
            KeReleaseSpinLock(&Adapter->TxLock, Irql);
            AsixSubmitBulk(Adapter, Tx->Irp, &Tx->Urb, Adapter->BulkOut, Tx->Buffer, Length, FALSE,
                           AsixTxComplete, Tx);
            KeAcquireSpinLock(&Adapter->TxLock, &Irql);
        }
    } while (Adapter->TxPumpAgain);
    Adapter->TxPumping = FALSE;
    KeReleaseSpinLock(&Adapter->TxLock, Irql);

    AsixCompleteNbls(Adapter, Done);
}

static
VOID
NTAPI
AsixSendNetBufferLists(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ NDIS_PORT_NUMBER PortNumber,
    _In_ ULONG SendFlags)
{
    PASIX_ADAPTER Adapter = MiniportAdapterContext;
    PNET_BUFFER_LIST Nbl, Next, Done = NULL;
    PNET_BUFFER NetBuffer;
    NDIS_STATUS Status;
    ULONG Count;
    KIRQL Irql;

    UNREFERENCED_PARAMETER(PortNumber);
    UNREFERENCED_PARAMETER(SendFlags);

    KeAcquireSpinLock(&Adapter->TxLock, &Irql);
    for (Nbl = NetBufferLists; Nbl; Nbl = Next)
    {
        Next = NET_BUFFER_LIST_NEXT_NBL(Nbl);
        NET_BUFFER_LIST_NEXT_NBL(Nbl) = NULL;

        Count = 0;
        for (NetBuffer = NET_BUFFER_LIST_FIRST_NB(Nbl); NetBuffer; NetBuffer = NET_BUFFER_NEXT_NB(NetBuffer))
            Count++;

        if (!Adapter->Running)
            Status = NDIS_STATUS_PAUSED;
        else if (!Adapter->Connected)
            Status = NDIS_STATUS_MEDIA_DISCONNECTED;
        else
            Status = NDIS_STATUS_SUCCESS;
        NET_BUFFER_LIST_STATUS(Nbl) = Status;

        if (Status != NDIS_STATUS_SUCCESS || !Count)
        {
            NET_BUFFER_LIST_NEXT_NBL(Nbl) = Done;
            Done = Nbl;
            continue;
        }

        ASIX_NBL_COUNT(Nbl) = Count;
        ASIX_NBL_NEXT_NB(Nbl) = NET_BUFFER_LIST_FIRST_NB(Nbl);
        if (Adapter->TxTail)
            NET_BUFFER_LIST_NEXT_NBL(Adapter->TxTail) = Nbl;
        else
            Adapter->TxHead = Nbl;
        Adapter->TxTail = Nbl;
    }
    KeReleaseSpinLock(&Adapter->TxLock, Irql);

    AsixCompleteNbls(Adapter, Done);
    AsixPumpTx(Adapter);
}

/* Sends leave the queue within milliseconds, and a stalled one is cancelled by the thread */
static
VOID
NTAPI
AsixCancelSend(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PVOID CancelId)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(CancelId);
}

/* RECEIVE *******************************************************************/

/* Adds a frame that lies in the transfer buffer to the list to indicate */
static
VOID
AsixAddFrame(
    _Inout_ PASIX_ADAPTER Adapter,
    _In_reads_bytes_(Length) PUCHAR Frame,
    _In_ ULONG Length,
    _Inout_ PNET_BUFFER_LIST **Tail,
    _Inout_ PULONG Count)
{
    PNET_BUFFER_LIST Nbl;
    PMDL Mdl;

    if (Length < ASIX_HEADER_LENGTH || Length > ASIX_MAX_FRAME)
    {
        Adapter->RcvError++;
        return;
    }

    Mdl = IoAllocateMdl(Frame, Length, FALSE, FALSE, NULL);
    if (!Mdl)
    {
        Adapter->RcvNoBuffer++;
        return;
    }
    MmBuildMdlForNonPagedPool(Mdl);
    Nbl = NdisAllocateNetBufferAndNetBufferList(Adapter->NblPool, 0, 0, Mdl, 0, Length);
    if (!Nbl)
    {
        IoFreeMdl(Mdl);
        Adapter->RcvNoBuffer++;
        return;
    }
    Nbl->SourceHandle = Adapter->MiniportAdapterHandle;
    NET_BUFFER_LIST_NEXT_NBL(Nbl) = NULL;
    **Tail = Nbl;
    *Tail = &NET_BUFFER_LIST_NEXT_NBL(Nbl);
    (*Count)++;
}

static
VOID
AsixSplit100(
    _Inout_ PASIX_ADAPTER Adapter,
    _In_reads_bytes_(Total) PUCHAR Buffer,
    _In_ ULONG Total,
    _Inout_ PNET_BUFFER_LIST *Tail,
    _Inout_ PULONG Count)
{
    ULONG Offset, Header, Length;

    for (Offset = 0; Offset + AX100_HEADER_SIZE <= Total; Offset += (Length + 1) & ~1UL)
    {
        Header = *(UNALIGNED ULONG *)(Buffer + Offset);
        Offset += AX100_HEADER_SIZE;
        Length = Header & 0xFFFF;
        if ((Header >> 16) != (~Length & 0xFFFF) || Length > Total - Offset)
        {
            Adapter->RcvError++;
            break;
        }
        if (Length)
            AsixAddFrame(Adapter, Buffer + Offset, Length, &Tail, Count);
    }
}

/* Frames on 8-byte boundaries, then one status word per frame, then the count and the place of the status words */
static
VOID
AsixSplit1000(
    _Inout_ PASIX_ADAPTER Adapter,
    _In_reads_bytes_(Total) PUCHAR Buffer,
    _In_ ULONG Total,
    _Inout_ PNET_BUFFER_LIST *Tail,
    _Inout_ PULONG Count)
{
    ULONG Trailer, Frames, StatusOffset, FramesEnd, Offset = 0, Status, Length;

    if (Total < sizeof(ULONG))
        return;
    Trailer = *(UNALIGNED ULONG *)(Buffer + Total - sizeof(ULONG));
    Frames = Trailer & 0xFFFF;
    StatusOffset = FramesEnd = Trailer >> 16;

    for (; Frames; Frames--)
    {
        if (StatusOffset + 2 * sizeof(ULONG) > Total)
        {
            Adapter->RcvError++;
            break;
        }
        Status = *(UNALIGNED ULONG *)(Buffer + StatusOffset);
        StatusOffset += sizeof(ULONG);
        Length = AX1000_RX_LENGTH(Status);
        /* AX88179A puts empty status words in between */
        if (!Length)
            continue;
        if (Offset + Length > FramesEnd)
        {
            Adapter->RcvError++;
            break;
        }
        if (Status & AX1000_RX_BAD)
            Adapter->RcvError++;
        else
            AsixAddFrame(Adapter, Buffer + Offset, Length, &Tail, Count);
        Offset += (Length + 7) & ~7UL;
    }
}

static
VOID
AsixIndicateTransfer(
    _Inout_ PASIX_ADAPTER Adapter,
    _In_reads_bytes_(Total) PUCHAR Buffer,
    _In_ ULONG Total)
{
    PNET_BUFFER_LIST Head = NULL, Nbl;
    ULONG Count = 0;
    PMDL Mdl;

    if (AsixIsGigabit(Adapter))
        AsixSplit1000(Adapter, Buffer, Total, &Head, &Count);
    else
        AsixSplit100(Adapter, Buffer, Total, &Head, &Count);
    if (!Head)
        return;

    /* With the resources flag NDIS is done with the lists when the call returns, so the buffer can be used again */
    NdisMIndicateReceiveNetBufferLists(Adapter->MiniportAdapterHandle, Head, NDIS_DEFAULT_PORT_NUMBER, Count,
                                       NDIS_RECEIVE_FLAGS_RESOURCES |
                                           (KeGetCurrentIrql() == DISPATCH_LEVEL ?
                                               NDIS_RECEIVE_FLAGS_DISPATCH_LEVEL : 0));
    Adapter->RcvOk += Count;

    while ((Nbl = Head) != NULL)
    {
        Head = NET_BUFFER_LIST_NEXT_NBL(Nbl);
        NET_BUFFER_LIST_NEXT_NBL(Nbl) = NULL;
        Mdl = NET_BUFFER_FIRST_MDL(NET_BUFFER_LIST_FIRST_NB(Nbl));
        NdisFreeNetBufferList(Nbl);
        IoFreeMdl(Mdl);
    }
}

static
NTSTATUS
NTAPI
AsixRxComplete(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context)
{
    PASIX_RX Rx = Context;
    PASIX_ADAPTER Adapter = Rx->Adapter;
    NTSTATUS Status = Irp->IoStatus.Status;
    ULONG Length = Rx->Urb.UrbBulkOrInterruptTransfer.TransferBufferLength;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (NT_SUCCESS(Status) && Adapter->Running)
        AsixIndicateTransfer(Adapter, Rx->Buffer, min(Length, ASIX_RX_BUFFER_SIZE));

    InterlockedExchange(&Rx->Active, 0);
    if (Adapter->Running)
    {
        if (NT_SUCCESS(Status))
        {
            /* Not from here: a transfer that completes at once would come back on the same stack */
            KeInsertQueueDpc(&Rx->Dpc, NULL, NULL);
        }
        else if (Status != STATUS_CANCELLED)
        {
            Adapter->RcvError++;
            InterlockedExchange(&Adapter->RxFailed, 1);
            KeSetEvent(&Adapter->WakeEvent, IO_NO_INCREMENT, FALSE);
        }
    }
    AsixIoFinished(Adapter);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static
VOID
AsixStartRx(
    _Inout_ PASIX_RX Rx)
{
    PASIX_ADAPTER Adapter = Rx->Adapter;

    if (InterlockedCompareExchange(&Rx->Active, 1, 0) != 0)
        return;
    /* Counted before Running is looked at, so that whoever clears Running waits for this transfer */
    AsixIoStarted(Adapter);
    KeMemoryBarrier();
    if (!Adapter->Running)
    {
        InterlockedExchange(&Rx->Active, 0);
        AsixIoFinished(Adapter);
        return;
    }
    AsixSubmitBulk(Adapter, Rx->Irp, &Rx->Urb, Adapter->BulkIn, Rx->Buffer, ASIX_RX_BUFFER_SIZE, TRUE,
                   AsixRxComplete, Rx);
}

static
VOID
NTAPI
AsixRxDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2)
{
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);

    AsixStartRx(Context);
}

static
VOID
NTAPI
AsixReturnNetBufferLists(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ ULONG ReturnFlags)
{
    /* Every receive is indicated with the resources flag */
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(NetBufferLists);
    UNREFERENCED_PARAMETER(ReturnFlags);
}

static
VOID
AsixStartReceiving(
    _Inout_ PASIX_ADAPTER Adapter)
{
    ULONG Index;

    for (Index = 0; Index < ASIX_RX_COUNT; Index++)
        AsixStartRx(&Adapter->Rx[Index]);
}

static
VOID
AsixCancelTx(
    _In_ PASIX_ADAPTER Adapter)
{
    ULONG Index;

    for (Index = 0; Index < ASIX_TX_COUNT; Index++)
    {
        if (Adapter->Tx[Index].Busy)
            IoCancelIrp(Adapter->Tx[Index].Irp);
    }
}

/* Stops all transfers and waits until the USB stack has given them back */
static
VOID
AsixStopIo(
    _Inout_ PASIX_ADAPTER Adapter,
    _In_ NDIS_STATUS SendStatus)
{
    LARGE_INTEGER Timeout;
    ULONG Index;

    Adapter->Running = FALSE;
    KeMemoryBarrier();
    KeFlushQueuedDpcs();
    AsixFlushTx(Adapter, SendStatus);

    Timeout.QuadPart = -10000LL * 100;
    do
    {
        for (Index = 0; Index < ASIX_RX_COUNT; Index++)
        {
            if (Adapter->Rx[Index].Active)
                IoCancelIrp(Adapter->Rx[Index].Irp);
        }
        AsixCancelTx(Adapter);
    } while (KeWaitForSingleObject(&Adapter->IdleEvent, Executive, KernelMode, FALSE, &Timeout) == STATUS_TIMEOUT);
    KeFlushQueuedDpcs();
}

/* LINK **********************************************************************/

static
VOID
AsixFillLinkState(
    _In_ PASIX_ADAPTER Adapter,
    _Out_ PNDIS_LINK_STATE LinkState)
{
    RtlZeroMemory(LinkState, sizeof(*LinkState));
    LinkState->Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    LinkState->Header.Revision = NDIS_LINK_STATE_REVISION_1;
    LinkState->Header.Size = sizeof(*LinkState);
    LinkState->MediaConnectState = Adapter->Connected ? MediaConnectStateConnected : MediaConnectStateDisconnected;
    LinkState->MediaDuplexState = Adapter->FullDuplex ? MediaDuplexStateFull : MediaDuplexStateHalf;
    LinkState->XmitLinkSpeed = Adapter->LinkSpeed;
    LinkState->RcvLinkSpeed = Adapter->LinkSpeed;
    LinkState->PauseFunctions = Adapter->FlowControl ? NdisPauseFunctionsSendAndReceive : NdisPauseFunctionsUnsupported;
    LinkState->AutoNegotiationFlags = NDIS_LINK_STATE_XMIT_LINK_SPEED_AUTO_NEGOTIATED |
                                      NDIS_LINK_STATE_RCV_LINK_SPEED_AUTO_NEGOTIATED |
                                      NDIS_LINK_STATE_DUPLEX_AUTO_NEGOTIATED;
}

static
VOID
AsixIndicateLinkState(
    _In_ PASIX_ADAPTER Adapter)
{
    NDIS_STATUS_INDICATION Indication;
    NDIS_LINK_STATE LinkState;

    AsixFillLinkState(Adapter, &LinkState);
    RtlZeroMemory(&Indication, sizeof(Indication));
    Indication.Header.Type = NDIS_OBJECT_TYPE_STATUS_INDICATION;
    Indication.Header.Revision = NDIS_STATUS_INDICATION_REVISION_1;
    Indication.Header.Size = sizeof(Indication);
    Indication.SourceHandle = Adapter->MiniportAdapterHandle;
    Indication.StatusCode = NDIS_STATUS_LINK_STATE;
    Indication.StatusBuffer = &LinkState;
    Indication.StatusBufferSize = sizeof(LinkState);
    NdisMIndicateStatusEx(Adapter->MiniportAdapterHandle, &Indication);
}

static
VOID
AsixPollLink(
    _Inout_ PASIX_ADAPTER Adapter)
{
    USHORT Bmsr, Partner = 0, Gigabit = 0;
    BOOLEAN Connected, FullDuplex = FALSE, FlowControl;
    ULONG64 Speed = 10000000ULL;

    /* The link bit stays low until it is read once after a loss */
    if (!NT_SUCCESS(AsixReadPhy(Adapter, MII_BMSR, &Bmsr)) || !NT_SUCCESS(AsixReadPhy(Adapter, MII_BMSR, &Bmsr)))
        return;
    Connected = Bmsr != 0xFFFF && (Bmsr & (MII_BMSR_LINK | MII_BMSR_AN_COMPLETE)) ==
                                      (MII_BMSR_LINK | MII_BMSR_AN_COMPLETE);
    if (!Connected)
    {
        if (Adapter->Connected)
        {
            Adapter->Connected = FALSE;
            AsixFlushTx(Adapter, NDIS_STATUS_MEDIA_DISCONNECTED);
            DPRINT1("USBASIX: link down\n");
            AsixIndicateLinkState(Adapter);
        }
        return;
    }

    if (!NT_SUCCESS(AsixReadPhy(Adapter, MII_ANLPAR, &Partner)))
        return;
    if (AsixIsGigabit(Adapter) && !NT_SUCCESS(AsixReadPhy(Adapter, MII_GBSR, &Gigabit)))
        return;
    if (Gigabit & MII_GBSR_FULL)
    {
        Speed = 1000000000ULL;
        FullDuplex = TRUE;
    }
    else if (Partner & (MII_AN_100_FULL | MII_AN_100_HALF))
    {
        Speed = 100000000ULL;
        FullDuplex = (Partner & MII_AN_100_FULL) != 0;
    }
    else
    {
        FullDuplex = (Partner & MII_AN_10_FULL) != 0;
    }
    FlowControl = FullDuplex && (Partner & MII_AN_PAUSE);

    if (Adapter->Connected && Adapter->LinkSpeed == Speed && Adapter->FullDuplex == FullDuplex &&
        Adapter->FlowControl == FlowControl)
    {
        return;
    }
    Adapter->LinkSpeed = Speed;
    Adapter->FullDuplex = FullDuplex;
    Adapter->FlowControl = FlowControl;
    if (!NT_SUCCESS(AsixApplyMedium(Adapter)))
        return;
    Adapter->Connected = TRUE;
    DPRINT1("USBASIX: link up, %lu Mbit/s, %s duplex\n", (ULONG)(Speed / 1000000), FullDuplex ? "full" : "half");
    AsixIndicateLinkState(Adapter);
    AsixPumpTx(Adapter);
}

/* Everything that has to wait for the device happens here */
static
VOID
NTAPI
AsixThread(
    _In_ PVOID Context)
{
    PASIX_ADAPTER Adapter = Context;
    ULONG TxCompleted = 0, TxStalled = 0, RxFailures = 0;
    LARGE_INTEGER Timeout;
    NTSTATUS Status;

    while (!Adapter->StopThread)
    {
        Timeout.QuadPart = -10000LL * ASIX_POLL_MS;
        Status = KeWaitForSingleObject(&Adapter->WakeEvent, Executive, KernelMode, FALSE, &Timeout);
        if (Adapter->StopThread)
            break;
        if (Adapter->Removed || !Adapter->Running)
            continue;

        if (InterlockedExchange(&Adapter->FilterChanged, 0))
            AsixApplyPacketFilter(Adapter);

        if (InterlockedExchange(&Adapter->TxFailed, 0))
            AsixResetPipe(Adapter, Adapter->BulkOut);

        if (InterlockedExchange(&Adapter->RxFailed, 0))
        {
            /* A device that is being pulled out fails every transfer until it is reported gone */
            if (++RxFailures > 3)
                NdisMSleep(200000);
            AsixResetPipe(Adapter, Adapter->BulkIn);
            AsixStartReceiving(Adapter);
        }
        else if (Status == STATUS_TIMEOUT)
        {
            RxFailures = 0;
        }

        if (Status == STATUS_TIMEOUT)
        {
            if (Adapter->TxOutstanding && Adapter->TxCompleted == TxCompleted)
            {
                if (++TxStalled >= ASIX_TX_STALL_POLLS)
                {
                    DPRINT1("USBASIX: sending is stuck, starting it again\n");
                    TxStalled = 0;
                    AsixCancelTx(Adapter);
                    InterlockedExchange(&Adapter->TxFailed, 1);
                }
            }
            else
            {
                TxStalled = 0;
            }
            TxCompleted = Adapter->TxCompleted;
        }

        AsixPollLink(Adapter);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* OIDS **********************************************************************/

static const CHAR AsixVendorDescription[] = "ASIX USB Ethernet";

static const NDIS_OID AsixSupportedOids[] =
{
    OID_GEN_SUPPORTED_LIST,
    OID_GEN_HARDWARE_STATUS,
    OID_GEN_MEDIA_SUPPORTED,
    OID_GEN_MEDIA_IN_USE,
    OID_GEN_PHYSICAL_MEDIUM,
    OID_GEN_MAXIMUM_FRAME_SIZE,
    OID_GEN_MAXIMUM_TOTAL_SIZE,
    OID_GEN_LINK_SPEED,
    OID_GEN_LINK_STATE,
    OID_GEN_MEDIA_CONNECT_STATUS,
    OID_GEN_CURRENT_PACKET_FILTER,
    OID_GEN_CURRENT_LOOKAHEAD,
    OID_GEN_MAXIMUM_LOOKAHEAD,
    OID_GEN_TRANSMIT_BUFFER_SPACE,
    OID_GEN_RECEIVE_BUFFER_SPACE,
    OID_GEN_TRANSMIT_BLOCK_SIZE,
    OID_GEN_RECEIVE_BLOCK_SIZE,
    OID_GEN_MAXIMUM_SEND_PACKETS,
    OID_GEN_MAC_OPTIONS,
    OID_GEN_VENDOR_ID,
    OID_GEN_VENDOR_DESCRIPTION,
    OID_GEN_VENDOR_DRIVER_VERSION,
    OID_GEN_DRIVER_VERSION,
    OID_GEN_XMIT_OK,
    OID_GEN_RCV_OK,
    OID_GEN_XMIT_ERROR,
    OID_GEN_RCV_ERROR,
    OID_GEN_RCV_NO_BUFFER,
    OID_802_3_PERMANENT_ADDRESS,
    OID_802_3_CURRENT_ADDRESS,
    OID_802_3_MULTICAST_LIST,
    OID_802_3_MAXIMUM_LIST_SIZE,
};

static
NDIS_STATUS
AsixQueryOid(
    _In_ PASIX_ADAPTER Adapter,
    _Inout_ PNDIS_OID_REQUEST Request)
{
    PVOID Buffer = Request->DATA.QUERY_INFORMATION.InformationBuffer;
    ULONG BufferLength = Request->DATA.QUERY_INFORMATION.InformationBufferLength;
    NDIS_LINK_STATE LinkState;
    ULONG Length = sizeof(ULONG);
    ULONG Value = 0;
    const VOID *Data = &Value;

    switch (Request->DATA.QUERY_INFORMATION.Oid)
    {
        case OID_GEN_SUPPORTED_LIST:
            Data = AsixSupportedOids;
            Length = sizeof(AsixSupportedOids);
            break;
        case OID_GEN_HARDWARE_STATUS:
            Value = NdisHardwareStatusReady;
            break;
        case OID_GEN_MEDIA_SUPPORTED:
        case OID_GEN_MEDIA_IN_USE:
            Value = NdisMedium802_3;
            break;
        case OID_GEN_PHYSICAL_MEDIUM:
            Value = NdisPhysicalMedium802_3;
            break;
        case OID_GEN_MAXIMUM_FRAME_SIZE:
        case OID_GEN_CURRENT_LOOKAHEAD:
        case OID_GEN_MAXIMUM_LOOKAHEAD:
            Value = ASIX_MTU;
            break;
        case OID_GEN_MAXIMUM_TOTAL_SIZE:
        case OID_GEN_TRANSMIT_BLOCK_SIZE:
        case OID_GEN_RECEIVE_BLOCK_SIZE:
            Value = ASIX_MTU + ASIX_HEADER_LENGTH;
            break;
        case OID_GEN_LINK_SPEED:
            Value = (ULONG)(Adapter->LinkSpeed / 100);
            break;
        case OID_GEN_LINK_STATE:
            AsixFillLinkState(Adapter, &LinkState);
            Data = &LinkState;
            Length = sizeof(LinkState);
            break;
        case OID_GEN_MEDIA_CONNECT_STATUS:
            Value = Adapter->Connected ? NdisMediaStateConnected : NdisMediaStateDisconnected;
            break;
        case OID_GEN_CURRENT_PACKET_FILTER:
            Value = Adapter->PacketFilter;
            break;
        case OID_GEN_TRANSMIT_BUFFER_SPACE:
            Value = ASIX_TX_COUNT * ASIX_TX_BUFFER_SIZE;
            break;
        case OID_GEN_RECEIVE_BUFFER_SPACE:
            Value = ASIX_RX_COUNT * ASIX_RX_BUFFER_SIZE;
            break;
        case OID_GEN_MAXIMUM_SEND_PACKETS:
            Value = ASIX_TX_COUNT;
            break;
        case OID_GEN_MAC_OPTIONS:
            Value = NDIS_MAC_OPTION_TRANSFERS_NOT_PEND | NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA |
                    NDIS_MAC_OPTION_NO_LOOPBACK | NDIS_MAC_OPTION_FULL_DUPLEX;
            break;
        case OID_GEN_VENDOR_ID:
            Value = Adapter->MacAddress[0] | Adapter->MacAddress[1] << 8 | Adapter->MacAddress[2] << 16;
            break;
        case OID_GEN_VENDOR_DESCRIPTION:
            Data = AsixVendorDescription;
            Length = sizeof(AsixVendorDescription);
            break;
        case OID_GEN_VENDOR_DRIVER_VERSION:
            Value = 0x00020000;
            break;
        case OID_GEN_DRIVER_VERSION:
            Value = 0x0600;
            Length = sizeof(USHORT);
            break;
        case OID_GEN_XMIT_OK:
            Value = (ULONG)Adapter->XmitOk;
            break;
        case OID_GEN_RCV_OK:
            Value = (ULONG)Adapter->RcvOk;
            break;
        case OID_GEN_XMIT_ERROR:
            Value = (ULONG)Adapter->XmitError;
            break;
        case OID_GEN_RCV_ERROR:
            Value = (ULONG)Adapter->RcvError;
            break;
        case OID_GEN_RCV_NO_BUFFER:
            Value = (ULONG)Adapter->RcvNoBuffer;
            break;
        case OID_802_3_PERMANENT_ADDRESS:
        case OID_802_3_CURRENT_ADDRESS:
            Data = Adapter->MacAddress;
            Length = ASIX_MAC_LENGTH;
            break;
        case OID_802_3_MAXIMUM_LIST_SIZE:
            Value = 64;
            break;
        default:
            return NDIS_STATUS_NOT_SUPPORTED;
    }

    Request->DATA.QUERY_INFORMATION.BytesWritten = 0;
    Request->DATA.QUERY_INFORMATION.BytesNeeded = Length;
    if (BufferLength < Length)
        return NDIS_STATUS_BUFFER_TOO_SHORT;
    RtlCopyMemory(Buffer, Data, Length);
    Request->DATA.QUERY_INFORMATION.BytesWritten = Length;
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
NTAPI
AsixOidRequest(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNDIS_OID_REQUEST Request)
{
    PASIX_ADAPTER Adapter = MiniportAdapterContext;

    if (Request->RequestType == NdisRequestQueryInformation || Request->RequestType == NdisRequestQueryStatistics)
        return AsixQueryOid(Adapter, Request);
    if (Request->RequestType != NdisRequestSetInformation)
        return NDIS_STATUS_NOT_SUPPORTED;

    switch (Request->DATA.SET_INFORMATION.Oid)
    {
        case OID_GEN_CURRENT_PACKET_FILTER:
            if (Request->DATA.SET_INFORMATION.InformationBufferLength < sizeof(ULONG))
            {
                Request->DATA.SET_INFORMATION.BytesNeeded = sizeof(ULONG);
                return NDIS_STATUS_INVALID_LENGTH;
            }
            Adapter->PacketFilter = *(PULONG)Request->DATA.SET_INFORMATION.InformationBuffer;
            Request->DATA.SET_INFORMATION.BytesRead = sizeof(ULONG);
            /* The request may come at DISPATCH_LEVEL, where the device cannot be waited for */
            InterlockedExchange(&Adapter->FilterChanged, 1);
            KeSetEvent(&Adapter->WakeEvent, IO_NO_INCREMENT, FALSE);
            return NDIS_STATUS_SUCCESS;

        case OID_GEN_CURRENT_LOOKAHEAD:
            /* Whole frames are always indicated */
        case OID_802_3_MULTICAST_LIST:
            Request->DATA.SET_INFORMATION.BytesRead = Request->DATA.SET_INFORMATION.InformationBufferLength;
            return NDIS_STATUS_SUCCESS;

        default:
            return NDIS_STATUS_NOT_SUPPORTED;
    }
}

static
VOID
NTAPI
AsixCancelOidRequest(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PVOID RequestId)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(RequestId);
}

/* MINIPORT ******************************************************************/

static
NDIS_STATUS
NTAPI
AsixPause(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNDIS_MINIPORT_PAUSE_PARAMETERS Parameters)
{
    UNREFERENCED_PARAMETER(Parameters);

    AsixStopIo(MiniportAdapterContext, NDIS_STATUS_PAUSED);
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
NTAPI
AsixRestart(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNDIS_MINIPORT_RESTART_PARAMETERS Parameters)
{
    PASIX_ADAPTER Adapter = MiniportAdapterContext;

    UNREFERENCED_PARAMETER(Parameters);

    if (Adapter->Removed)
        return NDIS_STATUS_FAILURE;
    Adapter->Running = TRUE;
    KeMemoryBarrier();
    AsixStartReceiving(Adapter);
    InterlockedExchange(&Adapter->FilterChanged, 1);
    KeSetEvent(&Adapter->WakeEvent, IO_NO_INCREMENT, FALSE);
    return NDIS_STATUS_SUCCESS;
}

static
VOID
NTAPI
AsixDevicePnPEventNotify(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNET_DEVICE_PNP_EVENT Event)
{
    PASIX_ADAPTER Adapter = MiniportAdapterContext;

    if (Event->DevicePnPEvent == NdisDevicePnPEventSurpriseRemoved)
        Adapter->Removed = TRUE;
}

static
VOID
NTAPI
AsixShutdown(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ NDIS_SHUTDOWN_ACTION Action)
{
    PASIX_ADAPTER Adapter = MiniportAdapterContext;

    if (Action != NdisShutdownBugCheck && KeGetCurrentIrql() == PASSIVE_LEVEL)
        AsixStopChip(Adapter);
}

static
BOOLEAN
NTAPI
AsixCheckForHang(
    _In_ NDIS_HANDLE MiniportAdapterContext)
{
    /* The thread looks after stuck transfers */
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    return FALSE;
}

static
NDIS_STATUS
NTAPI
AsixReset(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _Out_ PBOOLEAN AddressingReset)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    *AddressingReset = FALSE;
    return NDIS_STATUS_SUCCESS;
}

static
VOID
NTAPI
AsixHalt(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ NDIS_HALT_ACTION Action)
{
    PASIX_ADAPTER Adapter = MiniportAdapterContext;
    ULONG Index;

    if (Action == NdisHaltDeviceSurpriseRemoved)
        Adapter->Removed = TRUE;

    if (Adapter->Thread)
    {
        Adapter->StopThread = TRUE;
        KeSetEvent(&Adapter->WakeEvent, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(Adapter->Thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Adapter->Thread);
    }
    AsixStopIo(Adapter, NDIS_STATUS_PAUSED);
    if (Adapter->BulkIn)
        AsixStopChip(Adapter);

    for (Index = 0; Index < ASIX_RX_COUNT; Index++)
    {
        if (Adapter->Rx[Index].Irp)
            IoFreeIrp(Adapter->Rx[Index].Irp);
        AsixFree(Adapter->Rx[Index].Buffer);
    }
    for (Index = 0; Index < ASIX_TX_COUNT; Index++)
    {
        if (Adapter->Tx[Index].Irp)
            IoFreeIrp(Adapter->Tx[Index].Irp);
        AsixFree(Adapter->Tx[Index].Buffer);
    }
    if (Adapter->NblPool)
        NdisFreeNetBufferListPool(Adapter->NblPool);
    AsixFree(Adapter->ConfigurationDescriptor);
    AsixFree(Adapter->DeviceDescriptor);
    AsixFree(Adapter);
}

static
NDIS_STATUS
AsixAllocateTransfers(
    _Inout_ PASIX_ADAPTER Adapter)
{
    NET_BUFFER_LIST_POOL_PARAMETERS Pool;
    CCHAR StackSize = Adapter->LowerDeviceObject->StackSize;
    ULONG Index;

    RtlZeroMemory(&Pool, sizeof(Pool));
    Pool.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Pool.Header.Revision = NET_BUFFER_LIST_POOL_PARAMETERS_REVISION_1;
    Pool.Header.Size = sizeof(Pool);
    Pool.ProtocolId = NDIS_PROTOCOL_ID_DEFAULT;
    Pool.fAllocateNetBuffer = TRUE;
    Pool.PoolTag = USBASIX_TAG;
    Adapter->NblPool = NdisAllocateNetBufferListPool(Adapter->MiniportAdapterHandle, &Pool);
    if (!Adapter->NblPool)
        return NDIS_STATUS_RESOURCES;

    for (Index = 0; Index < ASIX_RX_COUNT; Index++)
    {
        Adapter->Rx[Index].Irp = IoAllocateIrp(StackSize, FALSE);
        Adapter->Rx[Index].Buffer = AsixAllocate(ASIX_RX_BUFFER_SIZE);
        if (!Adapter->Rx[Index].Irp || !Adapter->Rx[Index].Buffer)
            return NDIS_STATUS_RESOURCES;
    }
    for (Index = 0; Index < ASIX_TX_COUNT; Index++)
    {
        Adapter->Tx[Index].Irp = IoAllocateIrp(StackSize, FALSE);
        Adapter->Tx[Index].Buffer = AsixAllocate(ASIX_TX_BUFFER_SIZE);
        if (!Adapter->Tx[Index].Irp || !Adapter->Tx[Index].Buffer)
            return NDIS_STATUS_RESOURCES;
        Adapter->Tx[Index].Next = Adapter->TxFree;
        Adapter->TxFree = &Adapter->Tx[Index];
    }
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
AsixSetGeneralAttributes(
    _In_ PASIX_ADAPTER Adapter)
{
    NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES Attributes;

    RtlZeroMemory(&Attributes, sizeof(Attributes));
    Attributes.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES;
    Attributes.Header.Revision = NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES_REVISION_1;
    Attributes.Header.Size = sizeof(Attributes);
    Attributes.MediaType = NdisMedium802_3;
    Attributes.PhysicalMediumType = NdisPhysicalMedium802_3;
    Attributes.MtuSize = ASIX_MTU;
    Attributes.MaxXmitLinkSpeed = AsixIsGigabit(Adapter) ? 1000000000ULL : 100000000ULL;
    Attributes.MaxRcvLinkSpeed = Attributes.MaxXmitLinkSpeed;
    Attributes.XmitLinkSpeed = Adapter->LinkSpeed;
    Attributes.RcvLinkSpeed = Adapter->LinkSpeed;
    Attributes.MediaConnectState = MediaConnectStateDisconnected;
    Attributes.MediaDuplexState = MediaDuplexStateFull;
    Attributes.LookaheadSize = ASIX_MTU;
    Attributes.MacOptions = NDIS_MAC_OPTION_TRANSFERS_NOT_PEND | NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA |
                            NDIS_MAC_OPTION_NO_LOOPBACK | NDIS_MAC_OPTION_FULL_DUPLEX;
    Attributes.SupportedPacketFilters = NDIS_PACKET_TYPE_DIRECTED | NDIS_PACKET_TYPE_MULTICAST |
                                        NDIS_PACKET_TYPE_ALL_MULTICAST | NDIS_PACKET_TYPE_BROADCAST |
                                        NDIS_PACKET_TYPE_PROMISCUOUS;
    Attributes.MaxMulticastListSize = 64;
    Attributes.MacAddressLength = ASIX_MAC_LENGTH;
    RtlCopyMemory(Attributes.PermanentMacAddress, Adapter->MacAddress, ASIX_MAC_LENGTH);
    RtlCopyMemory(Attributes.CurrentMacAddress, Adapter->MacAddress, ASIX_MAC_LENGTH);
    Attributes.AccessType = NET_IF_ACCESS_BROADCAST;
    Attributes.DirectionType = NET_IF_DIRECTION_SENDRECEIVE;
    Attributes.ConnectionType = NET_IF_CONNECTION_DEDICATED;
    Attributes.IfType = IF_TYPE_ETHERNET_CSMACD;
    Attributes.IfConnectorPresent = TRUE;
    Attributes.SupportedPauseFunctions = NdisPauseFunctionsSendAndReceive;
    Attributes.SupportedStatistics = NDIS_STATISTICS_XMIT_OK_SUPPORTED | NDIS_STATISTICS_RCV_OK_SUPPORTED |
                                     NDIS_STATISTICS_XMIT_ERROR_SUPPORTED | NDIS_STATISTICS_RCV_ERROR_SUPPORTED |
                                     NDIS_STATISTICS_RCV_NO_BUFFER_SUPPORTED;
    Attributes.AutoNegotiationFlags = NDIS_LINK_STATE_XMIT_LINK_SPEED_AUTO_NEGOTIATED |
                                      NDIS_LINK_STATE_RCV_LINK_SPEED_AUTO_NEGOTIATED |
                                      NDIS_LINK_STATE_DUPLEX_AUTO_NEGOTIATED;
    Attributes.SupportedOidList = (PVOID)AsixSupportedOids;
    Attributes.SupportedOidListLength = sizeof(AsixSupportedOids);

    return NdisMSetMiniportAttributes(Adapter->MiniportAdapterHandle,
                                      (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&Attributes);
}

static
NDIS_STATUS
NTAPI
AsixInitialize(
    _In_ NDIS_HANDLE MiniportAdapterHandle,
    _In_ NDIS_HANDLE MiniportDriverContext,
    _In_ PNDIS_MINIPORT_INIT_PARAMETERS Parameters)
{
    NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES Registration;
    PASIX_ADAPTER Adapter;
    NDIS_STATUS NdisStatus;
    HANDLE ThreadHandle;
    NTSTATUS Status;
    ULONG Index;

    UNREFERENCED_PARAMETER(MiniportDriverContext);
    UNREFERENCED_PARAMETER(Parameters);

    Adapter = AsixAllocate(sizeof(*Adapter));
    if (!Adapter)
        return NDIS_STATUS_RESOURCES;

    Adapter->MiniportAdapterHandle = MiniportAdapterHandle;
    Adapter->LinkSpeed = 100000000ULL;
    KeInitializeEvent(&Adapter->WakeEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&Adapter->IdleEvent, NotificationEvent, TRUE);
    KeInitializeSpinLock(&Adapter->TxLock);
    for (Index = 0; Index < ASIX_RX_COUNT; Index++)
    {
        Adapter->Rx[Index].Adapter = Adapter;
        KeInitializeDpc(&Adapter->Rx[Index].Dpc, AsixRxDpc, &Adapter->Rx[Index]);
    }
    for (Index = 0; Index < ASIX_TX_COUNT; Index++)
        Adapter->Tx[Index].Adapter = Adapter;

    RtlZeroMemory(&Registration, sizeof(Registration));
    Registration.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES;
    Registration.Header.Revision = NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES_REVISION_1;
    Registration.Header.Size = sizeof(Registration);
    Registration.MiniportAdapterContext = Adapter;
    Registration.AttributeFlags = NDIS_MINIPORT_ATTRIBUTES_NDIS_WDM | NDIS_MINIPORT_ATTRIBUTES_SURPRISE_REMOVE_OK;
    Registration.InterfaceType = NdisInterfaceInternal;
    NdisStatus = NdisMSetMiniportAttributes(MiniportAdapterHandle, (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&Registration);
    if (NdisStatus != NDIS_STATUS_SUCCESS)
        goto Failed;

    NdisMGetDeviceProperty(MiniportAdapterHandle, NULL, NULL, &Adapter->LowerDeviceObject, NULL, NULL);
    NdisStatus = NDIS_STATUS_FAILURE;
    if (!Adapter->LowerDeviceObject)
        goto Failed;

    Status = AsixIdentify(Adapter);
    if (NT_SUCCESS(Status))
        Status = AsixSelectConfiguration(Adapter);
    if (NT_SUCCESS(Status))
        Status = AsixIsGigabit(Adapter) ? AsixStart1000(Adapter) : AsixStart100(Adapter);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("USBASIX: the adapter did not start (0x%08lx)\n", Status);
        goto Failed;
    }

    NdisStatus = AsixAllocateTransfers(Adapter);
    if (NdisStatus == NDIS_STATUS_SUCCESS)
        NdisStatus = AsixSetGeneralAttributes(Adapter);
    if (NdisStatus != NDIS_STATUS_SUCCESS)
        goto Failed;

    Status = PsCreateSystemThread(&ThreadHandle, THREAD_ALL_ACCESS, NULL, NULL, NULL, AsixThread, Adapter);
    if (!NT_SUCCESS(Status))
    {
        NdisStatus = NDIS_STATUS_RESOURCES;
        goto Failed;
    }
    ObReferenceObjectByHandle(ThreadHandle, SYNCHRONIZE, *PsThreadType, KernelMode, (PVOID *)&Adapter->Thread, NULL);
    ZwClose(ThreadHandle);

    DPRINT1("USBASIX: %04x:%04x revision %04x started, address %02x:%02x:%02x:%02x:%02x:%02x\n",
            Adapter->DeviceDescriptor->idVendor, Adapter->DeviceDescriptor->idProduct,
            Adapter->DeviceDescriptor->bcdDevice,
            Adapter->MacAddress[0], Adapter->MacAddress[1], Adapter->MacAddress[2],
            Adapter->MacAddress[3], Adapter->MacAddress[4], Adapter->MacAddress[5]);
    return NDIS_STATUS_SUCCESS;

Failed:
    AsixHalt(Adapter, NdisHaltDeviceInitializationFailed);
    return NdisStatus;
}

static
VOID
NTAPI
AsixUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);

    NdisMDeregisterMiniportDriver(AsixDriverHandle);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    NDIS_MINIPORT_DRIVER_CHARACTERISTICS Characteristics;

    RtlZeroMemory(&Characteristics, sizeof(Characteristics));
    Characteristics.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_DRIVER_CHARACTERISTICS;
    Characteristics.Header.Revision = NDIS_MINIPORT_DRIVER_CHARACTERISTICS_REVISION_2;
    Characteristics.Header.Size = NDIS_SIZEOF_MINIPORT_DRIVER_CHARACTERISTICS_REVISION_2;
    Characteristics.MajorNdisVersion = 6;
    Characteristics.MinorNdisVersion = 20;
    Characteristics.MajorDriverVersion = 2;
    Characteristics.MinorDriverVersion = 0;
    Characteristics.InitializeHandlerEx = AsixInitialize;
    Characteristics.HaltHandlerEx = AsixHalt;
    Characteristics.UnloadHandler = AsixUnload;
    Characteristics.PauseHandler = AsixPause;
    Characteristics.RestartHandler = AsixRestart;
    Characteristics.OidRequestHandler = AsixOidRequest;
    Characteristics.CancelOidRequestHandler = AsixCancelOidRequest;
    Characteristics.SendNetBufferListsHandler = AsixSendNetBufferLists;
    Characteristics.ReturnNetBufferListsHandler = AsixReturnNetBufferLists;
    Characteristics.CancelSendHandler = AsixCancelSend;
    Characteristics.CheckForHangHandlerEx = AsixCheckForHang;
    Characteristics.ResetHandlerEx = AsixReset;
    Characteristics.DevicePnPEventNotifyHandler = AsixDevicePnPEventNotify;
    Characteristics.ShutdownHandlerEx = AsixShutdown;

    return NdisMRegisterMiniportDriver(DriverObject, RegistryPath, NULL, &Characteristics, &AsixDriverHandle);
}
