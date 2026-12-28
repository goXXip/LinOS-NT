/*
 * PROJECT:     LinOS NT Intel Wireless Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Driver definitions for the Intel 3160, 7000, 8000 and 9000 wireless adapters
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#pragma once

#include <ntddk.h>
#include <ndis.h>
#include <windot11.h>
#include <nwifi_sae.h>
#include "iwm_port.h"

#define RT_TAG                          'NwiW'

#define RT_ADDRESS_LENGTH               6
#define RT_MTU_SIZE                     1500
#define RT_MAX_80211_FRAME              2346
#define RT_MAX_BSS                      48
#define RT_MAX_IE_BYTES                 768
#define RT_TX_BUFFERS                   40
#define RT_RX_BUFFERS                   256
#define RT_HELD_RX_MAX                  8
#define RT_LINK_SPEED_BPS               54000000ULL
#define RT_SCAN_DWELL_MS                120
#define RT_AUTH_TIMEOUT_MS              300
#define RT_ASSOC_TIMEOUT_MS             300
#define RT_MLME_RETRIES                 3
#define RT_ASSOC_COMEBACK_MAX           8
#define RT_JOIN_ATTEMPTS                2
#define RT_SA_QUERY_MAX_TIMEOUT_MS      1024
#define RT_SAE_TIMEOUT_MS               500
#define RT_SAE_PARAMS_TIMEOUT_MS        3000
#define RT_SAE_ROUNDS                   8
#define RT_BEACON_LOSS_MS               8000
#define RT_RESTART_INTERVAL_MS          5000

#define RT_CIPHER_NONE                  0
#define RT_CIPHER_WEP64                 1
#define RT_CIPHER_WEP128                2
#define RT_CIPHER_TKIP                  3
#define RT_CIPHER_AES                   4

#define DOT11_FC0_TYPE_MASK             0x0c
#define DOT11_FC0_TYPE_MGMT             0x00
#define DOT11_FC0_TYPE_CTRL             0x04
#define DOT11_FC0_TYPE_DATA             0x08
#define DOT11_FC0_SUBTYPE_MASK          0xf0
#define DOT11_SUBTYPE_ASSOC_REQ         0x00
#define DOT11_SUBTYPE_ASSOC_RESP        0x10
#define DOT11_SUBTYPE_PROBE_REQ         0x40
#define DOT11_SUBTYPE_PROBE_RESP        0x50
#define DOT11_SUBTYPE_BEACON            0x80
#define DOT11_SUBTYPE_DISASSOC          0xa0
#define DOT11_SUBTYPE_AUTH              0xb0
#define DOT11_SUBTYPE_DEAUTH            0xc0
#define DOT11_SUBTYPE_ACTION            0xd0
#define DOT11_FC1_TODS                  0x01
#define DOT11_FC1_FROMDS                0x02
#define DOT11_FC1_PROTECTED             0x40
#define DOT11_HEADER_LENGTH             24
#define DOT11_QOS_SUBTYPE               0x80

#define DOT11_IE_SSID                   0
#define DOT11_IE_RATES                  1
#define DOT11_IE_DS_PARAMS              3
#define DOT11_IE_RSN                    48
#define DOT11_IE_TIMEOUT_INTERVAL       56
#define DOT11_IE_EXT_RATES              50
#define DOT11_IE_VENDOR                 221

typedef struct _RT_BSS
{
    UCHAR Bssid[RT_ADDRESS_LENGTH];
    UCHAR Ssid[DOT11_SSID_MAX_LENGTH];
    ULONG SsidLength;
    ULONG Channel;
    LONG Rssi;
    USHORT Capability;
    USHORT BeaconPeriod;
    ULONGLONG Timestamp;
    ULONGLONG LastSeen;
    ULONG IeLength;
    UCHAR Ies[RT_MAX_IE_BYTES];
} RT_BSS, *PRT_BSS;

typedef enum _RT_LINK_STATE
{
    RtLinkIdle,
    RtLinkAuthenticating,
    RtLinkAssociating,
    RtLinkAssociated
} RT_LINK_STATE;

typedef enum _RT_COMMAND
{
    RtCommandNone,
    RtCommandScan,
    RtCommandConnect,
    RtCommandDisconnect,
    RtCommandReset
} RT_COMMAND;

typedef struct _RT_ADAPTER RT_ADAPTER, *PRT_ADAPTER;

/* A received frame on its way out of the hardware lock */
typedef struct _RT_RX_FRAME
{
    LIST_ENTRY Entry;
    ULONG Length;
    LONG Rssi;
    ULONG Channel;
    UCHAR Data[ANYSIZE_ARRAY];
} RT_RX_FRAME, *PRT_RX_FRAME;

struct _RT_ADAPTER
{
    NDIS_HANDLE MiniportAdapterHandle;
    struct iwm_softc *Hardware;
    PUCHAR Registers;
    ULONG RegisterLength;
    NDIS_HANDLE DmaHandle;
    NDIS_HANDLE InterruptHandle;
    USHORT DeviceId;
    BOOLEAN DualBand;
    ULONGLONG NextRestart;

    NDIS_SPIN_LOCK Lock;
    NDIS_SPIN_LOCK TxLock;

    /* Both are filled with the hardware lock held and emptied without it */
    NDIS_SPIN_LOCK DoneLock;
    LIST_ENTRY RxFrames;
    ULONG RxFrameCount;
    PNET_BUFFER_LIST TxDoneHead;
    PNET_BUFFER_LIST TxDoneTail;
    BOOLEAN Delivering;

    /* Used with the hardware lock held */
    UCHAR TxScratch[RT_MAX_80211_FRAME + 32];

    UCHAR PermanentAddress[RT_ADDRESS_LENGTH];
    UCHAR CurrentAddress[RT_ADDRESS_LENGTH];
    ULONG CurrentChannel;
    BOOLEAN HardwareReady;

    PETHREAD WorkerThread;
    KEVENT WorkerEvent;
    KEVENT WorkerStopped;
    BOOLEAN WorkerStop;
    RT_COMMAND PendingCommand;
    BOOLEAN ScanQueued;
    BOOLEAN ConnectQueued;
    BOOLEAN DisconnectQueued;
    DOT11_SSID ScanSsid;

    RT_BSS Bss[RT_MAX_BSS];
    ULONG BssCount;
    BOOLEAN Scanning;
    PNDIS_OID_REQUEST PendingScanOid;

    ULONG OperationMode;
    DOT11_PHY_TYPE CurrentPhyType;
    ULONG PacketFilter;
    BOOLEAN RadioOn;
    volatile BOOLEAN PoweredDown;   /* the system sleeps or is about to: the worker leaves the card alone */
    KEVENT PoweredDownEvent;        /* the worker stopped the card */
    BOOLEAN AutoConfigEnabled;
    ULONG RtsThreshold;
    ULONG FragmentationThreshold;
    DOT11_SSID DesiredSsid;
    BOOLEAN HaveDesiredSsid;
    UCHAR DesiredBssid[RT_ADDRESS_LENGTH];
    BOOLEAN HaveDesiredBssid;
    DOT11_BSS_TYPE DesiredBssType;
    DOT11_AUTH_ALGORITHM AuthAlgorithm;
    DOT11_CIPHER_ALGORITHM UnicastCipher;
    DOT11_CIPHER_ALGORITHM MulticastCipher;

    RT_LINK_STATE LinkState;
    UCHAR ConnectedBssid[RT_ADDRESS_LENGTH];
    ULONG ConnectedChannel;
    ULONGLONG AssociatedTime;
    UCHAR FailedBssid[RT_ADDRESS_LENGTH];   /* the last access point that did not work out, and when */
    ULONGLONG FailedTime;
    USHORT AssociationId;
    USHORT SequenceNumber;
    LONG ConnectedRssi;
    ULONGLONG LastBeaconTime;
    KEVENT MlmeEvent;
    KEVENT SaeEvent;
    BOOLEAN SaeParamsValid;
    NWIFI_SAE_PARAMS SaeParams;
    USHORT SaeSequence;
    BOOLEAN SaeH2e;
    ULONG SaeFrameLength;
    UCHAR SaeFrame[NWIFI_SAE_MAX_FRAME];
    UCHAR MlmeExpect;
    USHORT MlmeStatus;
    USHORT MlmeAid;
    ULONG AssocRequestIeLength;
    UCHAR AssocRequestIes[RT_MAX_IE_BYTES];
    ULONG AssocResponseIeLength;
    UCHAR AssocResponseIes[RT_MAX_IE_BYTES];
    UCHAR SupportedRates[16];
    ULONG SupportedRateCount;
    BOOLEAN PairwiseKeyInstalled;
    BOOLEAN PmfActive;
    BOOLEAN SoftwareCrypto;
    BOOLEAN MgmtKeyValid;
    ULONGLONG DataRxPn;
    BOOLEAN GroupKeyValid[4];
    BOOLEAN GroupKeyTkip[4];
    UCHAR GroupKey[4][24];      /* TKIP: followed by the MIC key of the access point */
    ULONGLONG GroupRxPn[4];
    UCHAR MgmtTk[16];
    ULONGLONG MgmtTxPn;
    ULONGLONG MgmtRxPn;
    BOOLEAN SaQueryPending;
    USHORT SaQueryId;
    ULONGLONG SaQueryDeadline;
    BOOLEAN IgtkValid;
    USHORT IgtkKeyId;
    UCHAR Igtk[16];
    ULONGLONG IgtkRxIpn;

    NDIS_HANDLE RxNblPool;
    LONG TxPending;
    PNET_BUFFER_LIST TxQueueHead;
    PNET_BUFFER_LIST TxQueueTail;
    BOOLEAN Halting;
    BOOLEAN Paused;
    BOOLEAN DataPathRunning;
    LONG RxIndicated;
    BOOLEAN HoldRx;
    PNET_BUFFER_LIST HeldRxHead;
    PNET_BUFFER_LIST HeldRxTail;
    ULONG HeldRxCount;

    ULONG64 TxOk;
    ULONG64 TxError;
    ULONG64 TxBytes;
    ULONG64 RxOk;
    ULONG64 RxError;
    ULONG64 RxBytes;
};

PVOID RtAllocate(_In_ SIZE_T Size);
VOID RtFree(_In_opt_ PVOID Buffer);
VOID RtSleep(_In_ ULONG Milliseconds);
VOID RtWakeWorker(_In_ PRT_ADAPTER Adapter);

NTSTATUS RtSendFrame(_In_ PRT_ADAPTER Adapter, _In_reads_bytes_(Length) const UCHAR* Frame, _In_ ULONG Length, _In_ BOOLEAN Management, _In_opt_ PNET_BUFFER_LIST Nbl);
ULONG RtFreeTxCount(_In_ PRT_ADAPTER Adapter);
VOID RtTxPump(_In_ PRT_ADAPTER Adapter, _In_ BOOLEAN AtDispatch);
MINIPORT_RETURN_NET_BUFFER_LISTS RtMiniportReturnNetBufferLists;
NTSTATUS RtSendNetBuffer(_In_ PRT_ADAPTER Adapter, _In_ PNET_BUFFER NetBuffer, _In_ BOOLEAN Exempt, _In_opt_ PNET_BUFFER_LIST Nbl);

NTSTATUS RtHardwareInitialize(_In_ PRT_ADAPTER Adapter);
VOID RtHardwareShutdown(_In_ PRT_ADAPTER Adapter);
VOID RtHardwareCheck(_In_ PRT_ADAPTER Adapter);
VOID RtHardwarePowerDown(_In_ PRT_ADAPTER Adapter);
VOID RtHardwareSetPower(_In_ PRT_ADAPTER Adapter, _In_ NDIS_DEVICE_POWER_STATE State);
VOID RtHardwareScan(_In_ PRT_ADAPTER Adapter, _In_opt_ PDOT11_SSID Ssid);
BOOLEAN RtHardwareJoin(_In_ PRT_ADAPTER Adapter, _In_ PRT_BSS Bss);
BOOLEAN RtHardwareAssociated(_In_ PRT_ADAPTER Adapter);
VOID RtHardwareLeave(_In_ PRT_ADAPTER Adapter);
VOID RtRemoveKeys(_In_ PRT_ADAPTER Adapter);
const UCHAR* RtFindIe(_In_reads_bytes_(Length) const UCHAR* Ies, _In_ ULONG Length, _In_ UCHAR Id);

VOID RtMlmeReceive(_In_ PRT_ADAPTER Adapter, _In_reads_bytes_(Length) const UCHAR* Frame, _In_ ULONG Length, _In_ LONG Rssi, _In_ BOOLEAN HwDecrypted);
KSTART_ROUTINE RtWorkerThread;
VOID RtIndicateLinkState(_In_ PRT_ADAPTER Adapter, _In_ BOOLEAN Connected);
VOID RtIndicateDot11Status(_In_ PRT_ADAPTER Adapter, _In_ NDIS_STATUS StatusCode, _In_reads_bytes_opt_(BufferSize) PVOID Buffer, _In_ ULONG BufferSize);
ULONG RtBuildBssList(_In_ PRT_ADAPTER Adapter, _Out_writes_bytes_opt_(BufferLength) PUCHAR Buffer, _In_ ULONG BufferLength, _Out_ PULONG BytesNeeded);
ULONG RtChannelToFrequency(_In_ ULONG Channel);

VOID RtReceiveData(_In_ PRT_ADAPTER Adapter, _In_reads_bytes_(Length) const UCHAR* Frame, _In_ ULONG Length, _In_ LONG Rssi, _In_ ULONG Rate);

MINIPORT_OID_REQUEST RtMiniportOidRequest;
MINIPORT_CANCEL_OID_REQUEST RtMiniportCancelOidRequest;
extern NDIS_OID RtSupportedOids[];
extern ULONG RtSupportedOidCount;
