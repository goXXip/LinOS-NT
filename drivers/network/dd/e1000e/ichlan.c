/*
 * PROJECT:     LinOS NT Intel Gigabit Ethernet Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Intel 82566/82567/82562 (ICH8, ICH9, ICH10) chipset LAN and 82571/82572/82573/82574/82583 adapters
 * COPYRIGHT:   Copyright 2026 LinOS contributors
 *              Register facts follow the BSD-licensed FreeBSD e1000 driver, Copyright (c) 2001-2020, Intel Corporation
 */

#include "e1000.h"

#define ICH_REG_PBS                 0x1008
#define ICH_REG_KABGTXD             0x3004
#define ICH_REG_TXDCTL1             0x3928
#define ICH_REG_RFCTL               0x5008
#define ICH_REG_EXTCNF_CTRL         0x0F00
#define ICH_REG_PHY_CTRL            0x0F10
#define ICH_REG_PBA                 0x1000
#define ICH_REG_GCR2                0x5B64

#define ICH_EXTCNF_CTRL_SWFLAG      0x00000020
#define ICH_STATUS_LAN_INIT_DONE    0x00000200
#define ICH_PHY_CTRL_D0A_LPLU       0x00000002
#define ICH_PHY_CTRL_GBE_DISABLE    0x00000040
#define ICH_KABGTXD_BGSQLBIAS       0x00050000
#define ICH_CTRL_EXT_RO_DIS         0x00020000
#define ICH_CTRL_EXT_RESERVED_22    0x00400000
#define ICH_CTRL_EXT_RESERVED_23    0x00800000
#define ICH_CTRL_EXT_DRV_LOAD       0x10000000
#define ICH_TXDCTL_COUNT_DESC       0x00400000
#define ICH_RFCTL_NFS_DISABLE       0x000000C0
#define ICH_SWSM_DRV_LOAD           0x00000008

#define ICH_MII_BMCR                0
#define ICH_MII_PHYSID1             2
#define ICH_BMCR_RESTART            0x0200
#define ICH_BMCR_ISOLATE            0x0400
#define ICH_BMCR_POWER_DOWN         0x0800
#define ICH_BMCR_AUTONEG            0x1000

static const struct
{
    USHORT DeviceId;
    UCHAR Family;
} E1000ClassicDevices[] =
{
    { 0x105E, E1000Family82571 }, { 0x10A4, E1000Family82571 }, { 0x10D5, E1000Family82571 },
    { 0x10BC, E1000Family82571 }, { 0x107D, E1000Family82571 }, { 0x10B9, E1000Family82571 },
    { 0x108B, E1000Family82573 }, { 0x108C, E1000Family82573 }, { 0x109A, E1000Family82573 },
    { 0x10D3, E1000Family82574 }, { 0x10F6, E1000Family82574 }, { 0x150C, E1000Family82574 },
    { 0x1501, E1000FamilyIch8 },  { 0x1049, E1000FamilyIch8 },  { 0x104A, E1000FamilyIch8 },
    { 0x104B, E1000FamilyIch8 },  { 0x104C, E1000FamilyIch8 },  { 0x10C4, E1000FamilyIch8 },
    { 0x10C5, E1000FamilyIch8 },  { 0x104D, E1000FamilyIch8 },
    { 0x10BF, E1000FamilyIch9 },  { 0x10F5, E1000FamilyIch9 },  { 0x10CB, E1000FamilyIch9 },
    { 0x10BD, E1000FamilyIch9 },  { 0x10E5, E1000FamilyIch9 },  { 0x294C, E1000FamilyIch9 },
    { 0x10C0, E1000FamilyIch9 },  { 0x10C3, E1000FamilyIch9 },  { 0x10C2, E1000FamilyIch9 },
    { 0x10CC, E1000FamilyIch9 },  { 0x10CD, E1000FamilyIch9 },  { 0x10CE, E1000FamilyIch9 },
    { 0x10DE, E1000FamilyIch9 },  { 0x10DF, E1000FamilyIch9 },  { 0x1525, E1000FamilyIch9 },
};

static
VOID
E1000ClassicDelay(
    _In_ ULONG Milliseconds)
{
    ULONG Index;

    if (KeGetCurrentIrql() < DISPATCH_LEVEL)
    {
        NdisMSleep(Milliseconds * 1000);
        return;
    }

    for (Index = 0; Index < Milliseconds * 20; Index++)
        NdisStallExecution(50);
}

static
VOID
E1000ClassicSetBits(
    _In_ PE1000_ADAPTER Adapter,
    _In_ ULONG Register,
    _In_ ULONG Clear,
    _In_ ULONG Set)
{
    E1000_WRITE_REG(Adapter, Register, (E1000_READ_REG(Adapter, Register) & ~Clear) | Set);
}

static
BOOLEAN
E1000ClassicMdic(
    _In_ PE1000_ADAPTER Adapter,
    _In_ ULONG PhyAddress,
    _In_ ULONG Register,
    _In_ ULONG Operation,
    _Inout_ PUSHORT Data)
{
    ULONG Value, Poll;

    Value = Operation | (Register << E1000_MDIC_REGADD_SHIFT) | (PhyAddress << E1000_MDIC_PHYADD_SHIFT);
    if (Operation == E1000_MDIC_OP_WRITE)
        Value |= *Data;
    E1000_WRITE_REG(Adapter, E1000_REG_MDIC, Value);
    for (Poll = 0; Poll < 200; Poll++)
    {
        NdisStallExecution(50);
        Value = E1000_READ_REG(Adapter, E1000_REG_MDIC);
        if (Value & E1000_MDIC_R)
            break;
    }
    if (!(Value & E1000_MDIC_R) || (Value & E1000_MDIC_E))
        return FALSE;

    if (Operation == E1000_MDIC_OP_READ)
        *Data = (USHORT)(Value & E1000_MDIC_DATA_MASK);
    return TRUE;
}

/* The firmware shares the PHY and the reset of these controllers through this flag */
static
BOOLEAN
E1000ClassicAcquire(
    _In_ PE1000_ADAPTER Adapter)
{
    ULONG Poll;

    if (Adapter->Family == E1000Family82571)
        return TRUE;

    for (Poll = 0; Poll < 200; Poll++)
    {
        if (Adapter->Family == E1000FamilyIch8 || Adapter->Family == E1000FamilyIch9)
        {
            if (E1000_READ_REG(Adapter, ICH_REG_EXTCNF_CTRL) & ICH_EXTCNF_CTRL_SWFLAG)
            {
                E1000ClassicDelay(1);
                continue;
            }
        }
        E1000ClassicSetBits(Adapter, ICH_REG_EXTCNF_CTRL, 0, ICH_EXTCNF_CTRL_SWFLAG);
        if (E1000_READ_REG(Adapter, ICH_REG_EXTCNF_CTRL) & ICH_EXTCNF_CTRL_SWFLAG)
            return TRUE;
        E1000ClassicDelay(1);
    }

    DPRINT1("E1000: Device 0x%04x: the firmware keeps the PHY\n", Adapter->DeviceId);
    return FALSE;
}

static
VOID
E1000ClassicRelease(
    _In_ PE1000_ADAPTER Adapter)
{
    if (Adapter->Family != E1000Family82571)
        E1000ClassicSetBits(Adapter, ICH_REG_EXTCNF_CTRL, ICH_EXTCNF_CTRL_SWFLAG, 0);
}

/* Another system or the firmware may have left the PHY powered down or without auto-negotiation */
static
VOID
E1000ClassicWakePhy(
    _In_ PE1000_ADAPTER Adapter)
{
    USHORT Id, Control;
    ULONG Address;

    if (!E1000ClassicAcquire(Adapter))
        return;

    for (Address = 1; Address <= 2; Address++)
    {
        if (!E1000ClassicMdic(Adapter, Address, ICH_MII_PHYSID1, E1000_MDIC_OP_READ, &Id) ||
            Id == 0 || Id == 0xFFFF ||
            !E1000ClassicMdic(Adapter, Address, ICH_MII_BMCR, E1000_MDIC_OP_READ, &Control) ||
            Control == 0xFFFF)
        {
            continue;
        }

        if ((Control & (ICH_BMCR_POWER_DOWN | ICH_BMCR_ISOLATE)) || !(Control & ICH_BMCR_AUTONEG))
        {
            Control &= ~(ICH_BMCR_POWER_DOWN | ICH_BMCR_ISOLATE);
            Control |= ICH_BMCR_AUTONEG | ICH_BMCR_RESTART;
            E1000ClassicMdic(Adapter, Address, ICH_MII_BMCR, E1000_MDIC_OP_WRITE, &Control);
        }
        break;
    }

    E1000ClassicRelease(Adapter);
}

/* Settings the specification updates of these controllers ask every driver for */
static
VOID
E1000ClassicInitializeBits(
    _In_ PE1000_ADAPTER Adapter)
{
    const BOOLEAN Ich = Adapter->IsIchLan;
    ULONG Set, SingleRequest;

    E1000ClassicSetBits(Adapter, E1000_REG_TXDCTL, 0, ICH_TXDCTL_COUNT_DESC);
    E1000ClassicSetBits(Adapter, ICH_REG_TXDCTL1, 0, ICH_TXDCTL_COUNT_DESC);
    SingleRequest = (E1000_READ_REG(Adapter, E1000_REG_TCTL) & E1000_TCTL_MULR) ? 0 : (1UL << 28);

    if (Ich)
    {
        E1000ClassicSetBits(Adapter, ICH_REG_KABGTXD, 0, ICH_KABGTXD_BGSQLBIAS);
        E1000ClassicSetBits(Adapter, E1000_REG_CTRL_EXT, 0, ICH_CTRL_EXT_RESERVED_22);
        Set = (1UL << 23) | (1UL << 24) | (1UL << 26) | (1UL << 27);
        if (Adapter->Family == E1000FamilyIch8)
            Set |= (1UL << 28) | (1UL << 29);
        E1000ClassicSetBits(Adapter, E1000_REG_TARC0, 0, Set);
        E1000ClassicSetBits(Adapter, E1000_REG_TARC1, 1UL << 28,
                            SingleRequest | (1UL << 24) | (1UL << 26) | (1UL << 30));
        if (Adapter->Family == E1000FamilyIch8)
            E1000ClassicSetBits(Adapter, E1000_REG_STATUS, 1UL << 31, 0);
        E1000ClassicSetBits(Adapter, ICH_REG_RFCTL, 0, ICH_RFCTL_NFS_DISABLE);
        E1000ClassicSetBits(Adapter, E1000_REG_CTRL_EXT, 0, ICH_CTRL_EXT_RO_DIS | ICH_CTRL_EXT_DRV_LOAD);
        return;
    }

    if (Adapter->Family == E1000Family82571)
    {
        E1000ClassicSetBits(Adapter, E1000_REG_TARC0, 0xFUL << 27,
                            (1UL << 23) | (1UL << 24) | (1UL << 25) | (1UL << 26));
        E1000ClassicSetBits(Adapter, E1000_REG_TARC1, (1UL << 28) | (1UL << 29) | (1UL << 30),
                            SingleRequest | (1UL << 22) | (1UL << 24) | (1UL << 25) | (1UL << 26));
        E1000ClassicSetBits(Adapter, E1000_REG_CTRL_EXT, 0, ICH_CTRL_EXT_DRV_LOAD);
        return;
    }

    E1000ClassicSetBits(Adapter, E1000_REG_TARC0, 0xFUL << 27,
                        Adapter->Family == E1000Family82574 ? (1UL << 26) : 0);
    E1000ClassicSetBits(Adapter, E1000_REG_CTRL, 1UL << 29, 0);
    E1000ClassicSetBits(Adapter, E1000_REG_CTRL_EXT, ICH_CTRL_EXT_RESERVED_23, ICH_CTRL_EXT_RESERVED_22);
    if (Adapter->Family == E1000Family82573)
    {
        E1000ClassicSetBits(Adapter, E1000_REG_SWSM, 0, ICH_SWSM_DRV_LOAD);
    }
    else
    {
        E1000ClassicSetBits(Adapter, E1000_REG_GCR, 0, 1UL << 22);
        E1000ClassicSetBits(Adapter, ICH_REG_GCR2, 0, 1);
        E1000ClassicSetBits(Adapter, E1000_REG_CTRL_EXT, 0, ICH_CTRL_EXT_DRV_LOAD);
    }
}

BOOLEAN
E1000ClassicRecognize(
    _Inout_ PE1000_ADAPTER Adapter)
{
    ULONG Index;

    Adapter->Family = E1000FamilyLegacy;
    Adapter->IsIchLan = FALSE;
    for (Index = 0; Index < ARRAYSIZE(E1000ClassicDevices); Index++)
    {
        if (E1000ClassicDevices[Index].DeviceId == Adapter->DeviceId)
        {
            Adapter->Family = E1000ClassicDevices[Index].Family;
            Adapter->IsIchLan = Adapter->Family == E1000FamilyIch8 || Adapter->Family == E1000FamilyIch9;
            /* Only the 82574 has the MSI-X registers that IsPCIe stands for */
            Adapter->IsPCIe = Adapter->Family == E1000Family82574;
            return TRUE;
        }
    }

    return FALSE;
}

NDIS_STATUS
E1000ClassicResetHardware(
    _Inout_ PE1000_ADAPTER Adapter)
{
    BOOLEAN Acquired;
    ULONG Value, Poll;

    ASSERT(Adapter->Family != E1000FamilyLegacy);

    E1000ClassicSetBits(Adapter, E1000_REG_CTRL, 0, E1000_CTRL_GIO_MASTER_DIS);
    for (Poll = 0; Poll < 800; Poll++)
    {
        if (!(E1000_READ_REG(Adapter, E1000_REG_STATUS) & E1000_STATUS_GIO_MASTER_EN))
            break;
        NdisStallExecution(100);
    }

    E1000_WRITE_REG(Adapter, E1000_REG_IMC, 0xFFFFFFFF);
    E1000_WRITE_REG(Adapter, E1000_REG_RCTL, 0);
    E1000_WRITE_REG(Adapter, E1000_REG_TCTL, E1000_TCTL_PSP);
    E1000_READ_REG(Adapter, E1000_REG_STATUS);
    E1000ClassicDelay(10);

    if (Adapter->Family == E1000FamilyIch8)
    {
        E1000_WRITE_REG(Adapter, ICH_REG_PBA, 0x0008);
        E1000_WRITE_REG(Adapter, ICH_REG_PBS, 0x0010);
    }

    Acquired = E1000ClassicAcquire(Adapter);
    E1000ClassicSetBits(Adapter, E1000_REG_CTRL, 0, E1000_CTRL_RST);
    E1000ClassicDelay(20);
    if (Acquired)
        E1000ClassicRelease(Adapter);

    /* The controller loads its address and settings from its NVM now */
    for (Poll = 0; Poll < 100; Poll++)
    {
        if (Adapter->IsIchLan)
        {
            Value = E1000_READ_REG(Adapter, E1000_REG_STATUS);
            if (Value & ICH_STATUS_LAN_INIT_DONE)
                break;
        }
        else if (E1000_READ_REG(Adapter, E1000_REG_EECD) & E1000_EECD_AUTO_RD)
        {
            break;
        }
        E1000ClassicDelay(1);
    }
    if (Adapter->Family == E1000Family82573 || Adapter->Family == E1000Family82574)
        E1000ClassicDelay(25);

    Value = E1000_READ_REG(Adapter, E1000_REG_STATUS);
    if (Value == 0xFFFFFFFF || (E1000_READ_REG(Adapter, E1000_REG_CTRL) & E1000_CTRL_RST))
    {
        DPRINT1("E1000: Device 0x%04x does not answer after the reset\n", Adapter->DeviceId);
        return NDIS_STATUS_HARD_ERRORS;
    }
    if (Adapter->IsIchLan)
        E1000_WRITE_REG(Adapter, E1000_REG_STATUS, Value & ~(ICH_STATUS_LAN_INIT_DONE | E1000_STATUS_PHYRA));

    E1000_WRITE_REG(Adapter, E1000_REG_IMC, 0xFFFFFFFF);
    E1000_READ_REG(Adapter, E1000_REG_ICR);

    E1000ClassicInitializeBits(Adapter);

    if (Adapter->IsIchLan)
    {
        E1000ClassicSetBits(Adapter, ICH_REG_PHY_CTRL, ICH_PHY_CTRL_D0A_LPLU | ICH_PHY_CTRL_GBE_DISABLE, 0);
        for (Poll = 0; Poll < 32; Poll++)
            E1000_WRITE_REG_ARRAY(Adapter, E1000_REG_MTA, Poll, 0);
    }
    E1000ClassicWakePhy(Adapter);

    E1000ClassicSetBits(Adapter, E1000_REG_CTRL,
                        E1000_CTRL_LRST | E1000_CTRL_VME | E1000_CTRL_FRCSPD | E1000_CTRL_FRCDPLX,
                        E1000_CTRL_SLU | E1000_CTRL_ASDE);

    Adapter->CurrentPowerState = E1000PowerStateD0;
    Adapter->NdisPowerState = NdisDeviceStateD0;
    return NDIS_STATUS_SUCCESS;
}

VOID
E1000ClassicHalt(
    _Inout_ PE1000_ADAPTER Adapter)
{
    if (Adapter->IoBase == NULL || Adapter->Family == E1000FamilyLegacy)
        return;

    if (Adapter->Family == E1000Family82573)
        E1000ClassicSetBits(Adapter, E1000_REG_SWSM, ICH_SWSM_DRV_LOAD, 0);
    else
        E1000ClassicSetBits(Adapter, E1000_REG_CTRL_EXT, ICH_CTRL_EXT_DRV_LOAD, 0);
}
