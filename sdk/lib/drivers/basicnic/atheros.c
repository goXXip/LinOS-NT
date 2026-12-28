/*-
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Copyright (c) 2009, Pyun YongHyeon <yongari@FreeBSD.org>
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice unmodified, this list of conditions, and the following
 *    disclaimer.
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

/*
 * Qualcomm Atheros AR813x, AR815x, AR816x, AR817x and Killer E2200, E2400, E2500
 * Ethernet, polled. The hardware sequences are those of the FreeBSD alc(4) driver.
 * Adaptation for LinOS NT: Copyright 2026 LinOS contributors
 */

#include "simplenic.h"
#include <stdint.h>
#include "alcreg.h"

#define ALC_FLAG_816X       0x01
#define ALC_FLAG_FASTETHER  0x02
#define ALC_FLAG_LINK_WAR   0x04
#define ALC_FLAG_SPEED_SW   0x08
#define ALC_FLAG_HALF_BURST 0x10

#define ALC_TX_OFFSET       0x0000
#define ALC_RX_OFFSET       0x1000
#define ALC_RR_OFFSET       0x2000

#define ALC_LINK            State[0]
#define ALC_READ_BURST      State[1]

#define ALC_POLL_COUNT      1000

#define MII_BMSR            0x01
#define MII_BMSR_LINK       0x0004
#define ALC_SSR             0x11
#define ALC_SSR_SPEED_MASK  0xC000
#define ALC_SSR_1000        0x8000
#define ALC_SSR_100         0x4000
#define ALC_SSR_DUPLEX      0x2000
#define ALC_SSR_RESOLVED    0x0800

#define ALC_TX_RING(Nic)    ((volatile struct tx_desc *)((Nic)->Ring + ALC_TX_OFFSET))
#define ALC_RX_RING(Nic)    ((volatile struct rx_desc *)((Nic)->Ring + ALC_RX_OFFSET))
#define ALC_RR_RING(Nic)    ((volatile struct rx_rdesc *)((Nic)->Ring + ALC_RR_OFFSET))

C_ASSERT(SIMPLENIC_TX_COUNT * sizeof(struct tx_desc) <= ALC_RX_OFFSET - ALC_TX_OFFSET);
C_ASSERT(SIMPLENIC_RX_COUNT * sizeof(struct rx_desc) <= ALC_RR_OFFSET - ALC_RX_OFFSET);
C_ASSERT(SIMPLENIC_RX_COUNT * sizeof(struct rx_rdesc) <= SIMPLENIC_RING_SIZE - ALC_RR_OFFSET);
C_ASSERT(sizeof(struct rx_rdesc) == 16);
C_ASSERT(sizeof(struct tx_desc) == 16);

static
VOID
AlcModify(
    _In_ PSIMPLENIC Nic,
    _In_ ULONG Register,
    _In_ ULONG Clear,
    _In_ ULONG Set)
{
    NicWrite32(Nic, Register, (NicRead32(Nic, Register) & ~Clear) | Set);
}

static
BOOLEAN
AlcEarlyRevision(
    _In_ PSIMPLENIC Nic)
{
    return AR816X_REV(Nic->Revision) <= AR816X_REV_A1 && (Nic->Revision & 0x01);
}

static
USHORT
AlcMdio(
    _In_ PSIMPLENIC Nic,
    _In_ ULONG Command)
{
    ULONG Busy = MDIO_OP_BUSY, Value = 0, i;

    if (!(Nic->Flags & ALC_FLAG_816X))
        Busy |= MDIO_OP_EXECUTE;
    if ((Nic->Flags & ALC_FLAG_816X) && Nic->ALC_LINK)
        Command |= MDIO_CLK_25_128;

    NicWrite32(Nic, ALC_MDIO, MDIO_OP_EXECUTE | MDIO_SUP_PREAMBLE | Command);
    for (i = 0; i < ALC_POLL_COUNT; i++)
    {
        NicStall(5);
        Value = NicRead32(Nic, ALC_MDIO);
        if (!(Value & Busy))
            return (USHORT)(Value & MDIO_DATA_MASK);
    }

    return 0;
}

static
USHORT
AlcReadPhy(
    _In_ PSIMPLENIC Nic,
    _In_ ULONG Register)
{
    return AlcMdio(Nic, MDIO_OP_READ | MDIO_REG_ADDR(Register));
}

static
VOID
AlcWritePhy(
    _In_ PSIMPLENIC Nic,
    _In_ ULONG Register,
    _In_ USHORT Value)
{
    AlcMdio(Nic, MDIO_OP_WRITE | MDIO_REG_ADDR(Register) | Value);
}

static
USHORT
AlcReadDebug(
    _In_ PSIMPLENIC Nic,
    _In_ USHORT Register)
{
    AlcWritePhy(Nic, ALC_MII_DBG_ADDR, Register);
    return AlcReadPhy(Nic, ALC_MII_DBG_DATA);
}

static
VOID
AlcWriteDebug(
    _In_ PSIMPLENIC Nic,
    _In_ USHORT Register,
    _In_ USHORT Value)
{
    AlcWritePhy(Nic, ALC_MII_DBG_ADDR, Register);
    AlcWritePhy(Nic, ALC_MII_DBG_DATA, Value);
}

static
USHORT
AlcReadExtended(
    _In_ PSIMPLENIC Nic,
    _In_ ULONG Device,
    _In_ ULONG Register)
{
    NicWrite32(Nic, ALC_EXT_MDIO, EXT_MDIO_REG(Register) | EXT_MDIO_DEVADDR(Device));
    return AlcMdio(Nic, MDIO_OP_READ | MDIO_MODE_EXT);
}

static
VOID
AlcWriteExtended(
    _In_ PSIMPLENIC Nic,
    _In_ ULONG Device,
    _In_ ULONG Register,
    _In_ USHORT Value)
{
    NicWrite32(Nic, ALC_EXT_MDIO, EXT_MDIO_REG(Register) | EXT_MDIO_DEVADDR(Device));
    AlcMdio(Nic, MDIO_OP_WRITE | MDIO_MODE_EXT | Value);
}

static
VOID
AlcResetPhy813x(
    _In_ PSIMPLENIC Nic)
{
    USHORT Id = Nic->DeviceId;

    NicWrite16(Nic, ALC_GPHY_CFG, GPHY_CFG_SEL_ANA_RESET);
    NicRead16(Nic, ALC_GPHY_CFG);
    NicStall(10000);
    NicWrite16(Nic, ALC_GPHY_CFG, GPHY_CFG_EXT_RESET | GPHY_CFG_SEL_ANA_RESET);
    NicRead16(Nic, ALC_GPHY_CFG);
    NicStall(10000);

    if (Id == DEVICEID_ATHEROS_AR8152_B)
        AlcWriteDebug(Nic, 0x000A, AlcReadDebug(Nic, 0x000A) & 0xDFFF);
    if (Id == DEVICEID_ATHEROS_AR8151 || Id == DEVICEID_ATHEROS_AR8151_V2 ||
        Id == DEVICEID_ATHEROS_AR8152_B || Id == DEVICEID_ATHEROS_AR8152_B2)
    {
        AlcWriteDebug(Nic, 0x003B, AlcReadDebug(Nic, 0x003B) & 0xFFF7);
        NicStall(20000);
    }
    if (Id == DEVICEID_ATHEROS_AR8151)
        AlcWriteDebug(Nic, 0x0029, 0x929D);
    if (Id == DEVICEID_ATHEROS_AR8131 || Id == DEVICEID_ATHEROS_AR8132 ||
        Id == DEVICEID_ATHEROS_AR8151_V2 || Id == DEVICEID_ATHEROS_AR8152_B2)
    {
        AlcWriteDebug(Nic, 0x0029, 0xB6DD);
    }

    AlcWriteDebug(Nic, MII_ANA_CFG18,
                  ANA_LOOP_SEL_10BT | ANA_EN_MASK_TB | ANA_EN_10BT_IDLE |
                  ((1 << ANA_INTERVAL_SEL_TIMER_SHIFT) & ANA_INTERVAL_SEL_TIMER_MASK));
    AlcWriteDebug(Nic, MII_ANA_CFG5,
                  ((2 << ANA_SERDES_CDR_BW_SHIFT) & ANA_SERDES_CDR_BW_MASK) |
                  ANA_SERDES_EN_DEEM | ANA_SERDES_SEL_HSP | ANA_SERDES_EN_PLL | ANA_SERDES_EN_LCKDT);
    AlcWriteDebug(Nic, MII_ANA_CFG54,
                  ((44 << ANA_LONG_CABLE_TH_100_SHIFT) & ANA_LONG_CABLE_TH_100_MASK) |
                  ((33 << ANA_SHORT_CABLE_TH_100_SHIFT) & ANA_SHORT_CABLE_TH_100_SHIFT) |
                  ANA_BP_BAD_LINK_ACCUM | ANA_BP_SMALL_BW);
    AlcWriteDebug(Nic, MII_ANA_CFG4,
                  ((11 << ANA_IECHO_ADJ_3_SHIFT) & ANA_IECHO_ADJ_3_MASK) |
                  ((11 << ANA_IECHO_ADJ_2_SHIFT) & ANA_IECHO_ADJ_2_MASK) |
                  ((8 << ANA_IECHO_ADJ_1_SHIFT) & ANA_IECHO_ADJ_1_MASK) |
                  ((8 << ANA_IECHO_ADJ_0_SHIFT) & ANA_IECHO_ADJ_0_MASK));
    AlcWriteDebug(Nic, MII_ANA_CFG0,
                  ((7 & ANA_MANUL_SWICH_ON_SHIFT) & ANA_MANUL_SWICH_ON_MASK) |
                  ANA_RESTART_CAL | ANA_MAN_ENABLE | ANA_SEL_HSP | ANA_EN_HB | ANA_OEN_125M);
    NicStall(1000);

    /* No hibernation */
    AlcWriteDebug(Nic, 0x0029, AlcReadDebug(Nic, 0x0029) & ~0x8000);
    AlcWriteDebug(Nic, 0x000B, AlcReadDebug(Nic, 0x000B) & ~0x8000);
}

static
VOID
AlcResetPhy816x(
    _In_ PSIMPLENIC Nic)
{
    ULONG Value;

    Value = NicRead32(Nic, ALC_GPHY_CFG);
    Value &= ~(GPHY_CFG_EXT_RESET | GPHY_CFG_LED_MODE | GPHY_CFG_GATE_25M_ENB | GPHY_CFG_PHY_IDDQ |
               GPHY_CFG_PHY_PLL_ON | GPHY_CFG_PWDOWN_HW | GPHY_CFG_100AB_ENB |
               GPHY_CFG_HIB_PULSE | GPHY_CFG_HIB_EN);
    Value |= GPHY_CFG_SEL_ANA_RESET;
    NicWrite32(Nic, ALC_GPHY_CFG, Value);
    NicStall(10);
    NicWrite32(Nic, ALC_GPHY_CFG, Value | GPHY_CFG_EXT_RESET);
    NicStall(800);

    AlcWriteDebug(Nic, MII_DBG_LEGCYPS, DBG_LEGCYPS_DEFAULT & ~DBG_LEGCYPS_ENB);
    AlcWriteDebug(Nic, MII_DBG_HIBNEG, DBG_HIBNEG_DEFAULT & ~(DBG_HIBNEG_PSHIB_EN | DBG_HIBNEG_HIB_PULSE));
    AlcWriteDebug(Nic, MII_DBG_GREENCFG, DBG_GREENCFG_DEFAULT);

    AlcModify(Nic, ALC_LPI_CTL, LPI_CTL_ENB, 0);
    AlcWriteExtended(Nic, MII_EXT_ANEG, MII_EXT_ANEG_LOCAL_EEEADV, 0);

    AlcWriteDebug(Nic, MII_DBG_TST10BTCFG, DBG_TST10BTCFG_DEFAULT);
    AlcWriteDebug(Nic, MII_DBG_SRDSYSMOD, DBG_SRDSYSMOD_DEFAULT);
    AlcWriteDebug(Nic, MII_DBG_TST100BTCFG, DBG_TST100BTCFG_DEFAULT);
    AlcWriteDebug(Nic, MII_DBG_ANACTL, DBG_ANACTL_DEFAULT);
    AlcWriteDebug(Nic, MII_DBG_GREENCFG2, AlcReadDebug(Nic, MII_DBG_GREENCFG2) & ~DBG_GREENCFG2_GATE_DFSE_EN);

    AlcWriteExtended(Nic, MII_EXT_ANEG, MII_EXT_ANEG_NLP78, ANEG_NLP78_120M_DEFAULT);
    AlcWriteExtended(Nic, MII_EXT_ANEG, MII_EXT_ANEG_S3DIG10, ANEG_S3DIG10_DEFAULT);

    if (Nic->Flags & ALC_FLAG_LINK_WAR)
    {
        AlcWriteExtended(Nic, MII_EXT_PCS, MII_EXT_CLDCTL3,
                         AlcReadExtended(Nic, MII_EXT_PCS, MII_EXT_CLDCTL3) | EXT_CLDCTL3_BP_CABLE1TH_DET_GT);
        AlcWriteDebug(Nic, MII_DBG_GREENCFG2, AlcReadDebug(Nic, MII_DBG_GREENCFG2) | DBG_GREENCFG2_BP_GREEN);
        AlcWriteExtended(Nic, MII_EXT_PCS, MII_EXT_CLDCTL5,
                         AlcReadExtended(Nic, MII_EXT_PCS, MII_EXT_CLDCTL5) | EXT_CLDCTL5_BP_VD_HLFBIAS);
    }
}

/* The link power states of PCI Express stay off: they only save power and trouble many boards */
static
VOID
AlcDisableAspm(
    _In_ PSIMPLENIC Nic)
{
    ULONG Value = NicRead32(Nic, ALC_PM_CFG);

    if (!(Nic->Flags & ALC_FLAG_816X))
    {
        Value &= ~(PM_CFG_L1_ENTRY_TIMER_MASK | PM_CFG_CLK_SWH_L1 | PM_CFG_ASPM_L0S_ENB |
                   PM_CFG_ASPM_L1_ENB | PM_CFG_MAC_ASPM_CHK | PM_CFG_SERDES_PD_EX_L1);
        Value |= PM_CFG_SERDES_BUDS_RX_L1_ENB | PM_CFG_SERDES_PLL_L1_ENB | PM_CFG_SERDES_L1_ENB;
        NicWrite32(Nic, ALC_PM_CFG, Value);
        return;
    }

    Value &= ~(PM_CFG_L1_ENTRY_TIMER_816X_MASK | PM_CFG_PM_REQ_TIMER_MASK | PM_CFG_LCKDET_TIMER_MASK);
    Value |= PM_CFG_L1_ENTRY_TIMER_816X_DEFAULT | PM_CFG_PM_REQ_TIMER_816X_DEFAULT | PM_CFG_LCKDET_TIMER_DEFAULT;
    Value |= PM_CFG_SERDES_PD_EX_L1 | PM_CFG_CLK_SWH_L1 | PM_CFG_PCIE_RECV;
    Value &= ~(PM_CFG_RX_L1_AFTER_L0S | PM_CFG_TX_L1_AFTER_L0S | PM_CFG_ASPM_L1_ENB | PM_CFG_ASPM_L0S_ENB |
               PM_CFG_SERDES_L1_ENB | PM_CFG_SERDES_PLL_L1_ENB | PM_CFG_SERDES_BUDS_RX_L1_ENB |
               PM_CFG_SA_DLY_ENB | PM_CFG_MAC_ASPM_CHK | PM_CFG_HOTRST);
    if (AlcEarlyRevision(Nic))
        Value |= PM_CFG_SERDES_L1_ENB | PM_CFG_SERDES_PLL_L1_ENB;
    NicWrite32(Nic, ALC_PM_CFG, Value);
}

static
VOID
AlcInitializeBus(
    _In_ PSIMPLENIC Nic)
{
    ULONG Set;

    AlcModify(Nic, ALC_PEX_UNC_ERR_SEV, PEX_UNC_ERR_SEV_DLP | PEX_UNC_ERR_SEV_FCP, 0);
    if (Nic->Flags & ALC_FLAG_816X)
    {
        AlcModify(Nic, ALC_PDLL_TRNS1, PDLL_TRNS1_D3PLLOFF_ENB, 0);
        Set = AlcEarlyRevision(Nic) ? MASTER_WAKEN_25M | MASTER_CLK_SEL_DIS : MASTER_WAKEN_25M;
        AlcModify(Nic, ALC_MASTER_CFG, MASTER_CLK_SEL_DIS, Set);
    }
    else
    {
        AlcModify(Nic, ALC_LTSSM_ID_CFG, LTSSM_ID_WRO_ENB, 0);
        AlcModify(Nic, ALC_PCIE_PHYMISC, 0, PCIE_PHYMISC_FORCE_RCV_DET);
        if (Nic->DeviceId == DEVICEID_ATHEROS_AR8152_B && Nic->Revision == ATHEROS_AR8152_B_V10)
        {
            AlcModify(Nic, ALC_PCIE_PHYMISC2, PCIE_PHYMISC2_SERDES_CDR_MASK | PCIE_PHYMISC2_SERDES_TH_MASK,
                      (3 << PCIE_PHYMISC2_SERDES_CDR_SHIFT) | (3 << PCIE_PHYMISC2_SERDES_TH_SHIFT));
        }
    }
    AlcDisableAspm(Nic);
}

static
VOID
AlcStopMac(
    _In_ PSIMPLENIC Nic)
{
    ULONG i;

    AlcModify(Nic, ALC_RXQ_CFG, (Nic->Flags & ALC_FLAG_816X) ? RXQ_CFG_QUEUE0_ENB : RXQ_CFG_ENB, 0);
    AlcModify(Nic, ALC_TXQ_CFG, TXQ_CFG_ENB, 0);
    NicStall(40);
    AlcModify(Nic, ALC_MAC_CFG, MAC_CFG_TX_ENB | MAC_CFG_RX_ENB, 0);
    for (i = 0; i < ALC_POLL_COUNT; i++)
    {
        if (!(NicRead32(Nic, ALC_IDLE_STATUS) &
              (IDLE_STATUS_RXMAC | IDLE_STATUS_TXMAC | IDLE_STATUS_RXQ | IDLE_STATUS_TXQ)))
        {
            break;
        }
        NicStall(10);
    }
}

static
BOOLEAN
AlcReset(
    _In_ PSIMPLENIC Nic)
{
    ULONG Value, i;

    if (Nic->Flags & ALC_FLAG_816X)
        NicWrite32(Nic, ALC_MBOX_RD0_PROD_IDX, 1);

    AlcModify(Nic, ALC_MASTER_CFG, 0, MASTER_OOB_DIS_OFF | MASTER_RESET);
    if (Nic->Flags & ALC_FLAG_816X)
    {
        for (i = 0; i < ALC_POLL_COUNT; i++)
        {
            NicStall(10);
            if (!NicRead32(Nic, ALC_MBOX_RD0_PROD_IDX))
                break;
        }
    }
    for (i = 0; i < ALC_POLL_COUNT; i++)
    {
        NicStall(10);
        Value = NicRead32(Nic, ALC_MASTER_CFG);
        if (Value == 0xFFFFFFFF)
            return FALSE;
        if (!(Value & MASTER_RESET))
            break;
    }
    if (i == ALC_POLL_COUNT)
        return FALSE;
    for (i = 0; i < ALC_POLL_COUNT; i++)
    {
        if (!(NicRead32(Nic, ALC_IDLE_STATUS) &
              (IDLE_STATUS_RXMAC | IDLE_STATUS_TXMAC | IDLE_STATUS_RXQ | IDLE_STATUS_TXQ)))
        {
            break;
        }
        NicStall(10);
    }

    if (Nic->Flags & ALC_FLAG_816X)
    {
        if (AlcEarlyRevision(Nic))
            AlcModify(Nic, ALC_MASTER_CFG, 0, MASTER_CLK_SEL_DIS);

        AlcModify(Nic, ALC_MISC3, MISC3_25M_BY_SW, MISC3_25M_NOTO_INTNL);
        Value = NicRead32(Nic, ALC_MISC);
        if (AR816X_REV(Nic->Revision) >= AR816X_REV_B0)
        {
            Value &= ~(MISC_PSW_OCP_MASK | MISC_INTNLOSC_OPEN);
            Value |= MISC_PSW_OCP_DEFAULT << MISC_PSW_OCP_SHIFT;
            NicWrite32(Nic, ALC_MISC, Value);
            NicWrite32(Nic, ALC_MISC, Value | MISC_INTNLOSC_OPEN);
            Value = NicRead32(Nic, ALC_MISC2) & ~MISC2_CALB_START;
            NicWrite32(Nic, ALC_MISC2, Value);
            NicWrite32(Nic, ALC_MISC2, Value | MISC2_CALB_START);
        }
        else
        {
            Value &= ~(MISC_INTNLOSC_OPEN | MISC_ISO_ENB);
            NicWrite32(Nic, ALC_MISC, Value | MISC_INTNLOSC_OPEN);
            NicWrite32(Nic, ALC_MISC, Value);
        }
        NicStall(20);
        AlcModify(Nic, ALC_MISC3, MISC3_25M_BY_SW, MISC3_25M_NOTO_INTNL);
        AlcModify(Nic, ALC_MISC,
                  MISC_INTNLOSC_OPEN | (AR816X_REV(Nic->Revision) <= AR816X_REV_A1 ? MISC_ISO_ENB : 0), 0);
        NicStall(20);
    }

    if ((Nic->Flags & ALC_FLAG_816X) || Nic->DeviceId == DEVICEID_ATHEROS_AR8152_B ||
        Nic->DeviceId == DEVICEID_ATHEROS_AR8151_V2)
    {
        AlcModify(Nic, ALC_SERDES_LOCK, 0, SERDES_MAC_CLK_SLOWDOWN | SERDES_PHY_CLK_SLOWDOWN);
    }
    return TRUE;
}

static
VOID
AlcReadAddress(
    _In_ PSIMPLENIC Nic,
    _Out_writes_(MAC_ADDRESS_SIZE) PUCHAR Address)
{
    ULONG Low = NicRead32(Nic, ALC_PAR0), High = NicRead32(Nic, ALC_PAR1);

    Address[0] = (UCHAR)(High >> 8);
    Address[1] = (UCHAR)High;
    Address[2] = (UCHAR)(Low >> 24);
    Address[3] = (UCHAR)(Low >> 16);
    Address[4] = (UCHAR)(Low >> 8);
    Address[5] = (UCHAR)Low;
}

static
VOID
AlcReload(
    _In_ PSIMPLENIC Nic,
    _In_ ULONG Register,
    _In_ ULONG Busy,
    _In_ ULONG Start)
{
    ULONG i;

    for (i = 0; i < 100 && (NicRead32(Nic, Register) & (Busy | Start)); i++)
        NicStall(1000);
    if (i == 100)
        return;

    AlcModify(Nic, Register, 0, Start);
    for (i = 0; i < 100; i++)
    {
        NicStall(1000);
        if (!(NicRead32(Nic, Register) & Start))
            break;
    }
}

static
BOOLEAN
AlcGetAddress(
    _In_ PSIMPLENIC Nic,
    _Out_writes_(MAC_ADDRESS_SIZE) PUCHAR Address)
{
    AlcReadAddress(Nic, Address);
    if (SimpleNicValidAddress(Address))
        return TRUE;

    if (!(Nic->Flags & ALC_FLAG_816X))
        return FALSE;

    AlcReload(Nic, ALC_SLD, SLD_PROGRESS, SLD_START);
    AlcReadAddress(Nic, Address);
    if (SimpleNicValidAddress(Address))
        return TRUE;

    if (NicRead32(Nic, ALC_EEPROM_LD) & (EEPROM_LD_EEPROM_EXIST | EEPROM_LD_FLASH_EXIST))
        AlcReload(Nic, ALC_EEPROM_LD, EEPROM_LD_PROGRESS, EEPROM_LD_START);
    AlcReadAddress(Nic, Address);
    return SimpleNicValidAddress(Address);
}

static
VOID
AlcReadBurst(
    _In_ PSIMPLENIC Nic)
{
    USHORT Control;
    UCHAR Pointer, Capability[2];
    ULONG i;

    Nic->ALC_READ_BURST = 0;
    SimpleNicReadConfig(Nic, FIELD_OFFSET(PCI_COMMON_HEADER, u.type0.CapabilitiesPtr), &Pointer, sizeof(Pointer));
    for (i = 0; i < 48 && Pointer >= PCI_COMMON_HDR_LENGTH && Pointer != 0xFF; i++)
    {
        SimpleNicReadConfig(Nic, Pointer, Capability, sizeof(Capability));
        if (Capability[0] == PCI_CAPABILITY_ID_PCI_EXPRESS)
        {
            SimpleNicReadConfig(Nic, Pointer + 8, &Control, sizeof(Control));
            Nic->ALC_READ_BURST = min((Control >> 12) & 7, 3);
            return;
        }
        Pointer = Capability[1] & ~3;
    }
}

static
VOID
AlcSetupRings(
    _In_ PSIMPLENIC Nic)
{
    volatile struct rx_desc *Rx = ALC_RX_RING(Nic);
    ULONG i;

    for (i = 0; i < SIMPLENIC_RX_COUNT; i++)
        Rx[i].addr = SimpleNicRxPhysical(Nic, i);
    KeMemoryBarrier();

    NicWrite32(Nic, ALC_TX_BASE_ADDR_HI, (ULONG)(Nic->RingPhysical >> 32));
    NicWrite32(Nic, ALC_TDL_HEAD_ADDR_LO, (ULONG)Nic->RingPhysical + ALC_TX_OFFSET);
    NicWrite32(Nic, ALC_TDH_HEAD_ADDR_LO, 0);
    NicWrite32(Nic, ALC_TD_RING_CNT, SIMPLENIC_TX_COUNT);
    NicWrite32(Nic, ALC_RX_BASE_ADDR_HI, (ULONG)(Nic->RingPhysical >> 32));
    NicWrite32(Nic, ALC_RD0_HEAD_ADDR_LO, (ULONG)Nic->RingPhysical + ALC_RX_OFFSET);
    NicWrite32(Nic, ALC_RD_RING_CNT, SIMPLENIC_RX_COUNT);
    NicWrite32(Nic, ALC_RX_BUF_SIZE, RX_BUF_SIZE_MAX);
    NicWrite32(Nic, ALC_RRD0_HEAD_ADDR_LO, (ULONG)Nic->RingPhysical + ALC_RR_OFFSET);
    NicWrite32(Nic, ALC_RRD_RING_CNT, SIMPLENIC_RX_COUNT);
    if (!(Nic->Flags & ALC_FLAG_816X))
    {
        NicWrite32(Nic, ALC_RD1_HEAD_ADDR_LO, 0);
        NicWrite32(Nic, ALC_RD2_HEAD_ADDR_LO, 0);
        NicWrite32(Nic, ALC_RD3_HEAD_ADDR_LO, 0);
        NicWrite32(Nic, ALC_RRD1_HEAD_ADDR_LO, 0);
        NicWrite32(Nic, ALC_RRD2_HEAD_ADDR_LO, 0);
        NicWrite32(Nic, ALC_RRD3_HEAD_ADDR_LO, 0);
    }
    NicWrite32(Nic, ALC_CMB_BASE_ADDR_LO, 0);
    NicWrite32(Nic, ALC_SMB_BASE_ADDR_HI, 0);
    NicWrite32(Nic, ALC_SMB_BASE_ADDR_LO, 0);

    if (Nic->DeviceId == DEVICEID_ATHEROS_AR8152_B)
    {
        NicWrite32(Nic, ALC_SRAM_RX_FIFO_LEN, 0x000002A0);
        NicWrite32(Nic, ALC_SRAM_TX_FIFO_LEN, 0x00000100);
        NicWrite32(Nic, ALC_SRAM_RX_FIFO_ADDR, 0x029F0000);
        NicWrite32(Nic, ALC_SRAM_RD0_ADDR, 0x02BF02A0);
        NicWrite32(Nic, ALC_SRAM_TX_FIFO_ADDR, 0x03BF02C0);
        NicWrite32(Nic, ALC_SRAM_TD_ADDR, 0x03DF03C0);
        NicWrite32(Nic, ALC_TXF_WATER_MARK, 0);
        NicWrite32(Nic, ALC_RD_DMA_CFG, 0);
    }
    NicWrite32(Nic, ALC_DMA_BLOCK, DMA_BLOCK_LOAD);
}

static
VOID
AlcConfigureMac(
    _In_ PSIMPLENIC Nic)
{
    static const USHORT BurstSizes[] = { 128, 256, 512, 1024 };
    const BOOLEAN Is816x = (Nic->Flags & ALC_FLAG_816X) != 0;
    ULONG Value;

    /* No interrupts: the caller polls */
    NicWrite32(Nic, ALC_IM_TIMER, 0);
    AlcModify(Nic, ALC_MASTER_CFG, MASTER_IM_RX_TIMER_ENB | MASTER_IM_TX_TIMER_ENB, MASTER_SA_TIMER_ENB);
    NicWrite32(Nic, ALC_INTR_RETRIG_TIMER, 0);
    if (Is816x)
        NicWrite32(Nic, ALC_CMB_TD_THRESH, SIMPLENIC_TX_COUNT / 3);
    NicWrite32(Nic, ALC_CMB_TX_TIMER, 0);
    NicWrite32(Nic, ALC_SMB_STAT_TIMER, 0);

    /* One frame always fits one buffer */
    NicWrite32(Nic, ALC_FRAME_SIZE, SIMPLENIC_MAX_FRAME + 4 + SIMPLENIC_CRC_SIZE);
    if (!Is816x)
    {
        NicWrite32(Nic, ALC_HDS_CFG, 0);
        NicWrite32(Nic, ALC_IPG_IFG_CFG,
                   (IPG_IFG_IPGT_DEFAULT << IPG_IFG_IPGT_SHIFT) | (IPG_IFG_MIFG_DEFAULT << IPG_IFG_MIFG_SHIFT) |
                   (IPG_IFG_IPG1_DEFAULT << IPG_IFG_IPG1_SHIFT) | (IPG_IFG_IPG2_DEFAULT << IPG_IFG_IPG2_SHIFT));
        NicWrite32(Nic, ALC_HDPX_CFG,
                   ((HDPX_CFG_LCOL_DEFAULT << HDPX_CFG_LCOL_SHIFT) & HDPX_CFG_LCOL_MASK) |
                   ((HDPX_CFG_RETRY_DEFAULT << HDPX_CFG_RETRY_SHIFT) & HDPX_CFG_RETRY_MASK) |
                   HDPX_CFG_EXC_DEF_EN |
                   ((HDPX_CFG_ABEBT_DEFAULT << HDPX_CFG_ABEBT_SHIFT) & HDPX_CFG_ABEBT_MASK) |
                   ((HDPX_CFG_JAMIPG_DEFAULT << HDPX_CFG_JAMIPG_SHIFT) & HDPX_CFG_JAMIPG_MASK));
    }

    Value = (RX_BUF_SIZE_MAX >> TSO_OFFLOAD_THRESH_UNIT_SHIFT) & TSO_OFFLOAD_THRESH_MASK;
    if (Is816x)
        Value |= TSO_OFFLOAD_ERRLGPKT_DROP_ENB;
    NicWrite32(Nic, ALC_TSO_OFFLOAD_THRESH, Value);

    Value = ((ULONG)BurstSizes[Nic->ALC_READ_BURST] << TXQ_CFG_TX_FIFO_BURST_SHIFT) & TXQ_CFG_TX_FIFO_BURST_MASK;
    if (Nic->Flags & ALC_FLAG_HALF_BURST)
        Value >>= 1;
    Value |= (TXQ_CFG_TD_BURST_DEFAULT << TXQ_CFG_TD_BURST_SHIFT) & TXQ_CFG_TD_BURST_MASK;
    Value |= TXQ_CFG_IP_OPTION_ENB | TXQ_CFG_8023_ENB | TXQ_CFG_ENHANCED_MODE;
    NicWrite32(Nic, ALC_TXQ_CFG, Value);
    if (Is816x)
    {
        NicWrite32(Nic, ALC_HQTD_CFG,
                   (TXQ_CFG_TD_BURST_DEFAULT << HQTD_CFG_Q1_BURST_SHIFT) |
                   (TXQ_CFG_TD_BURST_DEFAULT << HQTD_CFG_Q2_BURST_SHIFT) |
                   (TXQ_CFG_TD_BURST_DEFAULT << HQTD_CFG_Q3_BURST_SHIFT) | HQTD_CFG_BURST_ENB);
        NicWrite32(Nic, ALC_WRR,
                   WRR_PRI_RESTRICT_NONE | (WRR_PRI_DEFAULT << WRR_PRI0_SHIFT) |
                   (WRR_PRI_DEFAULT << WRR_PRI1_SHIFT) | (WRR_PRI_DEFAULT << WRR_PRI2_SHIFT) |
                   (WRR_PRI_DEFAULT << WRR_PRI3_SHIFT));

        Value = (NicRead32(Nic, ALC_SRAM_RX_FIFO_LEN) & SRAM_RX_FIFO_LEN_MASK) * 8;
        if (Value > 8 * 1024)
            Value -= RX_FIFO_PAUSE_816X_RSVD;
        else if (Value > RX_BUF_SIZE_MAX)
            Value -= RX_BUF_SIZE_MAX;
        Value /= 8;
        NicWrite32(Nic, ALC_RX_FIFO_PAUSE_THRESH,
                   ((Value << RX_FIFO_PAUSE_THRESH_LO_SHIFT) & RX_FIFO_PAUSE_THRESH_LO_MASK) |
                   (((RX_FIFO_PAUSE_816X_RSVD / 8) << RX_FIFO_PAUSE_THRESH_HI_SHIFT) &
                    RX_FIFO_PAUSE_THRESH_HI_MASK));
    }
    else
    {
        NicWrite32(Nic, ALC_RX_RD_FREE_THRESH,
                   ((RX_RD_FREE_THRESH_HI_DEFAULT << RX_RD_FREE_THRESH_HI_SHIFT) & RX_RD_FREE_THRESH_HI_MASK) |
                   ((RX_RD_FREE_THRESH_LO_DEFAULT << RX_RD_FREE_THRESH_LO_SHIFT) & RX_RD_FREE_THRESH_LO_MASK));
        if (Nic->DeviceId == DEVICEID_ATHEROS_AR8131 || Nic->DeviceId == DEVICEID_ATHEROS_AR8132)
        {
            Value = NicRead32(Nic, ALC_SRAM_RX_FIFO_LEN);
            NicWrite32(Nic, ALC_RX_FIFO_PAUSE_THRESH,
                       ((((Value * 3) / 10) << RX_FIFO_PAUSE_THRESH_LO_SHIFT) & RX_FIFO_PAUSE_THRESH_LO_MASK) |
                       ((((Value * 8) / 10) << RX_FIFO_PAUSE_THRESH_HI_SHIFT) & RX_FIFO_PAUSE_THRESH_HI_MASK));
        }
        NicWrite32(Nic, ALC_RSS_IDT_TABLE0, 0);
        NicWrite32(Nic, ALC_RSS_CPU, 0);
    }

    Value = ((RXQ_CFG_RD_BURST_DEFAULT << RXQ_CFG_RD_BURST_SHIFT) & RXQ_CFG_RD_BURST_MASK) | RXQ_CFG_RSS_MODE_DIS;
    if (Is816x)
    {
        Value |= (RXQ_CFG_816X_IDT_TBL_SIZE_DEFAULT << RXQ_CFG_816X_IDT_TBL_SIZE_SHIFT) &
                 RXQ_CFG_816X_IDT_TBL_SIZE_MASK;
    }
    if (!(Nic->Flags & ALC_FLAG_FASTETHER) && Nic->DeviceId != DEVICEID_ATHEROS_AR8151_V2)
        Value |= RXQ_CFG_ASPM_THROUGHPUT_LIMIT_100M;
    NicWrite32(Nic, ALC_RXQ_CFG, Value);

    /* Larger write bursts make some of these controllers fail */
    Value = DMA_CFG_OUT_ORDER | DMA_CFG_RD_REQ_PRI | DMA_CFG_RCB_64 | DMA_CFG_SMB_DIS;
    Value |= (Nic->ALC_READ_BURST & DMA_CFG_RD_BURST_MASK) << DMA_CFG_RD_BURST_SHIFT;
    Value |= (DMA_CFG_RD_DELAY_CNT_DEFAULT << DMA_CFG_RD_DELAY_CNT_SHIFT) & DMA_CFG_RD_DELAY_CNT_MASK;
    Value |= (DMA_CFG_WR_DELAY_CNT_DEFAULT << DMA_CFG_WR_DELAY_CNT_SHIFT) & DMA_CFG_WR_DELAY_CNT_MASK;
    if (Is816x)
        Value |= AR816X_REV(Nic->Revision) <= AR816X_REV_A1 ? DMA_CFG_RD_CHNL_SEL_2 : DMA_CFG_RD_CHNL_SEL_4;
    NicWrite32(Nic, ALC_DMA_CFG, Value);

    Value = MAC_CFG_TX_CRC_ENB | MAC_CFG_TX_AUTO_PAD | MAC_CFG_FULL_DUPLEX | MAC_CFG_BCAST |
            ((MAC_CFG_PREAMBLE_DEFAULT << MAC_CFG_PREAMBLE_SHIFT) & MAC_CFG_PREAMBLE_MASK);
    if (Nic->Flags & ALC_FLAG_SPEED_SW)
        Value |= MAC_CFG_HASH_ALG_CRC32 | MAC_CFG_SPEED_MODE_SW;
    Value |= (Nic->Flags & ALC_FLAG_FASTETHER) ? MAC_CFG_SPEED_10_100 : MAC_CFG_SPEED_1000;
    if (BasicNicMulticast)
        Value |= MAC_CFG_ALLMULTI;
    NicWrite32(Nic, ALC_MAC_CFG, Value);
    NicWrite32(Nic, ALC_MAR0, BasicNicMulticast ? 0xFFFFFFFF : 0);
    NicWrite32(Nic, ALC_MAR1, BasicNicMulticast ? 0xFFFFFFFF : 0);

    NicWrite32(Nic, ALC_INTR_MASK, 0);
    NicWrite32(Nic, ALC_INTR_STATUS, 0xFFFFFFFF);
    NicWrite32(Nic, ALC_INTR_STATUS, 0);
}

static
NTSTATUS
AlcStart(
    _Inout_ PSIMPLENIC Nic,
    _Out_writes_(MAC_ADDRESS_SIZE) PUCHAR Address)
{
    switch (Nic->DeviceId)
    {
        case DEVICEID_ATHEROS_E2200:
        case DEVICEID_ATHEROS_E2400:
        case DEVICEID_ATHEROS_E2500:
        case DEVICEID_ATHEROS_AR8161:
            Nic->Flags = ALC_FLAG_816X | ALC_FLAG_SPEED_SW;
            if (Nic->SubVendorId == VENDORID_ATHEROS && Nic->SubDeviceId == 0x0091 && Nic->Revision == 0)
                Nic->Flags |= ALC_FLAG_LINK_WAR;
            break;
        case DEVICEID_ATHEROS_AR8171:
            Nic->Flags = ALC_FLAG_816X | ALC_FLAG_SPEED_SW;
            break;
        case DEVICEID_ATHEROS_AR8162:
        case DEVICEID_ATHEROS_AR8172:
            Nic->Flags = ALC_FLAG_816X | ALC_FLAG_SPEED_SW | ALC_FLAG_FASTETHER;
            break;
        case DEVICEID_ATHEROS_AR8152_B:
            Nic->Flags = ALC_FLAG_FASTETHER | ALC_FLAG_HALF_BURST;
            break;
        case DEVICEID_ATHEROS_AR8152_B2:
            Nic->Flags = ALC_FLAG_FASTETHER | ALC_FLAG_HALF_BURST | ALC_FLAG_SPEED_SW;
            break;
        case DEVICEID_ATHEROS_AR8132:
            Nic->Flags = ALC_FLAG_FASTETHER;
            break;
        case DEVICEID_ATHEROS_AR8151:
        case DEVICEID_ATHEROS_AR8151_V2:
            Nic->Flags = ALC_FLAG_SPEED_SW;
            break;
        default:
            Nic->Flags = 0;
            break;
    }

    if (NicRead32(Nic, ALC_MASTER_CFG) == 0xFFFFFFFF)
        return STATUS_NO_SUCH_DEVICE;

    AlcReadBurst(Nic);
    AlcInitializeBus(Nic);
    if (Nic->Flags & ALC_FLAG_816X)
        AlcResetPhy816x(Nic);
    else
        AlcResetPhy813x(Nic);

    NicWrite32(Nic, ALC_INTR_MASK, 0);
    AlcStopMac(Nic);
    if (!AlcReset(Nic))
        return STATUS_IO_TIMEOUT;
    if (!AlcGetAddress(Nic, Address))
        return STATUS_DEVICE_DATA_ERROR;

    if (Nic->Flags & ALC_FLAG_816X)
    {
        NicWrite32(Nic, ALC_CLK_GATING_CFG,
                   CLK_GATING_DMAW_ENB | CLK_GATING_DMAR_ENB | CLK_GATING_TXQ_ENB |
                   CLK_GATING_RXQ_ENB | CLK_GATING_TXMAC_ENB | CLK_GATING_RXMAC_ENB);
        if (AR816X_REV(Nic->Revision) >= AR816X_REV_B0)
            NicWrite32(Nic, ALC_IDLE_DECISN_TIMER, IDLE_DECISN_TIMER_DEFAULT_1MS);
    }
    else
    {
        NicWrite32(Nic, ALC_CLK_GATING_CFG, 0);
    }
    NicWrite32(Nic, ALC_PAR0, ((ULONG)Address[2] << 24) | (Address[3] << 16) | (Address[4] << 8) | Address[5]);
    NicWrite32(Nic, ALC_PAR1, (Address[0] << 8) | Address[1]);
    NicRead32(Nic, ALC_WOL_CFG);
    NicWrite32(Nic, ALC_WOL_CFG, 0);

    AlcSetupRings(Nic);
    AlcConfigureMac(Nic);

    /* Advertise what the adapter can do; the PHY of the AR8132 offers a speed that never works */
    AlcWritePhy(Nic, 4, 0x01E1);
    AlcWritePhy(Nic, 9, (Nic->Flags & ALC_FLAG_FASTETHER) ? 0 : 0x0200);
    AlcWritePhy(Nic, 0, 0x9200);
    return STATUS_SUCCESS;
}

static
VOID
AlcStop(
    _Inout_ PSIMPLENIC Nic)
{
    NicWrite32(Nic, ALC_INTR_MASK, 0);
    AlcStopMac(Nic);
    AlcReset(Nic);
}

static
VOID
AlcUpdateLink(
    _Inout_ PSIMPLENIC Nic)
{
    ULONG Link = 0, Value;
    USHORT Status;

    AlcReadPhy(Nic, MII_BMSR);
    if (AlcReadPhy(Nic, MII_BMSR) & MII_BMSR_LINK)
    {
        Status = AlcReadPhy(Nic, ALC_SSR);
        if (Status & ALC_SSR_RESOLVED)
            Link = 1 | (Status & (ALC_SSR_SPEED_MASK | ALC_SSR_DUPLEX));
    }
    if (Link == Nic->ALC_LINK)
        return;

    AlcStopMac(Nic);
    if (Link)
    {
        AlcModify(Nic, ALC_RXQ_CFG, 0, RXQ_CFG_QUEUE0_ENB);
        AlcModify(Nic, ALC_TXQ_CFG, 0, TXQ_CFG_ENB);

        Value = (Link & ALC_SSR_SPEED_MASK) == ALC_SSR_1000 ? MAC_CFG_SPEED_1000 : MAC_CFG_SPEED_10_100;
        if (Link & ALC_SSR_DUPLEX)
            Value |= MAC_CFG_FULL_DUPLEX;
        AlcModify(Nic, ALC_MAC_CFG, MAC_CFG_FULL_DUPLEX | MAC_CFG_TX_FC | MAC_CFG_RX_FC | MAC_CFG_SPEED_MASK, Value);
        AlcModify(Nic, ALC_MAC_CFG, 0, MAC_CFG_TX_ENB | MAC_CFG_RX_ENB);

        if (!Nic->State[2])
        {
            /* All buffers but one belong to the adapter from now on */
            Nic->State[2] = TRUE;
            if (Nic->Flags & ALC_FLAG_816X)
                NicWrite16(Nic, ALC_MBOX_RD0_PROD_IDX, SIMPLENIC_RX_COUNT - 1);
            else
                NicWrite32(Nic, ALC_MBOX_RD0_PROD_IDX, SIMPLENIC_RX_COUNT - 1);
        }
    }
    Nic->ALC_LINK = Link;

    if (!Link)
        SimpleNicSetLink(Nic, 0, FALSE);
    else if ((Link & ALC_SSR_SPEED_MASK) == ALC_SSR_1000)
        SimpleNicSetLink(Nic, 1000, TRUE);
    else
        SimpleNicSetLink(Nic, (Link & ALC_SSR_SPEED_MASK) == ALC_SSR_100 ? 100 : 10, (Link & ALC_SSR_DUPLEX) != 0);
}

static
SIMPLENIC_RECEIVE
AlcReceive(
    _Inout_ PSIMPLENIC Nic,
    _In_ ULONG Index,
    _Out_ PULONG Length)
{
    volatile struct rx_rdesc *Return = &ALC_RR_RING(Nic)[Index];
    ULONG Status = Return->status, Info;

    *Length = 0;
    if (!(Status & RRD_VALID))
        return SimpleNicNoFrame;

    KeMemoryBarrier();
    Info = Return->rdinfo;
    Return->status = 0;
    if ((Status & (RRD_ERR_CRC | RRD_ERR_ALIGN | RRD_ERR_TRUNC | RRD_ERR_RUNT)) ||
        RRD_RD_CNT(Info) != 1 || RRD_RD_IDX(Info) != Index || RRD_BYTES(Status) <= SIMPLENIC_CRC_SIZE)
    {
        return SimpleNicBadFrame;
    }

    *Length = RRD_BYTES(Status) - SIMPLENIC_CRC_SIZE;
    return SimpleNicFrame;
}

static
VOID
AlcRearm(
    _Inout_ PSIMPLENIC Nic,
    _In_ ULONG Index)
{
    KeMemoryBarrier();
    /* The producer index names the last buffer the adapter may use */
    if (Nic->Flags & ALC_FLAG_816X)
        NicWrite16(Nic, ALC_MBOX_RD0_PROD_IDX, (USHORT)Index);
    else
        NicWrite32(Nic, ALC_MBOX_RD0_PROD_IDX, Index);
}

static
BOOLEAN
AlcTransmitBusy(
    _Inout_ PSIMPLENIC Nic,
    _In_ ULONG Index)
{
    ULONG Consumer;

    if (Nic->Flags & ALC_FLAG_816X)
        Consumer = NicRead16(Nic, ALC_MBOX_TD_PRI0_CONS_IDX);
    else
        Consumer = NicRead32(Nic, ALC_MBOX_TD_CONS_IDX) >> MBOX_TD_CONS_LO_IDX_SHIFT;

    /* Busy are the descriptors from the consumer up to the next free one */
    return ((Index - Consumer) & (SIMPLENIC_TX_COUNT - 1)) < ((Nic->State[3] - Consumer) & (SIMPLENIC_TX_COUNT - 1));
}

static
VOID
AlcTransmit(
    _Inout_ PSIMPLENIC Nic,
    _In_ ULONG Index,
    _In_ ULONG Length)
{
    volatile struct tx_desc *Descriptor = &ALC_TX_RING(Nic)[Index];
    ULONG Next = (Index + 1) % SIMPLENIC_TX_COUNT;

    Descriptor->addr = SimpleNicTxPhysical(Nic, Index);
    Descriptor->len = TX_BYTES(Length);
    Descriptor->flags = TD_ETHERNET | TD_EOP;
    KeMemoryBarrier();
    Nic->State[3] = Next;
    if (Nic->Flags & ALC_FLAG_816X)
        NicWrite16(Nic, ALC_MBOX_TD_PRI0_PROD_IDX, (USHORT)Next);
    else
        NicWrite32(Nic, ALC_MBOX_TD_PROD_IDX, Next << MBOX_TD_PROD_LO_IDX_SHIFT);
}

static const SIMPLENIC_OPS AlcOps =
{
    AlcStart,
    AlcStop,
    AlcUpdateLink,
    AlcReceive,
    AlcRearm,
    AlcTransmitBusy,
    AlcTransmit
};

const SIMPLENIC_OPS *
AtherosFindOps(
    _In_ USHORT DeviceId)
{
    switch (DeviceId)
    {
        case DEVICEID_ATHEROS_AR8131:
        case DEVICEID_ATHEROS_AR8132:
        case DEVICEID_ATHEROS_AR8151:
        case DEVICEID_ATHEROS_AR8151_V2:
        case DEVICEID_ATHEROS_AR8152_B:
        case DEVICEID_ATHEROS_AR8152_B2:
        case DEVICEID_ATHEROS_AR8161:
        case DEVICEID_ATHEROS_AR8162:
        case DEVICEID_ATHEROS_AR8171:
        case DEVICEID_ATHEROS_AR8172:
        case DEVICEID_ATHEROS_E2200:
        case DEVICEID_ATHEROS_E2400:
        case DEVICEID_ATHEROS_E2500:
            return &AlcOps;
    }

    return NULL;
}
