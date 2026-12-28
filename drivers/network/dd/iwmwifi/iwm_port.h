/*
 * PROJECT:     LinOS NT Intel Wireless Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Between the hardware code and the 802.11 layer
 * COPYRIGHT:   Copyright 2026 LinOS Team
 */

#pragma once

#define IWM_TAG 'mwiW'

struct iwm_softc;

typedef struct _IWM_JOIN
{
    UCHAR Bssid[6];
    USHORT Channel;
    USHORT BeaconInterval;
    USHORT Capability;
    UCHAR RateCount;
    UCHAR Rates[15];
    BOOLEAN Protection;
    BOOLEAN Qos;
} IWM_JOIN;

void iwm_port_init(void);
struct iwm_softc *iwm_port_create(void *Adapter, void *Registers, void *Context);
void iwm_port_destroy(struct iwm_softc *sc);
void *iwm_port_context(struct iwm_softc *sc);
void iwm_port_get_address(struct iwm_softc *sc, UCHAR *Address);
BOOLEAN iwm_port_has_5ghz(struct iwm_softc *sc);

/* The hardware lock. It may be taken again by its owner and is the outermost lock. */
void iwm_port_lock(void);
void iwm_port_unlock(void);
void iwm_port_mask_interrupts(struct iwm_softc *sc);
void iwm_port_unmask_interrupts(struct iwm_softc *sc);

/* All of these run at PASSIVE_LEVEL and return 0 or an error number */
int iwm_port_attach(struct iwm_softc *sc, USHORT DeviceId);
void iwm_port_detach(struct iwm_softc *sc);
int iwm_port_start(struct iwm_softc *sc);
void iwm_port_stop(struct iwm_softc *sc);
int iwm_port_scan(struct iwm_softc *sc, const UCHAR *Ssid, UCHAR SsidLength, const volatile BOOLEAN *Cancel);
int iwm_port_join(struct iwm_softc *sc, const IWM_JOIN *Join);
void iwm_port_protect(struct iwm_softc *sc);
int iwm_port_associated(struct iwm_softc *sc, USHORT AssociationId);
int iwm_port_leave(struct iwm_softc *sc);
void iwm_port_rate_tick(struct iwm_softc *sc);
BOOLEAN iwm_port_needs_reset(struct iwm_softc *sc);
BOOLEAN iwm_port_radio_blocked(struct iwm_softc *sc);

/* Any level up to DISPATCH_LEVEL. The cookie comes back through iwm_port_sent() when 0 is returned. */
int iwm_port_transmit(struct iwm_softc *sc, const UCHAR *Frame, ULONG HeaderLength, ULONG Length, BOOLEAN LowRate,
                      void *Cookie);
int iwm_port_transmit_room(struct iwm_softc *sc);

/* The interrupt handler asks first, the DPC does the work */
BOOLEAN iwm_port_interrupt_pending(struct iwm_softc *sc);
void iwm_port_interrupt(struct iwm_softc *sc);

/* Implemented by the 802.11 side, called with the lock held */
void iwm_port_sent(struct iwm_softc *sc, void *Cookie, int Ok);
void iwm_port_received(struct iwm_softc *sc, const UCHAR *Frame, ULONG Length, LONG Rssi, ULONG Channel);
