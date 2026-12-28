/*
 * PROJECT:     LinOS NT storage
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     NVMe disks behind an Intel Volume Management Device
 * COPYRIGHT:   Copyright 2026 LinOS NT contributors
 *
 * The meaning of the registers is taken from FreeBSD's vmd(4), which is
 * Copyright 2019 Cisco Systems, Inc. and Copyright (c) 2021 Alexander Motin
 * and distributed under the BSD-2-Clause licence.
 *
 * A VMD is one PCI function that hides a whole PCIe hierarchy: BAR0 is the
 * configuration space of the hidden buses, BAR2 and BAR4 are the memory
 * windows for the hidden devices, and the hidden devices' messages come out
 * as messages of the VMD. This driver finds the NVMe controllers right below
 * the hidden root ports and drives them itself.
 */

#include "../stornvme/hub.h"

/* The VMD's own configuration space */
#define VMD_CAPABILITY              0x40
#define VMD_CAPABILITY_BUS_RESTRICT 0x0001
#define VMD_CONFIG                  0x44
#define VMD_CONFIG_MSI_BYPASS       0x0002
#define VMD_CONFIG_BUS_START(x)     (((x) >> 8) & 3)

#define VMD_BUS_SHIFT               20
#define VMD_BUS_BYTES               (1UL << VMD_BUS_SHIFT)
/* The start of the second memory window holds the VMD's message table. */
#define VMD_WINDOW2_RESERVED        0x2000
#define VMD_MESSAGE_ADDRESS         0xFEE00000

#define VMD_MAX_PORTS               16
#define VMD_MIN_WINDOW              0x100000

/* Hidden functions' configuration space */
#define CFG_ID                      0x00
#define CFG_COMMAND                 0x04
#define CFG_CLASS                   0x08
#define CFG_HEADER                  0x0C
#define CFG_BAR0                    0x10
#define CFG_BUS_NUMBERS             0x18
#define CFG_MEMORY_WINDOW           0x20
#define CFG_PREFETCH_WINDOW         0x24
#define CFG_PREFETCH_BASE_HIGH      0x28
#define CFG_PREFETCH_LIMIT_HIGH     0x2C
#define CFG_CAPABILITIES            0x34

#define CFG_COMMAND_MEMORY          0x0002
#define CFG_COMMAND_MASTER          0x0004
#define CFG_COMMAND_NO_INTX         0x0400
#define CFG_STATUS_CAPABILITIES     0x00100000

#define CLASS_BRIDGE                0x0604
#define CLASS_NVME                  0x010802
#define CAPABILITY_MSIX             0x11
#define MSIX_ENABLE                 0x80000000
#define MSIX_MASK_ALL               0x40000000

typedef struct _VMD_PORT
{
    UCHAR Devfn;
    UCHAR Bus;
    BOOLEAN HasNvme;
    ULONGLONG Bar;
    ULONG BarLength;
    PUCHAR Registers;
    ULONG MsixCapability;
    ULONG MsixTable;
    ULONG MsixCount;
    ULONG HubIndex;
} VMD_PORT, *PVMD_PORT;

typedef struct _VMD_EXTENSION
{
    ULONG SystemIoBusNumber;
    ULONG SlotNumber;
    INTERFACE_TYPE InterfaceType;
    ULONGLONG ConfigBase;
    ULONGLONG ConfigLength;
    ULONGLONG WindowBase[2];
    ULONGLONG WindowLength[2];
    UCHAR BusStart;
    ULONG BusCount;
    /* Mapped on demand; index 0 is the root bus, the rest belongs to the ports. */
    PUCHAR BusMap[VMD_MAX_PORTS + 1];
    UCHAR BusMapNumber[VMD_MAX_PORTS + 1];
    ULONG BusMapCount;
    ULONG PortCount;
    VMD_PORT Ports[VMD_MAX_PORTS];
    /* The bridges had no usable setup from the firmware, so ours goes in, again after every sleep. */
    BOOLEAN OwnLayout;
    ULONG MessageCount;
    NVME_HUB Hub;
} VMD_EXTENSION, *PVMD_EXTENSION;

/* Hidden configuration space */

static
PUCHAR
VmdBus(_Inout_ PVMD_EXTENSION Vmd, _In_ UCHAR Bus)
{
    STOR_PHYSICAL_ADDRESS Address;
    PUCHAR Mapped;
    ULONG Index;

    for (Index = 0; Index < Vmd->BusMapCount; Index++)
    {
        if (Vmd->BusMapNumber[Index] == Bus)
            return Vmd->BusMap[Index];
    }
    if (Bus < Vmd->BusStart || (ULONG)(Bus - Vmd->BusStart) >= Vmd->BusCount ||
        Vmd->BusMapCount >= RTL_NUMBER_OF(Vmd->BusMap))
    {
        return NULL;
    }

    Address.QuadPart = Vmd->ConfigBase + ((ULONGLONG)(Bus - Vmd->BusStart) << VMD_BUS_SHIFT);
    Mapped = (PUCHAR)StorPortGetDeviceBase(Vmd, Vmd->InterfaceType, Vmd->SystemIoBusNumber, Address, VMD_BUS_BYTES, FALSE);
    if (Mapped == NULL)
        return NULL;
    Vmd->BusMap[Vmd->BusMapCount] = Mapped;
    Vmd->BusMapNumber[Vmd->BusMapCount++] = Bus;
    return Mapped;
}

static
ULONG
VmdRead(_Inout_ PVMD_EXTENSION Vmd, _In_ UCHAR Bus, _In_ UCHAR Devfn, _In_ ULONG Offset)
{
    PUCHAR Base = VmdBus(Vmd, Bus);

    ASSERT((Offset & 3) == 0 && Offset < 0x1000);
    if (Base == NULL)
        return MAXULONG;
    return StorPortReadRegisterUlong(Vmd, (PULONG)(Base + ((ULONG)Devfn << 12) + Offset));
}

static
VOID
VmdWrite(_Inout_ PVMD_EXTENSION Vmd, _In_ UCHAR Bus, _In_ UCHAR Devfn, _In_ ULONG Offset, _In_ ULONG Value)
{
    PUCHAR Base = VmdBus(Vmd, Bus);

    ASSERT((Offset & 3) == 0 && Offset < 0x1000);
    if (Base == NULL)
        return;
    StorPortWriteRegisterUlong(Vmd, (PULONG)(Base + ((ULONG)Devfn << 12) + Offset), Value);
    /* A configuration write has to be over before anything relies on it; this one is an ordinary memory write. */
    StorPortReadRegisterUlong(Vmd, (PULONG)(Base + ((ULONG)Devfn << 12) + Offset));
}

/* The status half of the command register is write-one-to-clear, so it is written as zeros. */
static
VOID
VmdCommand(_Inout_ PVMD_EXTENSION Vmd, _In_ UCHAR Bus, _In_ UCHAR Devfn, _In_ ULONG Set, _In_ ULONG Clear)
{
    ULONG Command = VmdRead(Vmd, Bus, Devfn, CFG_COMMAND) & 0xFFFF;

    VmdWrite(Vmd, Bus, Devfn, CFG_COMMAND, (Command & ~Clear) | Set);
}

/* A device that is still waking up answers its identifier with 0001 as the vendor. */
static
ULONG
VmdReadId(_Inout_ PVMD_EXTENSION Vmd, _In_ UCHAR Bus, _In_ UCHAR Devfn)
{
    ULONG Waited;
    ULONG Id = MAXULONG;

    for (Waited = 0; Waited < 1000; Waited += 10)
    {
        Id = VmdRead(Vmd, Bus, Devfn, CFG_ID);
        if ((Id & 0xFFFF) != 0x0001)
            break;
        StorPortStallExecution(10000);
    }
    return ((Id & 0xFFFF) == 0xFFFF || (Id & 0xFFFF) == 0x0001 || Id == 0) ? MAXULONG : Id;
}

/* Finding the ports and what is below them */

static
VOID
VmdFindPorts(_Inout_ PVMD_EXTENSION Vmd)
{
    ULONG Device;
    ULONG Function;

    for (Device = 0; Device < 32; Device++)
    {
        BOOLEAN Multifunction = TRUE;

        for (Function = 0; Function < 8 && Multifunction; Function++)
        {
            UCHAR Devfn = (UCHAR)((Device << 3) | Function);
            ULONG Id = VmdReadId(Vmd, Vmd->BusStart, Devfn);
            ULONG Class;
            ULONG Header;

            if (Id == MAXULONG)
            {
                /* A root port can be hidden while its later functions stay. */
                continue;
            }
            Class = VmdRead(Vmd, Vmd->BusStart, Devfn, CFG_CLASS) >> 8;
            Header = (VmdRead(Vmd, Vmd->BusStart, Devfn, CFG_HEADER) >> 16) & 0xFF;
            if (Function == 0)
                Multifunction = (Header & 0x80) != 0;
            if ((Class >> 8) != CLASS_BRIDGE || (Header & 0x7F) != 1)
            {
                DPRINT1("intelvmd: %02lx.%lu is %08lx class %06lx, not driven\n", Device, Function, Id, Class);
                continue;
            }
            if (Vmd->PortCount >= VMD_MAX_PORTS)
                return;
            Vmd->Ports[Vmd->PortCount].Devfn = Devfn;
            Vmd->PortCount++;
        }
    }
}

static
BOOLEAN
VmdBusNumbersUsable(_Inout_ PVMD_EXTENSION Vmd)
{
    ULONG Index;
    ULONG Other;

    for (Index = 0; Index < Vmd->PortCount; Index++)
    {
        ULONG Numbers = VmdRead(Vmd, Vmd->BusStart, Vmd->Ports[Index].Devfn, CFG_BUS_NUMBERS);
        ULONG Primary = Numbers & 0xFF;
        ULONG Secondary = (Numbers >> 8) & 0xFF;
        ULONG Subordinate = (Numbers >> 16) & 0xFF;

        if (Primary != Vmd->BusStart || Secondary <= Vmd->BusStart || Subordinate < Secondary ||
            Subordinate >= Vmd->BusStart + Vmd->BusCount)
        {
            return FALSE;
        }
        for (Other = 0; Other < Index; Other++)
        {
            if (Vmd->Ports[Other].Bus == Secondary)
                return FALSE;
        }
        Vmd->Ports[Index].Bus = (UCHAR)Secondary;
    }
    return TRUE;
}

static
VOID
VmdWriteBusNumbers(_Inout_ PVMD_EXTENSION Vmd, _In_ PVMD_PORT Port)
{
    ULONG Numbers = VmdRead(Vmd, Vmd->BusStart, Port->Devfn, CFG_BUS_NUMBERS);

    Numbers = (Numbers & 0xFF000000) | ((ULONG)Port->Bus << 16) | ((ULONG)Port->Bus << 8) | Vmd->BusStart;
    VmdWrite(Vmd, Vmd->BusStart, Port->Devfn, CFG_BUS_NUMBERS, Numbers);
}

static
VOID
VmdFindMsix(_Inout_ PVMD_EXTENSION Vmd, _Inout_ PVMD_PORT Port)
{
    ULONG Offset;
    ULONG Guard;

    Port->MsixCapability = 0;
    if (!(VmdRead(Vmd, Port->Bus, 0, CFG_COMMAND) & CFG_STATUS_CAPABILITIES))
        return;

    Offset = VmdRead(Vmd, Port->Bus, 0, CFG_CAPABILITIES) & 0xFC;
    for (Guard = 0; Offset >= 0x40 && Guard < 48; Guard++)
    {
        ULONG Header = VmdRead(Vmd, Port->Bus, 0, Offset);

        if (Header == MAXULONG)
            return;
        if ((Header & 0xFF) == CAPABILITY_MSIX && Offset <= 0xF4)
        {
            ULONG Table = VmdRead(Vmd, Port->Bus, 0, Offset + 4);
            ULONG Count = ((Header >> 16) & 0x7FF) + 1;

            if ((Table & 7) != 0 || (Table & ~7UL) >= Port->BarLength || Count * 16 > Port->BarLength - (Table & ~7UL))
            {
                DPRINT1("intelvmd: the message table at %08lx is out of reach\n", Table);
                return;
            }
            Port->MsixCapability = Offset;
            Port->MsixTable = Table & ~7UL;
            Port->MsixCount = Count;
            return;
        }
        Offset = (Header >> 8) & 0xFC;
    }
}

static
VOID
VmdProbePort(_Inout_ PVMD_EXTENSION Vmd, _Inout_ PVMD_PORT Port)
{
    ULONG Id = VmdReadId(Vmd, Port->Bus, 0);
    ULONG Class;
    ULONG Low;
    ULONG High;
    ULONG Mask;

    Port->HasNvme = FALSE;
    if (Id == MAXULONG)
        return;
    Class = VmdRead(Vmd, Port->Bus, 0, CFG_CLASS) >> 8;
    if (Class != CLASS_NVME)
    {
        /* TODO: SATA controllers and switches behind the VMD */
        DPRINT1("intelvmd: bus %02x holds %08lx class %06lx, not driven\n", Port->Bus, Id, Class);
        return;
    }

    Low = VmdRead(Vmd, Port->Bus, 0, CFG_BAR0);
    High = VmdRead(Vmd, Port->Bus, 0, CFG_BAR0 + 4);
    if (Low & 1)
        return;
    VmdCommand(Vmd, Port->Bus, 0, 0, CFG_COMMAND_MEMORY);
    VmdWrite(Vmd, Port->Bus, 0, CFG_BAR0, MAXULONG);
    Mask = VmdRead(Vmd, Port->Bus, 0, CFG_BAR0) & ~0xFUL;
    VmdWrite(Vmd, Port->Bus, 0, CFG_BAR0, Low);
    if (Mask == 0)
        return;

    Port->BarLength = ~Mask + 1;
    Port->Bar = Low & ~0xFUL;
    if ((Low & 6) == 4)
        Port->Bar |= (ULONGLONG)High << 32;
    Port->HasNvme = TRUE;
    VmdFindMsix(Vmd, Port);
    DPRINT1("intelvmd: bus %02x holds NVMe controller %08lx, %lu KB of registers, %lu messages\n",
            Port->Bus, Id, Port->BarLength / 1024, Port->MsixCapability ? Port->MsixCount : 0);
}

/* Memory for the hidden devices */

static
BOOLEAN
VmdInWindow(_In_ PVMD_EXTENSION Vmd, _In_ ULONGLONG Base, _In_ ULONG Length)
{
    if (Base >= Vmd->WindowBase[0] && Base + Length <= Vmd->WindowBase[0] + Vmd->WindowLength[0])
        return TRUE;
    return Base >= Vmd->WindowBase[1] + VMD_WINDOW2_RESERVED &&
           Base + Length <= Vmd->WindowBase[1] + Vmd->WindowLength[1];
}

static
BOOLEAN
VmdBridgePasses(_Inout_ PVMD_EXTENSION Vmd, _In_ PVMD_PORT Port)
{
    ULONG Memory = VmdRead(Vmd, Vmd->BusStart, Port->Devfn, CFG_MEMORY_WINDOW);
    ULONG Prefetch = VmdRead(Vmd, Vmd->BusStart, Port->Devfn, CFG_PREFETCH_WINDOW);
    ULONGLONG Base = (ULONGLONG)(Memory & 0xFFF0) << 16;
    ULONGLONG Limit = (Memory & 0xFFF00000) | 0xFFFFF;

    if (Port->Bar >= Base && Port->Bar + Port->BarLength - 1 <= Limit)
        return TRUE;

    Base = (ULONGLONG)(Prefetch & 0xFFF0) << 16;
    Limit = (Prefetch & 0xFFF00000) | 0xFFFFF;
    if ((Prefetch & 0xF) == 1)
    {
        Base |= (ULONGLONG)VmdRead(Vmd, Vmd->BusStart, Port->Devfn, CFG_PREFETCH_BASE_HIGH) << 32;
        Limit |= (ULONGLONG)VmdRead(Vmd, Vmd->BusStart, Port->Devfn, CFG_PREFETCH_LIMIT_HIGH) << 32;
    }
    return Port->Bar >= Base && Port->Bar + Port->BarLength - 1 <= Limit;
}

static
BOOLEAN
VmdFirmwareLayoutUsable(_Inout_ PVMD_EXTENSION Vmd)
{
    ULONG Index;
    ULONG Other;

    for (Index = 0; Index < Vmd->PortCount; Index++)
    {
        PVMD_PORT Port = &Vmd->Ports[Index];

        if (!Port->HasNvme)
            continue;
        if (Port->Bar == 0 || !VmdInWindow(Vmd, Port->Bar, Port->BarLength) || !VmdBridgePasses(Vmd, Port))
            return FALSE;
        for (Other = 0; Other < Index; Other++)
        {
            if (Vmd->Ports[Other].HasNvme && Port->Bar < Vmd->Ports[Other].Bar + Vmd->Ports[Other].BarLength &&
                Vmd->Ports[Other].Bar < Port->Bar + Port->BarLength)
            {
                return FALSE;
            }
        }
    }
    return TRUE;
}

/* One window per port out of the first memory BAR; each is as aligned as its size asks for. */
static
VOID
VmdPlaceDevices(_Inout_ PVMD_EXTENSION Vmd)
{
    ULONGLONG Next = Vmd->WindowBase[0];
    ULONGLONG End = Vmd->WindowBase[0] + Vmd->WindowLength[0];
    ULONG Index;

    for (Index = 0; Index < Vmd->PortCount; Index++)
    {
        PVMD_PORT Port = &Vmd->Ports[Index];
        ULONGLONG Size;

        if (!Port->HasNvme)
            continue;
        Size = max(Port->BarLength, VMD_MIN_WINDOW);
        Next = (Next + Size - 1) & ~(Size - 1);
        if (Next + Size > End)
        {
            DPRINT1("intelvmd: no room left for the controller on bus %02x\n", Port->Bus);
            Port->HasNvme = FALSE;
            continue;
        }
        Port->Bar = Next;
        Next += Size;
    }
}

/* Puts the layout into the bridges and the devices; also what a wake from sleep needs. */
static
VOID
VmdProgram(_Inout_ PVMD_EXTENSION Vmd)
{
    ULONG Index;

    for (Index = 0; Index < Vmd->PortCount; Index++)
    {
        PVMD_PORT Port = &Vmd->Ports[Index];
        ULONGLONG Limit = (Port->Bar + Port->BarLength - 1) | (VMD_MIN_WINDOW - 1);
        BOOLEAN High = Limit > MAXULONG;

        VmdWriteBusNumbers(Vmd, Port);
        VmdCommand(Vmd, Vmd->BusStart, Port->Devfn, 0, CFG_COMMAND_MEMORY);
        /* A window whose limit is below its base is closed. */
        VmdWrite(Vmd, Vmd->BusStart, Port->Devfn, CFG_MEMORY_WINDOW,
                 (Port->HasNvme && !High) ? ((ULONG)Limit & 0xFFF00000) | (((ULONG)Port->Bar >> 16) & 0xFFF0) : 0x0000FFF0);
        VmdWrite(Vmd, Vmd->BusStart, Port->Devfn, CFG_PREFETCH_LIMIT_HIGH, (Port->HasNvme && High) ? (ULONG)(Limit >> 32) : 0);
        VmdWrite(Vmd, Vmd->BusStart, Port->Devfn, CFG_PREFETCH_BASE_HIGH,
                 (Port->HasNvme && High) ? (ULONG)(Port->Bar >> 32) : 0);
        VmdWrite(Vmd, Vmd->BusStart, Port->Devfn, CFG_PREFETCH_WINDOW,
                 (Port->HasNvme && High) ? ((ULONG)Limit & 0xFFF00000) | (((ULONG)Port->Bar >> 16) & 0xFFF0) : 0x0000FFF0);
        if (!Port->HasNvme)
            continue;

        VmdWrite(Vmd, Port->Bus, 0, CFG_BAR0, (ULONG)Port->Bar);
        if ((VmdRead(Vmd, Port->Bus, 0, CFG_BAR0) & 6) == 4)
            VmdWrite(Vmd, Port->Bus, 0, CFG_BAR0 + 4, (ULONG)(Port->Bar >> 32));
    }
}

static
VOID
VmdEnableDevices(_Inout_ PVMD_EXTENSION Vmd)
{
    ULONG Index;

    for (Index = 0; Index < Vmd->PortCount; Index++)
    {
        PVMD_PORT Port = &Vmd->Ports[Index];

        if (!Port->HasNvme)
            continue;
        VmdCommand(Vmd, Vmd->BusStart, Port->Devfn, CFG_COMMAND_MEMORY | CFG_COMMAND_MASTER, 0);
        if (Port->MsixCapability != 0)
        {
            ULONG Control = VmdRead(Vmd, Port->Bus, 0, Port->MsixCapability);

            /* A controller may look at this while its queues are made; nothing gets out before VmdEnableMessages. */
            VmdWrite(Vmd, Port->Bus, 0, Port->MsixCapability, Control | MSIX_ENABLE | MSIX_MASK_ALL);
        }
        VmdCommand(Vmd, Port->Bus, 0, CFG_COMMAND_MEMORY | CFG_COMMAND_MASTER | CFG_COMMAND_NO_INTX, 0);
    }
}

/* A hidden device's message names a message of the VMD by the destination field of its address. */
static
VOID
VmdEnableMessages(_Inout_ PVMD_EXTENSION Vmd)
{
    ULONG Index;
    ULONG Entry;

    if (Vmd->MessageCount == 0)
        return;
    for (Index = 0; Index < Vmd->PortCount; Index++)
    {
        PVMD_PORT Port = &Vmd->Ports[Index];
        PULONG Table;
        ULONG Control;

        if (!Port->HasNvme || Port->Registers == NULL || Port->MsixCapability == 0)
            continue;

        Table = (PULONG)(Port->Registers + Port->MsixTable);
        Control = VmdRead(Vmd, Port->Bus, 0, Port->MsixCapability);
        VmdWrite(Vmd, Port->Bus, 0, Port->MsixCapability, Control | MSIX_ENABLE | MSIX_MASK_ALL);
        for (Entry = 0; Entry < Port->MsixCount; Entry++)
            StorPortWriteRegisterUlong(Vmd, Table + Entry * 4 + 3, 1);
        StorPortWriteRegisterUlong(Vmd, Table + 0,
                                   VMD_MESSAGE_ADDRESS | (Vmd->Hub.Controllers[Port->HubIndex]->SharedMessage << 12));
        StorPortWriteRegisterUlong(Vmd, Table + 1, 0);
        StorPortWriteRegisterUlong(Vmd, Table + 2, 0);
        StorPortWriteRegisterUlong(Vmd, Table + 3, 0);
        StorPortReadRegisterUlong(Vmd, Table + 3);
        VmdWrite(Vmd, Port->Bus, 0, Port->MsixCapability, (Control | MSIX_ENABLE) & ~MSIX_MASK_ALL);
    }
}

/* The VMD itself */

static
BOOLEAN
VmdSetUpFunction(_Inout_ PVMD_EXTENSION Vmd)
{
    UCHAR Config[0x48];
    USHORT Command;
    USHORT VmdConfig;

    if (StorPortGetBusData(Vmd, PCIConfiguration, Vmd->SystemIoBusNumber, Vmd->SlotNumber, Config, sizeof(Config)) !=
        sizeof(Config))
    {
        return FALSE;
    }

    Command = (USHORT)(Config[CFG_COMMAND] | (Config[CFG_COMMAND + 1] << 8));
    Command |= CFG_COMMAND_MEMORY | CFG_COMMAND_MASTER;
    StorPortSetBusDataByOffset(Vmd, PCIConfiguration, Vmd->SystemIoBusNumber, Vmd->SlotNumber, &Command, CFG_COMMAND,
                               sizeof(Command));

    VmdConfig = (USHORT)(Config[VMD_CONFIG] | (Config[VMD_CONFIG + 1] << 8));
    Vmd->BusStart = 0;
    if (Config[VMD_CAPABILITY] & VMD_CAPABILITY_BUS_RESTRICT)
    {
        static const UCHAR Starts[] = { 0, 128, 224 };

        if (VMD_CONFIG_BUS_START(VmdConfig) >= RTL_NUMBER_OF(Starts))
        {
            DPRINT1("intelvmd: unknown first bus number, configuration %04x\n", VmdConfig);
            return FALSE;
        }
        Vmd->BusStart = Starts[VMD_CONFIG_BUS_START(VmdConfig)];
    }

    /* The hidden devices' messages have to come out as this function's own. */
    if (VmdConfig & VMD_CONFIG_MSI_BYPASS)
    {
        VmdConfig &= ~VMD_CONFIG_MSI_BYPASS;
        StorPortSetBusDataByOffset(Vmd, PCIConfiguration, Vmd->SystemIoBusNumber, Vmd->SlotNumber, &VmdConfig, VMD_CONFIG,
                                   sizeof(VmdConfig));
    }
    return TRUE;
}

static
BOOLEAN
VmdFindRanges(_Inout_ PVMD_EXTENSION Vmd, _In_ PPORT_CONFIGURATION_INFORMATION ConfigInfo)
{
    UCHAR Config[0x40];
    ULONG Bars[6];
    ULONGLONG Wanted[3];
    PACCESS_RANGE Ranges = *ConfigInfo->AccessRanges;
    ULONG Found;
    ULONG Index;

    if (StorPortGetBusData(Vmd, PCIConfiguration, Vmd->SystemIoBusNumber, Vmd->SlotNumber, Config, sizeof(Config)) !=
        sizeof(Config))
    {
        return FALSE;
    }
    RtlCopyMemory(Bars, &Config[CFG_BAR0], sizeof(Bars));

    /* The three windows are BAR0, BAR2 and BAR4, whether or not they are 64 bits wide. */
    for (Found = 0; Found < RTL_NUMBER_OF(Wanted); Found++)
    {
        Wanted[Found] = Bars[Found * 2] & ~0xFUL;
        if ((Bars[Found * 2] & 6) == 4)
            Wanted[Found] |= (ULONGLONG)Bars[Found * 2 + 1] << 32;
    }

    for (Found = 0; Found < RTL_NUMBER_OF(Wanted); Found++)
    {
        for (Index = 0; Index < ConfigInfo->NumberOfAccessRanges; Index++)
        {
            if (Ranges[Index].RangeInMemory && Ranges[Index].RangeLength != 0 &&
                (ULONGLONG)Ranges[Index].RangeStart.QuadPart == Wanted[Found])
            {
                break;
            }
        }
        if (Index == ConfigInfo->NumberOfAccessRanges)
        {
            DPRINT1("intelvmd: no resource for the BAR at %I64x\n", Wanted[Found]);
            return FALSE;
        }
        if (Found == 0)
        {
            Vmd->ConfigBase = Wanted[Found];
            Vmd->ConfigLength = Ranges[Index].RangeLength;
        }
        else
        {
            Vmd->WindowBase[Found - 1] = Wanted[Found];
            Vmd->WindowLength[Found - 1] = Ranges[Index].RangeLength;
        }
    }
    return Vmd->ConfigLength >= 2 * VMD_BUS_BYTES && Vmd->WindowLength[1] > VMD_WINDOW2_RESERVED;
}

/* Storport entry points */

static
ULONG
NTAPI
VmdFindAdapter(_In_ PVOID DeviceExtension,
               _In_ PVOID HwContext,
               _In_ PVOID BusInformation,
               _In_ PCHAR ArgumentString,
               _Inout_ PPORT_CONFIGURATION_INFORMATION ConfigInfo,
               _Out_ PBOOLEAN Again)
{
    PVMD_EXTENSION Vmd = (PVMD_EXTENSION)DeviceExtension;
    PUCHAR Uncached;
    ULONG Index;

    UNREFERENCED_PARAMETER(HwContext);
    UNREFERENCED_PARAMETER(BusInformation);
    UNREFERENCED_PARAMETER(ArgumentString);
    *Again = FALSE;

    Vmd->SystemIoBusNumber = ConfigInfo->SystemIoBusNumber;
    Vmd->SlotNumber = ConfigInfo->SlotNumber;
    Vmd->InterfaceType = ConfigInfo->AdapterInterfaceType;
    NvmeHubSetup(&Vmd->Hub, Vmd, "intelvmd");

    if (!VmdFindRanges(Vmd, ConfigInfo) || !VmdSetUpFunction(Vmd))
        return SP_RETURN_NOT_FOUND;
    Vmd->BusCount = (ULONG)min(Vmd->ConfigLength >> VMD_BUS_SHIFT, (ULONGLONG)(256 - Vmd->BusStart));
    DPRINT1("intelvmd: buses %02x-%02lx, memory %I64x+%I64x and %I64x+%I64x\n", Vmd->BusStart,
            Vmd->BusStart + Vmd->BusCount - 1, Vmd->WindowBase[0], Vmd->WindowLength[0], Vmd->WindowBase[1],
            Vmd->WindowLength[1]);

    if (VmdBus(Vmd, Vmd->BusStart) == NULL)
        return SP_RETURN_ERROR;
    VmdFindPorts(Vmd);
    if (Vmd->PortCount >= Vmd->BusCount)
        Vmd->PortCount = Vmd->BusCount - 1;

    if (!VmdBusNumbersUsable(Vmd))
    {
        Vmd->OwnLayout = TRUE;
        for (Index = 0; Index < Vmd->PortCount; Index++)
        {
            Vmd->Ports[Index].Bus = (UCHAR)(Vmd->BusStart + 1 + Index);
            VmdWriteBusNumbers(Vmd, &Vmd->Ports[Index]);
        }
    }
    for (Index = 0; Index < Vmd->PortCount; Index++)
        VmdProbePort(Vmd, &Vmd->Ports[Index]);

    if (Vmd->OwnLayout || !VmdFirmwareLayoutUsable(Vmd))
    {
        Vmd->OwnLayout = TRUE;
        VmdPlaceDevices(Vmd);
        VmdProgram(Vmd);
    }
    DPRINT1("intelvmd: %lu ports, %s layout\n", Vmd->PortCount, Vmd->OwnLayout ? "own" : "firmware");
    VmdEnableDevices(Vmd);

    for (Index = 0; Index < Vmd->PortCount; Index++)
    {
        PVMD_PORT Port = &Vmd->Ports[Index];
        STOR_PHYSICAL_ADDRESS Address;

        if (!Port->HasNvme)
            continue;
        Address.QuadPart = Port->Bar;
        Port->Registers = (PUCHAR)StorPortGetDeviceBase(Vmd, Vmd->InterfaceType, Vmd->SystemIoBusNumber, Address,
                                                        Port->BarLength, FALSE);
        Port->HubIndex = Vmd->Hub.Count;
        if (Port->Registers == NULL || !NvmeHubAdd(&Vmd->Hub, Port->Registers, Port->BarLength))
        {
            DPRINT1("intelvmd: the controller on bus %02x cannot be used\n", Port->Bus);
            Port->Registers = NULL;
        }
    }
    if (Vmd->Hub.Count == 0)
    {
        DPRINT1("intelvmd: no NVMe controller found\n");
        return SP_RETURN_NOT_FOUND;
    }

    ConfigInfo->ScatterGather = TRUE;
    ConfigInfo->Master = TRUE;
    if (ConfigInfo->Dma64BitAddresses & SCSI_DMA64_SYSTEM_SUPPORTED)
        ConfigInfo->Dma64BitAddresses = SCSI_DMA64_MINIPORT_FULL64BIT_NO_BOUNDARY_REQ_SUPPORTED;
    Uncached = (PUCHAR)StorPortGetUncachedExtension(Vmd, ConfigInfo, Vmd->Hub.MemorySize);
    if (Uncached == NULL)
        return SP_RETURN_ERROR;
    NvmeHubAttach(&Vmd->Hub, Uncached);

    ConfigInfo->MaximumTransferLength = NvmeHubTransferLimit(&Vmd->Hub);
    ConfigInfo->NumberOfPhysicalBreaks = ((ConfigInfo->MaximumTransferLength + PAGE_SIZE - 1) / PAGE_SIZE) + 1;
    ConfigInfo->AlignmentMask = 0x3;
    ConfigInfo->CachesData = TRUE;
    ConfigInfo->NumberOfBuses = (UCHAR)Vmd->Hub.Count;
    ConfigInfo->MaximumNumberOfTargets = 1;
    ConfigInfo->MaximumNumberOfLogicalUnits = NVME_MAX_NAMESPACES;
    ConfigInfo->SynchronizationModel = StorSynchronizeFullDuplex;
    return SP_RETURN_FOUND;
}

static
BOOLEAN
NTAPI
VmdHwMSInterrupt(_In_ PVOID DeviceExtension, _In_ ULONG MessageId)
{
    /* Also the VMD's own message (hot plug), which needs no answer. */
    NvmeHubMessage(&((PVMD_EXTENSION)DeviceExtension)->Hub, MessageId);
    return TRUE;
}

static
ULONG
NTAPI
VmdHwFindAdapter(_In_ PVOID DeviceExtension,
                 _In_ PVOID HwContext,
                 _In_ PVOID BusInformation,
                 _In_ PCHAR ArgumentString,
                 _Inout_ PPORT_CONFIGURATION_INFORMATION ConfigInfo,
                 _Out_ PBOOLEAN Again)
{
    ULONG Status = VmdFindAdapter(DeviceExtension, HwContext, BusInformation, ArgumentString, ConfigInfo, Again);

    if (Status == SP_RETURN_FOUND)
    {
        ConfigInfo->HwMSInterruptRoutine = VmdHwMSInterrupt;
        ConfigInfo->InterruptSynchronizationMode = InterruptSynchronizePerMessage;
    }
    return Status;
}

static
BOOLEAN
NTAPI
VmdHwInterrupt(_In_ PVOID DeviceExtension)
{
    /* The hidden devices have no wired interrupt. */
    UNREFERENCED_PARAMETER(DeviceExtension);
    return FALSE;
}

static
BOOLEAN
NTAPI
VmdHwInitialize(_In_ PVOID DeviceExtension)
{
    PVMD_EXTENSION Vmd = (PVMD_EXTENSION)DeviceExtension;
    MESSAGE_INTERRUPT_INFORMATION Information;

    for (Vmd->MessageCount = 0; Vmd->MessageCount < 32; Vmd->MessageCount++)
    {
        RtlZeroMemory(&Information, sizeof(Information));
        if (StorPortGetMSIInfo(Vmd, Vmd->MessageCount, &Information) != STOR_STATUS_SUCCESS)
            break;
    }
    DPRINT1("intelvmd: %lu NVMe controller(s) on %lu message(s)\n", Vmd->Hub.Count, Vmd->MessageCount);
    NvmeHubInitialize(&Vmd->Hub, Vmd->MessageCount);
    VmdEnableMessages(Vmd);
    return TRUE;
}

static
BOOLEAN
NTAPI
VmdHwStartIo(_In_ PVOID DeviceExtension, _In_ PSCSI_REQUEST_BLOCK Srb)
{
    PVMD_EXTENSION Vmd = (PVMD_EXTENSION)DeviceExtension;
    PNVME_DEVICE_EXTENSION Device = NvmeHubFind(&Vmd->Hub, Srb->PathId);

    if (Device == NULL)
    {
        Srb->SrbStatus = SRB_STATUS_INVALID_PATH_ID;
        StorPortNotification(RequestComplete, Vmd, Srb);
        return TRUE;
    }
    NvmeHubStartIo(&Vmd->Hub, Device, Srb);
    return TRUE;
}

static
BOOLEAN
NTAPI
VmdHwResetBus(_In_ PVOID DeviceExtension, _In_ ULONG PathId)
{
    PNVME_DEVICE_EXTENSION Device = NvmeHubFind(&((PVMD_EXTENSION)DeviceExtension)->Hub, PathId);

    return Device == NULL || NvmeResetController(Device);
}

static
SCSI_ADAPTER_CONTROL_STATUS
NTAPI
VmdHwAdapterControl(_In_ PVOID DeviceExtension, _In_ SCSI_ADAPTER_CONTROL_TYPE ControlType, _In_ PVOID Parameters)
{
    PVMD_EXTENSION Vmd = (PVMD_EXTENSION)DeviceExtension;

    switch (ControlType)
    {
        case ScsiQuerySupportedControlTypes:
        {
            PSCSI_SUPPORTED_CONTROL_TYPE_LIST List = (PSCSI_SUPPORTED_CONTROL_TYPE_LIST)Parameters;

            if (List->MaxControlType > ScsiQuerySupportedControlTypes)
                List->SupportedTypeList[ScsiQuerySupportedControlTypes] = TRUE;
            if (List->MaxControlType > ScsiStopAdapter)
                List->SupportedTypeList[ScsiStopAdapter] = TRUE;
            if (List->MaxControlType > ScsiRestartAdapter)
                List->SupportedTypeList[ScsiRestartAdapter] = TRUE;
            return ScsiAdapterControlSuccess;
        }

        case ScsiStopAdapter:
            NvmeHubStop(&Vmd->Hub);
            return ScsiAdapterControlSuccess;

        case ScsiRestartAdapter:
            if (!VmdSetUpFunction(Vmd))
                return ScsiAdapterControlUnsuccessful;
            /* The hidden bridges forget everything while the machine sleeps, the firmware's setup included. */
            VmdProgram(Vmd);
            VmdEnableDevices(Vmd);
            NvmeHubRestart(&Vmd->Hub);
            VmdEnableMessages(Vmd);
            return ScsiAdapterControlSuccess;

        default:
            return ScsiAdapterControlUnsuccessful;
    }
}

ULONG
NTAPI
DriverEntry(_In_ PVOID DriverObject, _In_ PVOID RegistryPath)
{
    HW_INITIALIZATION_DATA InitData;

    RtlZeroMemory(&InitData, sizeof(InitData));
    InitData.HwInitializationDataSize = sizeof(InitData);
    InitData.AdapterInterfaceType = PCIBus;
    InitData.HwInitialize = VmdHwInitialize;
    InitData.HwStartIo = VmdHwStartIo;
    InitData.HwInterrupt = VmdHwInterrupt;
    InitData.HwFindAdapter = VmdHwFindAdapter;
    InitData.HwResetBus = VmdHwResetBus;
    InitData.HwAdapterControl = VmdHwAdapterControl;
    InitData.DeviceExtensionSize = sizeof(VMD_EXTENSION);
    InitData.SrbExtensionSize = sizeof(NVME_SRB_EXTENSION);
    InitData.NumberOfAccessRanges = 6;
    InitData.MapBuffers = STOR_MAP_NON_READ_WRITE_BUFFERS;
    InitData.NeedPhysicalAddresses = TRUE;
    InitData.TaggedQueuing = TRUE;
    InitData.AutoRequestSense = TRUE;
    InitData.MultipleRequestPerLu = TRUE;
    return StorPortInitialize(DriverObject, RegistryPath, &InitData, NULL);
}
