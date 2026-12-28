/*-
 * Copyright (c) 2006 Shigeaki Tagashira <shigeaki@se.hiroshima-u.ac.jp>
 * Copyright (c) 2006 Damien Bergamini <damien.bergamini@free.fr>
 * Copyright (c) 2005, 2006 Jonathan Gray <jsg@openbsd.org>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

/*
 * NVIDIA nForce Ethernet, polled. The hardware sequences are those of the
 * OpenBSD and FreeBSD nfe(4) driver.
 * Adaptation for LinOS NT: Copyright 2026 LinOS contributors
 */

#include "simplenic.h"
#include <stdint.h>

#pragma pack(push, 1)
#define __packed
#include "nforcereg.h"
#pragma pack(pop)

#define NFORCE_LARGE        0x01    /* second descriptor format */
#define NFORCE_WIDE         0x02    /* 40 bit addresses */
#define NFORCE_POWER        0x04
#define NFORCE_ADDRESS      0x08    /* the address registers have the usual order */
#define NFORCE_PAUSE        0x10

#define NFORCE_TX_OFFSET    0x2000
#define NFORCE_PHY          State[0]
#define NFORCE_CONTROL      State[1]
#define NFORCE_LINK         State[2]
#define NFORCE_LENGTH       (SIMPLENIC_MAX_FRAME + 50)

C_ASSERT(sizeof(struct nfe_desc32) == 8);
C_ASSERT(sizeof(struct nfe_desc64) == 16);

static const struct
{
    USHORT DeviceId;
    USHORT Flags;
} NforceDevices[] =
{
    { 0x01C3, 0 }, { 0x0066, 0 }, { 0x00D6, 0 },
    { 0x0086, NFORCE_LARGE }, { 0x008C, NFORCE_LARGE }, { 0x00DF, NFORCE_LARGE }, { 0x00E6, NFORCE_LARGE },
    { 0x0056, NFORCE_LARGE | NFORCE_WIDE }, { 0x0057, NFORCE_LARGE | NFORCE_WIDE },
    { 0x0037, NFORCE_LARGE | NFORCE_WIDE }, { 0x0038, NFORCE_LARGE | NFORCE_WIDE },
    { 0x0268, NFORCE_WIDE | NFORCE_POWER }, { 0x0269, NFORCE_WIDE | NFORCE_POWER },
    { 0x0372, NFORCE_LARGE | NFORCE_WIDE | NFORCE_POWER | NFORCE_PAUSE },
    { 0x0373, NFORCE_LARGE | NFORCE_WIDE | NFORCE_POWER | NFORCE_PAUSE },
#define NFORCE_61 (NFORCE_WIDE | NFORCE_POWER | NFORCE_ADDRESS | NFORCE_PAUSE)
    { 0x03E5, NFORCE_61 }, { 0x03E6, NFORCE_61 }, { 0x03EE, NFORCE_61 }, { 0x03EF, NFORCE_61 },
    { 0x0450, NFORCE_61 }, { 0x0451, NFORCE_61 }, { 0x0452, NFORCE_61 }, { 0x0453, NFORCE_61 },
    { 0x054C, NFORCE_61 }, { 0x054D, NFORCE_61 }, { 0x054E, NFORCE_61 }, { 0x054F, NFORCE_61 },
    { 0x07DC, NFORCE_61 }, { 0x07DD, NFORCE_61 }, { 0x07DE, NFORCE_61 }, { 0x07DF, NFORCE_61 },
#define NFORCE_77 (NFORCE_WIDE | NFORCE_POWER | NFORCE_ADDRESS)
    { 0x0760, NFORCE_77 }, { 0x0761, NFORCE_77 }, { 0x0762, NFORCE_77 }, { 0x0763, NFORCE_77 },
    { 0x0AB0, NFORCE_77 }, { 0x0AB1, NFORCE_77 }, { 0x0AB2, NFORCE_77 }, { 0x0AB3, NFORCE_77 },
    { 0x0D7D, NFORCE_77 },
};

static
volatile struct nfe_desc64 *
NforceWide(
    _In_ PSIMPLENIC Nic,
    _In_ ULONG Offset,
    _In_ ULONG Index)
{
    return (volatile struct nfe_desc64 *)(Nic->Ring + Offset) + Index;
}

static
volatile struct nfe_desc32 *
NforceNarrow(
    _In_ PSIMPLENIC Nic,
    _In_ ULONG Offset,
    _In_ ULONG Index)
{
    return (volatile struct nfe_desc32 *)(Nic->Ring + Offset) + Index;
}

static
BOOLEAN
NforcePhy(
    _In_ PSIMPLENIC Nic,
    _In_ ULONG Phy,
    _In_ ULONG Register,
    _In_ BOOLEAN Write,
    _Inout_ PUSHORT Value)
{
    ULONG i;

    NicWrite32(Nic, NFE_PHY_STATUS, 0xF);
    if (NicRead32(Nic, NFE_PHY_CTL) & NFE_PHY_BUSY)
    {
        NicWrite32(Nic, NFE_PHY_CTL, NFE_PHY_BUSY);
        NicStall(100);
    }

    if (Write)
        NicWrite32(Nic, NFE_PHY_DATA, *Value);
    NicWrite32(Nic, NFE_PHY_CTL, (Write ? NFE_PHY_WRITE : 0) | (Phy << NFE_PHYADD_SHIFT) | Register);
    for (i = 0; i < 100; i++)
    {
        NicStall(20);
        if (!(NicRead32(Nic, NFE_PHY_CTL) & NFE_PHY_BUSY))
            break;
    }
    if (i == 100)
        return FALSE;

    if (!Write)
    {
        if (NicRead32(Nic, NFE_PHY_STATUS) & NFE_PHY_ERROR)
            return FALSE;
        *Value = (USHORT)NicRead32(Nic, NFE_PHY_DATA);
    }
    return TRUE;
}

static
USHORT
NforceReadPhy(
    _In_ PSIMPLENIC Nic,
    _In_ ULONG Register)
{
    USHORT Value = 0;

    return NforcePhy(Nic, Nic->NFORCE_PHY, Register, FALSE, &Value) ? Value : 0;
}

static
VOID
NforceWritePhy(
    _In_ PSIMPLENIC Nic,
    _In_ ULONG Register,
    _In_ USHORT Value)
{
    NforcePhy(Nic, Nic->NFORCE_PHY, Register, TRUE, &Value);
}

static
BOOLEAN
NforceFindPhy(
    _Inout_ PSIMPLENIC Nic)
{
    ULONG i, Address;
    USHORT Id;

    for (i = 1; i <= 32; i++)
    {
        Address = i & 31;
        Id = 0;
        if (NforcePhy(Nic, Address, 2, FALSE, &Id) && Id != 0 && Id != 0xFFFF)
        {
            Nic->NFORCE_PHY = Address;
            return TRUE;
        }
    }

    return FALSE;
}

static
VOID
NforceGetAddress(
    _In_ PSIMPLENIC Nic,
    _Out_writes_(MAC_ADDRESS_SIZE) PUCHAR Address)
{
    ULONG Low = NicRead32(Nic, NFE_MACADDR_LO), High = NicRead32(Nic, NFE_MACADDR_HI), i;
    UCHAR Bytes[MAC_ADDRESS_SIZE];

    Bytes[0] = (UCHAR)High;
    Bytes[1] = (UCHAR)(High >> 8);
    Bytes[2] = (UCHAR)(High >> 16);
    Bytes[3] = (UCHAR)(High >> 24);
    Bytes[4] = (UCHAR)Low;
    Bytes[5] = (UCHAR)(Low >> 8);

    /* Old firmware stores the address backwards; a driver that corrected it leaves this mark */
    if (!(Nic->Flags & NFORCE_ADDRESS) && !(NicRead32(Nic, NFE_TX_UNK) & NFE_MAC_ADDR_INORDER))
    {
        for (i = 0; i < MAC_ADDRESS_SIZE; i++)
            Address[i] = Bytes[MAC_ADDRESS_SIZE - 1 - i];
        return;
    }

    for (i = 0; i < MAC_ADDRESS_SIZE; i++)
        Address[i] = Bytes[i];
}

static
VOID
NforceRearm(
    _Inout_ PSIMPLENIC Nic,
    _In_ ULONG Index)
{
    if (Nic->Flags & NFORCE_WIDE)
    {
        NforceWide(Nic, 0, Index)->length = SIMPLENIC_BUFFER_SIZE;
        KeMemoryBarrier();
        NforceWide(Nic, 0, Index)->flags = NFE_RX_READY;
    }
    else
    {
        NforceNarrow(Nic, 0, Index)->length = SIMPLENIC_BUFFER_SIZE;
        KeMemoryBarrier();
        NforceNarrow(Nic, 0, Index)->flags = NFE_RX_READY;
    }
    KeMemoryBarrier();
}

static
NTSTATUS
NforceStart(
    _Inout_ PSIMPLENIC Nic,
    _Out_writes_(MAC_ADDRESS_SIZE) PUCHAR Address)
{
    ULONG64 Physical;
    ULONG Value, i;

    for (i = 0; i < RTL_NUMBER_OF(NforceDevices); i++)
    {
        if (NforceDevices[i].DeviceId == Nic->DeviceId)
            Nic->Flags = NforceDevices[i].Flags;
    }

    Physical = Nic->TxPhysical + SIMPLENIC_TX_COUNT * SIMPLENIC_BUFFER_SIZE;
    if (Physical > ((Nic->Flags & NFORCE_WIDE) ? (1ULL << 40) : (1ULL << 32)))
        return STATUS_INSUFFICIENT_RESOURCES;
    if (NicRead32(Nic, NFE_MISC1) == 0xFFFFFFFF)
        return STATUS_NO_SUCH_DEVICE;

    NforceGetAddress(Nic, Address);
    if (!SimpleNicValidAddress(Address))
        return STATUS_DEVICE_DATA_ERROR;

    if (Nic->Flags & NFORCE_POWER)
    {
        NicWrite32(Nic, NFE_RXTX_CTL, NFE_RXTX_RESET | NFE_RXTX_BIT2);
        NicWrite32(Nic, NFE_MAC_RESET, NFE_MAC_RESET_MAGIC);
        NicStall(100);
        NicWrite32(Nic, NFE_MAC_RESET, 0);
        NicStall(100);
        NicWrite32(Nic, NFE_RXTX_CTL, NFE_RXTX_BIT2);
        Value = NicRead32(Nic, NFE_PWR2_CTL) & ~NFE_PWR2_WAKEUP_MASK;
        if (Nic->Revision >= 0xA3 && (Nic->DeviceId == 0x0268 || Nic->DeviceId == 0x0269))
            Value |= NFE_PWR2_REVA3;
        NicWrite32(Nic, NFE_PWR2_CTL, Value);
    }

    NicWrite32(Nic, NFE_IRQ_MASK, 0);
    NicWrite32(Nic, NFE_TX_CTL, 0);
    NicWrite32(Nic, NFE_RX_CTL, 0);
    if (!NforceFindPhy(Nic))
        return STATUS_NO_SUCH_DEVICE;

    for (i = 0; i < SIMPLENIC_RX_COUNT; i++)
    {
        Physical = SimpleNicRxPhysical(Nic, i);
        if (Nic->Flags & NFORCE_WIDE)
        {
            NforceWide(Nic, 0, i)->physaddr[0] = (ULONG)(Physical >> 32);
            NforceWide(Nic, 0, i)->physaddr[1] = (ULONG)Physical;
        }
        else
        {
            NforceNarrow(Nic, 0, i)->physaddr = (ULONG)Physical;
        }
        NforceRearm(Nic, i);
    }

    NicWrite32(Nic, NFE_TX_UNK, NFE_MAC_ADDR_INORDER);
    NicWrite32(Nic, NFE_STATUS, 0);
    if (Nic->Flags & NFORCE_PAUSE)
        NicWrite32(Nic, NFE_TX_PAUSE_FRAME, NFE_TX_PAUSE_FRAME_DISABLE);

    Value = NFE_RXTX_BIT2;
    if (Nic->Flags & NFORCE_WIDE)
        Value |= NFE_RXTX_V3MAGIC;
    else if (Nic->Flags & NFORCE_LARGE)
        Value |= NFE_RXTX_V2MAGIC;
    NicWrite32(Nic, NFE_RXTX_CTL, NFE_RXTX_RESET | Value);
    NicStall(10);
    NicWrite32(Nic, NFE_RXTX_CTL, Value);
    NicWrite32(Nic, NFE_VTAG_CTL, 0);
    NicWrite32(Nic, NFE_SETUP_R6, 0);

    NicWrite32(Nic, NFE_MACADDR_LO, (Address[5] << 8) | Address[4]);
    NicWrite32(Nic, NFE_MACADDR_HI,
               ((ULONG)Address[3] << 24) | (Address[2] << 16) | (Address[1] << 8) | Address[0]);

    NicWrite32(Nic, NFE_RX_RING_ADDR_HI, (ULONG)(Nic->RingPhysical >> 32));
    NicWrite32(Nic, NFE_RX_RING_ADDR_LO, (ULONG)Nic->RingPhysical);
    NicWrite32(Nic, NFE_TX_RING_ADDR_HI, (ULONG)(Nic->RingPhysical >> 32));
    NicWrite32(Nic, NFE_TX_RING_ADDR_LO, (ULONG)Nic->RingPhysical + NFORCE_TX_OFFSET);
    NicWrite32(Nic, NFE_RING_SIZE, ((SIMPLENIC_RX_COUNT - 1) << 16) | (SIMPLENIC_TX_COUNT - 1));
    NicWrite32(Nic, NFE_RXBUFSZ, NFORCE_LENGTH);

    Value = NicRead32(Nic, NFE_PWR_STATE);
    if (!(Value & NFE_PWR_WAKEUP))
        NicWrite32(Nic, NFE_PWR_STATE, Value | NFE_PWR_WAKEUP);
    NicStall(10);
    NicWrite32(Nic, NFE_PWR_STATE, NicRead32(Nic, NFE_PWR_STATE) | NFE_PWR_VALID);

    NicWrite32(Nic, NFE_IMTIMER, 970);
    NicWrite32(Nic, NFE_SETUP_R1, NFE_R1_MAGIC_10_100);
    NicWrite32(Nic, NFE_SETUP_R2, NFE_R2_MAGIC);
    NicWrite32(Nic, NFE_SETUP_R6, NFE_R6_MAGIC);
    NicWrite32(Nic, NFE_STATUS, (Nic->NFORCE_PHY << 24) | NFE_STATUS_MAGIC);
    NicWrite32(Nic, NFE_SETUP_R4, NFE_R4_MAGIC);
    NicWrite32(Nic, NFE_WOL_CTL, 0);

    Value = 0;
    if (Nic->Flags & NFORCE_WIDE)
        Value = NFE_RXTX_V3MAGIC;
    else if (Nic->Flags & NFORCE_LARGE)
        Value = NFE_RXTX_V2MAGIC;
    Nic->NFORCE_CONTROL = Value;
    NicWrite32(Nic, NFE_RXTX_CTL, Value);
    NicStall(10);
    NicWrite32(Nic, NFE_RXTX_CTL, NFE_RXTX_BIT1 | Value);

    /* A mask of zero lets every multicast frame in, a full one only broadcasts */
    Value = BasicNicMulticast ? 0 : 0xFFFFFFFF;
    NicWrite32(Nic, NFE_MULTIADDR_HI, Value | 1);
    NicWrite32(Nic, NFE_MULTIADDR_LO, Value & 0xFFFF);
    NicWrite32(Nic, NFE_MULTIMASK_HI, Value);
    NicWrite32(Nic, NFE_MULTIMASK_LO, Value & 0xFFFF);
    NicWrite32(Nic, NFE_RXFILTER, NFE_RXFILTER_MAGIC | NFE_PFF_U2M);
    NicWrite32(Nic, NFE_PHY_STATUS, 0xF);
    NicWrite32(Nic, NFE_IRQ_MASK, 0);
    NicWrite32(Nic, NFE_IRQ_STATUS, 0x1FF);

    NforceWritePhy(Nic, 4, 0x01E1);
    if (NforceReadPhy(Nic, 1) & 0x0100)
        NforceWritePhy(Nic, 9, 0x0200);
    NforceWritePhy(Nic, 0, 0x1200);
    return STATUS_SUCCESS;
}

static
VOID
NforceStop(
    _Inout_ PSIMPLENIC Nic)
{
    NicWrite32(Nic, NFE_IRQ_MASK, 0);
    NicWrite32(Nic, NFE_TX_CTL, 0);
    NicWrite32(Nic, NFE_RX_CTL, 0);
    NicStall(500);
    NicWrite32(Nic, NFE_RXTX_CTL, NFE_RXTX_RESET | NFE_RXTX_BIT2 | Nic->NFORCE_CONTROL);
    NicStall(10);
}

static
VOID
NforceUpdateLink(
    _Inout_ PSIMPLENIC Nic)
{
    ULONG Speed = 0, Link, Interface, Seed;
    BOOLEAN Full = TRUE;
    USHORT Common;

    NforceReadPhy(Nic, 1);
    Common = NforceReadPhy(Nic, 1);
    if ((Common & 0x0024) == 0x0024)
    {
        if ((Common & 0x0100) && (NforceReadPhy(Nic, 9) & 0x0200) && (NforceReadPhy(Nic, 10) & 0x0800))
        {
            Speed = 1000;
        }
        else
        {
            Common = NforceReadPhy(Nic, 4) & NforceReadPhy(Nic, 5);
            Speed = (Common & 0x0180) ? 100 : 10;
            Full = (Common & 0x0100) || (!(Common & 0x0080) && (Common & 0x0040));
        }
    }

    Link = Speed | (Full ? 0x10000 : 0);
    if (!Speed)
        Link = 0;
    if (Link == Nic->NFORCE_LINK)
        return;
    Nic->NFORCE_LINK = Link;

    NicWrite32(Nic, NFE_TX_CTL, 0);
    NicWrite32(Nic, NFE_RX_CTL, 0);
    if (Speed)
    {
        Interface = NicRead32(Nic, NFE_PHY_IFACE) & ~(NFE_PHY_HDX | NFE_PHY_100TX | NFE_PHY_1000T);
        Seed = NicRead32(Nic, NFE_RNDSEED) & ~NFE_SEED_MASK;
        Link = NFE_MEDIA_SET;
        if (!Full)
            Interface |= NFE_PHY_HDX;
        if (Speed == 1000)
        {
            Link |= NFE_MEDIA_1000T;
            Seed |= NFE_SEED_1000T;
            Interface |= NFE_PHY_1000T;
        }
        else if (Speed == 100)
        {
            Link |= NFE_MEDIA_100TX;
            Seed |= NFE_SEED_100TX;
            Interface |= NFE_PHY_100TX;
        }
        else
        {
            Link |= NFE_MEDIA_10T;
            Seed |= NFE_SEED_10T;
        }

        if (Interface & 0x10000000)
            NicWrite32(Nic, NFE_SETUP_R1, Speed == 1000 ? NFE_R1_MAGIC_1000 : NFE_R1_MAGIC_10_100);
        else
            NicWrite32(Nic, NFE_SETUP_R1, NFE_R1_MAGIC_DEFAULT);
        NicWrite32(Nic, NFE_RNDSEED, Seed);
        NicWrite32(Nic, NFE_PHY_IFACE, Interface);
        NicWrite32(Nic, NFE_MISC1, NFE_MISC1_MAGIC | (Full ? 0 : NFE_MISC1_HDX));
        NicWrite32(Nic, NFE_LINKSPEED, Link);
        NicWrite32(Nic, NFE_RX_CTL, NFE_RX_START);
        NicWrite32(Nic, NFE_TX_CTL, NFE_TX_START);
    }
    SimpleNicSetLink(Nic, Speed, Full);
}

static
SIMPLENIC_RECEIVE
NforceReceive(
    _Inout_ PSIMPLENIC Nic,
    _In_ ULONG Index,
    _Out_ PULONG Length)
{
    const BOOLEAN Second = (Nic->Flags & (NFORCE_LARGE | NFORCE_WIDE)) != 0;
    USHORT Flags, Fixable;

    *Length = 0;
    Flags = (Nic->Flags & NFORCE_WIDE) ? NforceWide(Nic, 0, Index)->flags : NforceNarrow(Nic, 0, Index)->flags;
    if (Flags & NFE_RX_READY)
        return SimpleNicNoFrame;

    KeMemoryBarrier();
    *Length = (Nic->Flags & NFORCE_WIDE) ? NforceWide(Nic, 0, Index)->length : NforceNarrow(Nic, 0, Index)->length;
    *Length &= NFE_RX_LEN_MASK;
    if (!(Flags & (Second ? NFE_RX_VALID_V2 : NFE_RX_VALID_V1)))
        return SimpleNicBadFrame;

    /* A framing error alone is only an extra byte */
    Fixable = Second ? NFE_RX_FIXME_V2 : NFE_RX_FIXME_V1;
    if ((Flags & Fixable) == Fixable)
    {
        Flags &= ~NFE_RX_ERROR;
        if (*Length)
            (*Length)--;
    }
    return (Flags & NFE_RX_ERROR) ? SimpleNicBadFrame : SimpleNicFrame;
}

static
BOOLEAN
NforceTransmitBusy(
    _Inout_ PSIMPLENIC Nic,
    _In_ ULONG Index)
{
    USHORT Flags;

    Flags = (Nic->Flags & NFORCE_WIDE) ? NforceWide(Nic, NFORCE_TX_OFFSET, Index)->flags
                                       : NforceNarrow(Nic, NFORCE_TX_OFFSET, Index)->flags;
    return (Flags & NFE_TX_VALID) != 0;
}

static
VOID
NforceTransmit(
    _Inout_ PSIMPLENIC Nic,
    _In_ ULONG Index,
    _In_ ULONG Length)
{
    ULONG64 Physical = SimpleNicTxPhysical(Nic, Index);
    volatile struct nfe_desc64 *Wide = NforceWide(Nic, NFORCE_TX_OFFSET, Index);
    volatile struct nfe_desc32 *Narrow = NforceNarrow(Nic, NFORCE_TX_OFFSET, Index);

    if (Nic->Flags & NFORCE_WIDE)
    {
        Wide->physaddr[0] = (ULONG)(Physical >> 32);
        Wide->physaddr[1] = (ULONG)Physical;
        Wide->vtag = 0;
        Wide->length = (USHORT)(Length - 1);
        KeMemoryBarrier();
        Wide->flags = NFE_TX_VALID | NFE_TX_LASTFRAG_V2;
    }
    else
    {
        Narrow->physaddr = (ULONG)Physical;
        Narrow->length = (USHORT)(Length - 1);
        KeMemoryBarrier();
        Narrow->flags = NFE_TX_VALID | ((Nic->Flags & NFORCE_LARGE) ? NFE_TX_LASTFRAG_V2 : NFE_TX_LASTFRAG_V1);
    }
    KeMemoryBarrier();
    NicWrite32(Nic, NFE_RXTX_CTL, NFE_RXTX_KICKTX | Nic->NFORCE_CONTROL);
}

static const SIMPLENIC_OPS NforceOps =
{
    NforceStart,
    NforceStop,
    NforceUpdateLink,
    NforceReceive,
    NforceRearm,
    NforceTransmitBusy,
    NforceTransmit
};

const SIMPLENIC_OPS *
NforceFindOps(
    _In_ USHORT DeviceId)
{
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(NforceDevices); i++)
    {
        if (NforceDevices[i].DeviceId == DeviceId)
            return &NforceOps;
    }

    return NULL;
}
