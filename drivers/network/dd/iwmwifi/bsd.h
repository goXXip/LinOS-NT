/*
 * PROJECT:     LinOS NT Intel Wireless Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The kernel services the OpenBSD iwm(4) hardware code expects, on top of NT
 * COPYRIGHT:   Copyright 2026 LinOS Team
 */

#pragma once

#include <ntddk.h>
#include <ndis.h>
#include <stdint.h>
#include <stddef.h>

/* The hardware code is written for little endian hosts here */
#define htole16(x) ((uint16_t)(x))
#define htole32(x) ((uint32_t)(x))
#define htole64(x) ((uint64_t)(x))
#define le16toh(x) ((uint16_t)(x))
#define le32toh(x) ((uint32_t)(x))
#define le64toh(x) ((uint64_t)(x))
#define letoh16(x) le16toh(x)
#define letoh32(x) le32toh(x)
#define letoh64(x) le64toh(x)
#define le16_to_cpup(p) (*(const uint16_t *)(p))
#define le32_to_cpup(p) (*(const uint32_t *)(p))

#define __packed __attribute__((__packed__))
#define __aligned(x) __attribute__((__aligned__(x)))
#define __predict_false(x) (x)
#define nitems(a) (sizeof(a) / sizeof((a)[0]))
#define NBBY 8
#define howmany(x, y) (((x) + ((y) - 1)) / (y))
#define roundup(x, y) ((((x) + ((y) - 1)) / (y)) * (y))
#define isset(a, i) (((const uint8_t *)(a))[(i) / NBBY] & (1 << ((i) % NBBY)))
#define isclr(a, i) (!isset(a, i))
#define setbit(a, i) (((uint8_t *)(a))[(i) / NBBY] |= (1 << ((i) % NBBY)))
#define clrbit(a, i) (((uint8_t *)(a))[(i) / NBBY] &= ~(1 << ((i) % NBBY)))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

#define EPERM 1
#undef ENOENT
#define ENOENT 2
#undef EIO
#define EIO 5
#undef ENOBUFS
#undef ETIMEDOUT
#undef EWOULDBLOCK
#undef ENXIO
#define ENXIO 6
#undef ENOMEM
#define ENOMEM 12
#undef EBUSY
#define EBUSY 16
#undef EINVAL
#define EINVAL 22
#undef ERANGE
#define ERANGE 34
#undef ENOSPC
#define ENOSPC 28
#define ENOBUFS 55
#define ETIMEDOUT 60
#define EWOULDBLOCK 35
#ifndef true
#define true 1
#define false 0
#endif
#define PCI_PCIE_LCSR_ASPM_L0S 0x00000001
#define fls(x) flsl(x)
#undef ENOTSUP
#define ENOTSUP 91
#ifndef true
#define true 1
#define false 0
#endif
#define PCI_PCIE_LCSR_ASPM_L0S 0x00000001
#define fls(x) flsl(x)
#undef ENOTSUP
#define ENOTSUP 91
#ifndef true
#define true 1
#define false 0
#endif
#define PCI_PCIE_LCSR_ASPM_L0S 0x00000001
#define fls(x) flsl(x)
#undef ENOTSUP
#define ENOTSUP 91

#define PCI_PCIE_LCSR 0x10
#define PCI_PCIE_LCSR_ASPM_L1 0x00000002
#define PCI_PCIE_DCSR2 0x28
#define PCI_PCIE_DCSR2_LTREN 0x00000400

typedef uint32_t pcireg_t;
typedef unsigned char u_char;
typedef unsigned int u_int;
typedef uint8_t u_int8_t;
typedef uint16_t u_int16_t;
typedef uint32_t u_int32_t;
typedef uint64_t u_int64_t;
typedef char *caddr_t;
typedef uint64_t bus_addr_t;
typedef size_t bus_size_t;

#define panic(...) DbgPrint("IWMWIFI: inconsistent state: " __VA_ARGS__)
#define KASSERT(x) ASSERT(x)
#define splassert(x) ((void)0)

/* Memory */
#define M_DEVBUF 0
#define M_WAIT 0
#define M_NOWAIT 0
#define M_CANFAIL 0
#define M_WAITOK 0
#define mallocarray(Count, Size, Type, Flags) IwmAlloc((size_t)(Count) * (Size))
#define M_ZERO 1
#undef malloc
#undef free
#define malloc(Size, Type, Flags) IwmAlloc(Size)
#define free(Pointer, Type, Size) IwmFree(Pointer)
void *IwmAlloc(size_t Size);
void IwmFree(void *Pointer);

/*
 * splnet() is one lock for the whole driver. Its owner may take it again, and like in BSD it is given up
 * while its owner sleeps. The interrupt DPC takes it too, so nothing can wake a sleeper before it sleeps.
 */
int splnet(void);
void splx(int s);
int tsleep_nsec(const volatile void *Channel, int Priority, const char *Name, uint64_t Nanoseconds);
void wakeup(const volatile void *Channel);
void DELAY(unsigned int Microseconds);

#define PCATCH 0
#define INFSLP UINT64_MAX
#define SEC_TO_NSEC(s) ((uint64_t)(s) * 1000000000ull)
#define MSEC_TO_NSEC(m) ((uint64_t)(m) * 1000000ull)

/* DMA memory is coherent on the machines this driver is built for */
#define bus_dmamap_sync(...) ((void)0)
#define bus_space_read_4(t, h, r) READ_REGISTER_ULONG((volatile ULONG *)((h) + (r)))
#define bus_space_write_4(t, h, r, v) WRITE_REGISTER_ULONG((volatile ULONG *)((h) + (r)), (ULONG)(v))
#define bus_space_write_1(t, h, r, v) WRITE_REGISTER_UCHAR((h) + (r), (UCHAR)(v))
#define bus_space_barrier(t, h, o, s, f) KeMemoryBarrier()
#define pci_conf_read(c, t, r) IwmPciRead(sc, r)
#define pci_conf_write(c, t, r, v) IwmPciWrite(sc, r, v)

/* Ethernet and 802.11, as far as the hardware code looks at them */
#define ETHER_ADDR_LEN 6
#define ETHER_IS_MULTICAST(a) (*(const uint8_t *)(a) & 1)
#define IEEE80211_ADDR_LEN 6
#define IEEE80211_NWID_LEN 32
#define IEEE80211_ADDR_COPY(d, s) memcpy(d, s, 6)
#define IEEE80211_ADDR_EQ(a, b) (memcmp(a, b, 6) == 0)
#define IEEE80211_BA_MAX_WINSZ 64

enum { IEEE80211_M_STA = 1, IEEE80211_M_MONITOR = 8 };
enum { IEEE80211_MODE_11A = 1, IEEE80211_MODE_11B = 2, IEEE80211_MODE_11G = 3, IEEE80211_MODE_COUNT };
enum ieee80211_state { IEEE80211_S_INIT, IEEE80211_S_SCAN, IEEE80211_S_AUTH, IEEE80211_S_ASSOC, IEEE80211_S_RUN };
enum { EDCA_AC_BK = 1, EDCA_AC_BE = 0, EDCA_AC_VI = 2, EDCA_AC_VO = 3, EDCA_NUM_AC = 4 };

#define IEEE80211_CHAN_MAX 255
#define IEEE80211_CHAN_CCK 0x0020
#define IEEE80211_CHAN_OFDM 0x0040
#define IEEE80211_CHAN_2GHZ 0x0080
#define IEEE80211_CHAN_5GHZ 0x0100
#define IEEE80211_CHAN_PASSIVE 0x0200
#define IEEE80211_CHAN_DYN 0x0400
#define IEEE80211_CHAN_HT 0x2000
#define IEEE80211_CHAN_VHT 0x4000
#define IEEE80211_CHAN_40MHZ 0x8000
#define IEEE80211_CHANX_80MHZ 0x0001
#define IEEE80211_CHANX_160MHZ 0x0002
#define IEEE80211_CHAN_A (IEEE80211_CHAN_5GHZ | IEEE80211_CHAN_OFDM)
#define IEEE80211_CHAN_ANYC ((struct ieee80211_channel *)NULL)
#define IEEE80211_IS_CHAN_2GHZ(c) (((c)->ic_flags & IEEE80211_CHAN_2GHZ) != 0)
#define IEEE80211_IS_CHAN_5GHZ(c) (((c)->ic_flags & IEEE80211_CHAN_5GHZ) != 0)
#define IEEE80211_CHAN_40MHZ_ALLOWED(c) 0
#define IEEE80211_CHAN_80MHZ_ALLOWED(c) 0
#define IEEE80211_CHAN_160MHZ_ALLOWED(c) 0
#define ieee80211_node_supports_ht_chan40(n) 0
#define ieee80211_node_supports_vht_chan160(n) 0
#define ieee80211_node_supports_vht_chan80(n) 0

#define IEEE80211_F_SHSLOT 0x00020000
#define IEEE80211_F_SHPREAMBLE 0x00040000
#define IEEE80211_F_USEPROT 0x00100000
#define IEEE80211_F_HTON 0
#define IEEE80211_F_VHTON 0
#define IEEE80211_F_PMGTON 0

#define IEEE80211_NODE_QOS 0x0002
#define IEEE80211_NODE_HT 0
#define IEEE80211_NODE_VHT 0
#define IEEE80211_NODE_MFP 0
#define IEEE80211_NUM_TID 16
#define IEEE80211_AID(a) ((a) & 0x3fff)
#define IEEE80211_MAX_LEN 2352

#define IEEE80211_RATE_BASIC 0x80
#define IEEE80211_RATE_VAL 0x7f
#define IEEE80211_RATE_SIZE 8
#define IEEE80211_RATE_MAXSIZE 15
#define IEEE80211_DUR_TU 1024
#define IEEE80211_ELEMID_SSID 0
#define IEEE80211_ELEMID_DSPARMS 3
#define IEEE80211_FC0_VERSION_0 0x00
#define IEEE80211_FC0_TYPE_MGT 0x00
#define IEEE80211_FC0_SUBTYPE_PROBE_REQ 0x40
#define IEEE80211_FC1_DIR_NODS 0x00

#define IEEE80211_HTOP0_SCO_SCN 0
#define IEEE80211_HTOP0_SCO_SCA 1
#define IEEE80211_HTOP0_SCO_SCB 3
#define IEEE80211_HTOP1_PROT_MASK 3
#define IEEE80211_VHTOP0_CHAN_WIDTH_HT 0
#define IEEE80211_VHTOP0_CHAN_WIDTH_80 1
#define IEEE80211_VHTOP0_CHAN_WIDTH_160 2
#define IEEE80211_AMPDU_PARAM_LE 0x03
#define IEEE80211_AMPDU_PARAM_SS 0x1c
#define IEEE80211_AMPDU_PARAM_SS_2 (4 << 2)
#define IEEE80211_AMPDU_PARAM_SS_4 (5 << 2)
#define IEEE80211_AMPDU_PARAM_SS_8 (6 << 2)
#define IEEE80211_AMPDU_PARAM_SS_16 (7 << 2)
#define IEEE80211_VHTCAP_MAX_AMPDU_LEN_SHIFT 23
#define IEEE80211_VHTCAP_MAX_AMPDU_LEN_MASK (7 << 23)
#define IEEE80211_VHT_MCS_FOR_SS_MASK(n) (3 << (2 * ((n) - 1)))
#define IEEE80211_VHT_MCS_FOR_SS_SHIFT(n) (2 * ((n) - 1))
#define IEEE80211_VHT_MCS_SS_NOT_SUPP 3
enum ieee80211_htprot { IEEE80211_HTPROT_NONE, IEEE80211_HTPROT_NONMEMBER, IEEE80211_HTPROT_20MHZ,
                        IEEE80211_HTPROT_NONHT_MIXED };

struct ieee80211_frame
{
    uint8_t i_fc[2];
    uint8_t i_dur[2];
    uint8_t i_addr1[6];
    uint8_t i_addr2[6];
    uint8_t i_addr3[6];
    uint8_t i_seq[2];
} __packed;

struct ieee80211_rateset
{
    uint8_t rs_nrates;
    uint8_t rs_rates[IEEE80211_RATE_MAXSIZE];
};

struct ieee80211_channel
{
    uint16_t ic_freq;
    uint16_t ic_flags;
    uint32_t ic_xflags;
};

struct ieee80211_edca_ac_params
{
    uint8_t ac_ecwmin;
    uint8_t ac_ecwmax;
    uint8_t ac_aifsn;
    uint16_t ac_txoplimit;
};

struct ieee80211com;

/* The access point */
struct ieee80211_node
{
    struct ieee80211com *ni_ic;
    uint8_t ni_macaddr[6];
    uint32_t ni_flags;
    struct ieee80211_channel *ni_chan;
    struct ieee80211_rateset ni_rates;
    int ni_txrate;
    uint16_t ni_intval;
    uint16_t ni_associd;
    uint8_t ni_dtimcount;
    uint8_t ni_dtimperiod;
    uint32_t ni_rstamp;
    uint8_t ni_tstamp[8];
    uint8_t ni_htop1;
    uint8_t ni_ampdu_param;
    uint8_t ni_rxmcs[10];
    uint16_t ni_vht_rxmcs;
    uint32_t ni_vhtcaps;
};

struct iwm_softc;
struct ifnet
{
    struct iwm_softc *if_softc;
    int if_flags;
};

struct ieee80211com
{
    struct ifnet ic_if;
    int ic_opmode;
    int ic_state;
    uint32_t ic_flags;
    uint8_t ic_myaddr[6];
    uint8_t ic_des_esslen;
    uint8_t ic_des_essid[32];
    struct ieee80211_node *ic_bss;
    struct ieee80211_channel ic_channels[IEEE80211_CHAN_MAX + 1];
    struct ieee80211_channel *ic_ibss_chan;
    struct ieee80211_rateset ic_sup_rates[IEEE80211_MODE_COUNT];
    struct ieee80211_edca_ac_params ic_edca_ac[EDCA_NUM_AC];
};

struct ieee80211_rxinfo;
struct ieee80211_key;
struct ieee80211_node_switch_bss_arg;
struct mbuf;
struct mbuf_list;
struct device;
struct task;
struct taskq;

static const uint8_t etherbroadcastaddr[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static const uint8_t etheranyaddr[6] = { 0 };

extern const struct ieee80211_rateset ieee80211_std_rateset_11a, ieee80211_std_rateset_11b,
                                      ieee80211_std_rateset_11g;

unsigned int ieee80211_ieee2mhz(unsigned int Channel, unsigned int Flags);
unsigned int ieee80211_mhz2ieee(unsigned int Frequency, unsigned int Flags);
#define ieee80211_chan2ieee(ic, c) ((unsigned int)((c) - (ic)->ic_channels))
uint8_t *ieee80211_add_rates(uint8_t *Out, const struct ieee80211_rateset *Rates);
uint8_t *ieee80211_add_xrates(uint8_t *Out, const struct ieee80211_rateset *Rates);
#define ieee80211_add_htcaps(f, ic) (f)
#define ieee80211_add_vhtcaps(f, ic) (f)

/* Give the lock up completely, for work that needs PASSIVE_LEVEL */
ULONG IwmDropLock(void);
void IwmRetakeLock(ULONG Depth);

/* Number of the highest bit, counted from 1 */
static inline int
flsl(unsigned long long Value)
{
    int n = 0;

    for (; Value; Value >>= 1)
        n++;
    return n;
}

/* Give the lock up completely, for work that needs PASSIVE_LEVEL */
ULONG IwmDropLock(void);
void IwmRetakeLock(ULONG Depth);

int loadfirmware(const char *Name, u_char **Buffer, size_t *Size);
ULONG IwmPciRead(struct iwm_softc *sc, ULONG Offset);
void IwmPciWrite(struct iwm_softc *sc, ULONG Offset, ULONG Value);
