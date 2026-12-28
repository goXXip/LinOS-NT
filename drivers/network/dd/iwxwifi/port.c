/*
 * PROJECT:     LinOS NT Intel Wi-Fi 6 Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Rings, frames and commands of the hardware code, and the calls the 802.11 layer uses
 * COPYRIGHT:   Copyright 2026 LinOS Team
 *              Parts follow the OpenBSD iwx(4) driver, see iwx_hw.c for its authors and terms
 */

#include "iwx_hw.h"
#include "iwm_port.h"
#include <ntstrsafe.h>

ULONG
IwmPciRead(struct iwm_softc *sc, ULONG Offset)
{
    ULONG Value = MAXULONG;

    (void)NdisMGetBusData(sc->sc_adapter, PCI_WHICHSPACE_CONFIG, Offset, &Value, sizeof(Value));
    return Value;
}

void
IwmPciWrite(struct iwm_softc *sc, ULONG Offset, ULONG Value)
{
    (void)NdisMSetBusData(sc->sc_adapter, PCI_WHICHSPACE_CONFIG, Offset, &Value, sizeof(Value));
}

/* Memory the device reads and writes *****************************************/

int
iwx_dma_contig_alloc(struct iwx_softc *sc, struct iwx_dma_info *dma, bus_size_t size, bus_size_t alignment)
{
    NDIS_PHYSICAL_ADDRESS Physical;
    ULONG Depth;

    /* What asks for no alignment expects whole pages */
    if (alignment == 0)
        alignment = 4096;

    memset(dma, 0, sizeof(*dma));
    dma->sc = sc;
    dma->size = size;
    dma->raw_size = size + (alignment > 16 ? alignment : 16);

    Physical.QuadPart = 0;
    Depth = IwmDropLock();
    NdisMAllocateSharedMemory(sc->sc_adapter, (ULONG)dma->raw_size, TRUE, &dma->raw, &Physical);
    IwmRetakeLock(Depth);
    if (!dma->raw)
        return ENOMEM;
    dma->raw_paddr = Physical.QuadPart;
    dma->paddr = (dma->raw_paddr + alignment - 1) & ~(bus_addr_t)(alignment - 1);
    dma->vaddr = (uint8_t *)dma->raw + (dma->paddr - dma->raw_paddr);
    memset(dma->vaddr, 0, size);
    return 0;
}

void
iwx_dma_contig_free(struct iwx_dma_info *dma)
{
    NDIS_PHYSICAL_ADDRESS Physical;
    ULONG Depth;

    if (!dma->raw)
        return;
    Physical.QuadPart = dma->raw_paddr;
    Depth = IwmDropLock();
    NdisMFreeSharedMemory(dma->sc->sc_adapter, (ULONG)dma->raw_size, TRUE, dma->raw, Physical);
    IwmRetakeLock(Depth);
    memset(dma, 0, sizeof(*dma));
}

static int
iwx_alloc_rx_ring(struct iwx_softc *sc, struct iwx_rx_ring *ring)
{
    int gen3 = sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210;
    size_t used = sizeof(uint32_t);
    int i, err;

    ring->cur = 0;
    err = iwx_dma_contig_alloc(sc, &ring->free_desc_dma, IWX_RX_MQ_RING_COUNT *
        (gen3 ? sizeof(struct iwx_rx_transfer_desc) : sizeof(uint64_t)), 256);
    if (err)
        return err;
    ring->desc = ring->free_desc_dma.vaddr;
    err = iwx_dma_contig_alloc(sc, &ring->stat_dma, sizeof(*ring->stat), 16);
    if (err)
        return err;
    ring->stat = ring->stat_dma.vaddr;
    if (sc->sc_device_family >= IWX_DEVICE_FAMILY_BZ)
        used = sizeof(struct iwx_rx_completion_desc_bz);
    else if (gen3)
        used = sizeof(struct iwx_rx_completion_desc);
    err = iwx_dma_contig_alloc(sc, &ring->used_desc_dma, IWX_RX_MQ_RING_COUNT * used, 256);
    if (err)
        return err;

    /* Frames are copied out of the buffers, so each buffer keeps its place in the ring */
    for (i = 0; i < IWX_RX_MQ_RING_COUNT; i++)
    {
        struct iwx_dma_info *chunk = &sc->sc_rxbuf_dma[i / IWX_RX_CHUNK_BUFS];
        struct iwx_rx_data *data = &ring->data[i];

        if (i % IWX_RX_CHUNK_BUFS == 0)
        {
            err = iwx_dma_contig_alloc(sc, chunk, IWX_RX_CHUNK_BUFS * IWX_RBUF_SIZE, 4096);
            if (err)
                return err;
        }
        data->vaddr = (uint8_t *)chunk->vaddr + (i % IWX_RX_CHUNK_BUFS) * IWX_RBUF_SIZE;
        data->paddr = chunk->paddr + (i % IWX_RX_CHUNK_BUFS) * IWX_RBUF_SIZE;
        iwx_update_rx_desc(sc, ring, i);
    }
    return 0;
}

static void
iwx_free_rx_ring(struct iwx_softc *sc, struct iwx_rx_ring *ring)
{
    int i;

    for (i = 0; i < IWX_RX_CHUNKS; i++)
        iwx_dma_contig_free(&sc->sc_rxbuf_dma[i]);
    iwx_dma_contig_free(&ring->free_desc_dma);
    iwx_dma_contig_free(&ring->stat_dma);
    iwx_dma_contig_free(&ring->used_desc_dma);
}

static int
iwx_alloc_tx_ring(struct iwx_softc *sc, struct iwx_tx_ring *ring, int qid)
{
    bus_addr_t paddr;
    int i, err;

    ring->qid = qid;
    /* Only the command queue and the one for all frames are used, the others are for block ack */
    if (qid > IWX_DQA_CMD_QUEUE + 1)
        return 0;
    err = iwx_dma_contig_alloc(sc, &ring->desc_dma, IWX_TX_RING_COUNT * sizeof(struct iwx_tfh_tfd), 256);
    if (err)
        return err;
    ring->desc = ring->desc_dma.vaddr;
    if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210)
        err = iwx_dma_contig_alloc(sc, &ring->bc_tbl, sizeof(struct iwx_gen3_bc_tbl_entry) *
            (sc->sc_device_family >= IWX_DEVICE_FAMILY_BZ ? IWX_TFD_QUEUE_BC_SIZE_GEN3_BZ :
            IWX_TFD_QUEUE_BC_SIZE_GEN3_AX210), 128);
    else
        err = iwx_dma_contig_alloc(sc, &ring->bc_tbl, sizeof(struct iwx_agn_scd_bc_tbl), 64);
    if (err)
        return err;
    err = iwx_dma_contig_alloc(sc, &ring->cmd_dma, IWX_TX_RING_COUNT * sizeof(struct iwx_device_cmd),
        IWX_FIRST_TB_SIZE_ALIGN);
    if (err)
        return err;
    ring->cmd = ring->cmd_dma.vaddr;
    paddr = ring->cmd_dma.paddr;
    for (i = 0; i < IWX_TX_RING_COUNT; i++)
    {
        ring->data[i].cmd_paddr = paddr;
        paddr += sizeof(struct iwx_device_cmd);
    }
    return 0;
}

void
iwx_txd_done(struct iwx_softc *sc, struct iwx_tx_data *txd, int ok)
{
    void *cookie = txd->cookie;

    txd->cookie = NULL;
    txd->used = 0;
    if (cookie)
        iwm_port_sent(sc, cookie, ok);
}

void
iwx_reset_tx_ring(struct iwx_softc *sc, struct iwx_tx_ring *ring)
{
    int i;

    if (ring->desc == NULL)
        return;
    splnet();
    for (i = 0; i < IWX_TX_RING_COUNT; i++)
    {
        if (ring->data[i].used)
            iwx_txd_done(sc, &ring->data[i], 0);
        if (ring->data[i].big)
        {
            ring->data[i].big = 0;
            sc->sc_bigcmd_busy = 0;
        }
    }
    memset(ring->bc_tbl.vaddr, 0, ring->bc_tbl.size);
    memset(ring->desc, 0, ring->desc_dma.size);
    sc->qfullmsk &= ~(1 << ring->qid);
    sc->qenablemsk &= ~(1 << ring->qid);
    ring->queued = ring->cur = ring->cur_hw = ring->tail = ring->tail_hw = ring->tid = 0;
    splx(0);
}

void
iwx_ict_reset(struct iwx_softc *sc)
{
    iwx_disable_interrupts(sc);
    sc->sc_flags &= ~IWX_FLAG_USE_ICT;
    IWX_WRITE(sc, IWX_CSR_INT, ~0);
    iwx_enable_interrupts(sc);
}

int
iwx_mimo_enabled(struct iwx_softc *sc)
{
    UNREFERENCED_PARAMETER(sc);
    return 0;
}

uint8_t
iwx_get_vht_ctrl_pos(struct ieee80211com *ic, struct ieee80211_channel *chan)
{
    UNREFERENCED_PARAMETER(ic);
    UNREFERENCED_PARAMETER(chan);
    return IWX_PHY_VHT_CTRL_POS_1_BELOW;
}

/* Commands *******************************************************************/

int
iwx_send_cmd(struct iwx_softc *sc, struct iwx_host_cmd *hcmd)
{
	struct iwx_tx_ring *ring = &sc->txq[IWX_DQA_CMD_QUEUE];
	struct iwx_tfh_tfd *desc;
	struct iwx_tx_data *txdata;
	struct iwx_device_cmd *cmd;
	bus_addr_t paddr;
	uint64_t addr;
	int err = 0, i, paylen, off, s;
	int idx, code, async, group_id;
	size_t hdrlen, datasz;
	uint8_t *data;
	int generation = sc->sc_generation;

	code = hcmd->id;
	async = hcmd->flags & IWX_CMD_ASYNC;
	idx = ring->cur;

	for (i = 0, paylen = 0; i < nitems(hcmd->len); i++) {
		paylen += hcmd->len[i];
	}

	/* If this command waits for a response, allocate response buffer. */
	hcmd->resp_pkt = NULL;
	if (hcmd->flags & IWX_CMD_WANT_RESP) {
		uint8_t *resp_buf;
		KASSERT(!async);
		KASSERT(hcmd->resp_pkt_len >= sizeof(struct iwx_rx_packet));
		KASSERT(hcmd->resp_pkt_len <= IWX_CMD_RESP_MAX);
		if (sc->sc_cmd_resp_pkt[idx] != NULL)
			return ENOSPC;
		resp_buf = malloc(hcmd->resp_pkt_len, M_DEVBUF,
		    M_NOWAIT | M_ZERO);
		if (resp_buf == NULL)
			return ENOMEM;
		sc->sc_cmd_resp_pkt[idx] = resp_buf;
		sc->sc_cmd_resp_len[idx] = hcmd->resp_pkt_len;
	} else {
		sc->sc_cmd_resp_pkt[idx] = NULL;
	}

	s = splnet();

	desc = &ring->desc[idx];
	txdata = &ring->data[idx];

	/*
	 * XXX Intel inside (tm)
	 * Firmware API versions >= 50 reject old-style commands in
	 * group 0 with a "BAD_COMMAND" firmware error. We must pretend
	 * that such commands were in the LONG_GROUP instead in order
	 * for firmware to accept them.
	 */
	if (iwx_cmd_groupid(code) == 0) {
		code = IWX_WIDE_ID(IWX_LONG_GROUP, code);
		txdata->flags |= IWX_TXDATA_FLAG_CMD_IS_NARROW;
	} else
		txdata->flags &= ~IWX_TXDATA_FLAG_CMD_IS_NARROW;

	group_id = iwx_cmd_groupid(code);

	hdrlen = sizeof(cmd->hdr_wide);
	datasz = sizeof(cmd->data_wide);

	if (paylen > datasz) {
		/* Command is too large to fit in pre-allocated space. */
		size_t totlen = hdrlen + paylen;
		if (paylen > IWX_MAX_CMD_PAYLOAD_SIZE) {
			DbgPrint("%s: firmware command too long (%Iu bytes)\n",
			    DEVNAME(sc), totlen);
			err = EINVAL;
			goto out;
		}
		if (sc->sc_bigcmd_busy || totlen > sc->sc_bigcmd_dma.size) {
			err = EBUSY;
			goto out;
		}
		sc->sc_bigcmd_busy = 1;	/* until iwx_cmd_done() */
		txdata->big = 1;
		cmd = sc->sc_bigcmd_dma.vaddr;
		paddr = sc->sc_bigcmd_dma.paddr;
	} else {
		cmd = &ring->cmd[idx];
		paddr = txdata->cmd_paddr;
	}

	memset(cmd, 0, sizeof(*cmd));
	memset(desc, 0, sizeof(*desc));
	cmd->hdr_wide.opcode = iwx_cmd_opcode(code);
	cmd->hdr_wide.group_id = group_id;
	cmd->hdr_wide.qid = ring->qid;
	cmd->hdr_wide.idx = idx;
	cmd->hdr_wide.length = htole16(paylen);
	cmd->hdr_wide.version = iwx_cmd_version(code);
	data = cmd->data_wide;

	for (i = 0, off = 0; i < nitems(hcmd->data); i++) {
		if (hcmd->len[i] == 0)
			continue;
		memcpy(data + off, hcmd->data[i], hcmd->len[i]);
		off += hcmd->len[i];
	}
	KASSERT(off == paylen);

	desc->tbs[0].tb_len = htole16(MIN(hdrlen + paylen, IWX_FIRST_TB_SIZE));
	addr = htole64(paddr);
	memcpy(&desc->tbs[0].addr, &addr, sizeof(addr));
	if (hdrlen + paylen > IWX_FIRST_TB_SIZE) {
		desc->tbs[1].tb_len = htole16(hdrlen + paylen -
		    IWX_FIRST_TB_SIZE);
		addr = htole64(paddr + IWX_FIRST_TB_SIZE);
		memcpy(&desc->tbs[1].addr, &addr, sizeof(addr));
		desc->num_tbs = htole16(2);
	} else
		desc->num_tbs = htole16(1);

	KeMemoryBarrier();
	/* Kick command ring. */
	DPRINTF(("%s: sending command 0x%x\n", __func__, code));
	ring->queued++;
	ring->cur = (ring->cur + 1) % IWX_TX_RING_COUNT;
	ring->cur_hw = (ring->cur_hw + 1) % sc->max_tfd_queue_size;
	IWX_WRITE(sc, IWX_HBUS_TARG_WRPTR, ring->qid << 16 | ring->cur_hw);

	if (!async) {
		err = tsleep_nsec(desc, PCATCH, "iwxcmd", SEC_TO_NSEC(1));
		if (err == 0) {
			/* if hardware is no longer up, return error */
			if (generation != sc->sc_generation) {
				err = ENXIO;
				goto out;
			}

			/* Response buffer will be freed in iwx_free_resp(). */
			hcmd->resp_pkt = (void *)sc->sc_cmd_resp_pkt[idx];
			sc->sc_cmd_resp_pkt[idx] = NULL;
		} else if (generation == sc->sc_generation) {
			free(sc->sc_cmd_resp_pkt[idx], M_DEVBUF,
			    sc->sc_cmd_resp_len[idx]);
			sc->sc_cmd_resp_pkt[idx] = NULL;
		}
	}
 out:
	if (err && generation == sc->sc_generation && sc->sc_cmd_resp_pkt[idx] != NULL) {
		free(sc->sc_cmd_resp_pkt[idx], M_DEVBUF, 0);
		sc->sc_cmd_resp_pkt[idx] = NULL;
	}
	/* A command without an answer means that the firmware is gone */
	if (err == EWOULDBLOCK && generation == sc->sc_generation)
		sc->sc_need_reset = 1;
	if (err)
		DbgPrint("IWXWIFI: command 0x%x failed (error %d)\n", code, err);
	splx(s);

	return err;
}

static void
iwx_cmd_done(struct iwx_softc *sc, int qid, int idx, int code)
{
	struct iwx_tx_ring *ring = &sc->txq[IWX_DQA_CMD_QUEUE];

	UNREFERENCED_PARAMETER(code);
	if (qid != IWX_DQA_CMD_QUEUE)
		return;	/* Not a command ack. */
	if (ring->data[idx].big) {
		ring->data[idx].big = 0;
		sc->sc_bigcmd_busy = 0;
	}
	wakeup(&ring->desc[idx]);
	if (ring->queued > 0)
		ring->queued--;
}

/* Receive ********************************************************************/

static void
iwx_rx_deliver(struct iwx_softc *sc, uint8_t *frame, uint32_t len, int rssi, int channel, uint32_t device_time)
{
	struct ieee80211_frame *wh = (struct ieee80211_frame *)frame;
	struct ieee80211_node *ni = &sc->sc_node.in_ni;
	uint16_t seq;

	if (len < sizeof(*wh))
		return;

	/* Drop what our access point sends again because it missed the acknowledgement */
	if (!(wh->i_addr1[0] & 1) && (wh->i_fc[0] & 0x0c) != 0x04) {
		uint8_t tid = (wh->i_fc[0] & 0x8c) == 0x88 && len >= 26 ?
		    frame[24] & 0x0f : 0xff;

		memcpy(&seq, wh->i_seq, sizeof(seq));
		if ((wh->i_fc[1] & 0x08) && seq == sc->sc_last_seq &&
		    tid == sc->sc_last_tid)
			return;
		sc->sc_last_seq = seq;
		sc->sc_last_tid = tid;
	}

	/* The firmware follows the beacons of the access point and wants to know when to expect them */
	if (wh->i_fc[0] == 0x80 && ni->ni_chan != NULL && len >= sizeof(*wh) + 12 &&
	    IEEE80211_ADDR_EQ(wh->i_addr3, ni->ni_macaddr)) {
		uint32_t off = sizeof(*wh) + 12;

		memcpy(ni->ni_tstamp, frame + sizeof(*wh), 8);
		ni->ni_rstamp = device_time;
		while (off + 2 <= len && off + 2 + frame[off + 1] <= len) {
			if (frame[off] == 5 && frame[off + 1] >= 2) {
				ni->ni_dtimcount = frame[off + 2];
				ni->ni_dtimperiod = frame[off + 3];
				wakeup(&ni->ni_dtimperiod);
				break;
			}
			off += 2 + frame[off + 1];
		}
	}

	iwm_port_received(sc, frame, len, rssi, channel);
}

static uint32_t
iwx_header_length(const uint8_t *frame)
{
	uint32_t hdrlen = sizeof(struct ieee80211_frame);

	if ((frame[0] & 0x0c) == 0x04)
		return (frame[0] & 0xe0) == 0xc0 ? 10 : 16;
	if ((frame[0] & 0x0c) == 0x08) {
		if ((frame[1] & 3) == 3)
			hdrlen += 6;
		if (frame[0] & 0x80)
			hdrlen += 2;
	}
	return hdrlen;
}

static void
iwx_rx_mpdu(struct iwx_softc *sc, uint8_t *pktdata, size_t maxlen)
{
	struct iwx_rx_mpdu_desc *desc = (void *)pktdata;
	int gen3 = sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210;
	size_t descsz = gen3 ? sizeof(*desc) : IWX_RX_DESC_SIZE_V1;
	uint32_t len, hdrlen, status;
	uint8_t *frame;

	if (maxlen < descsz)
		return;
	status = le32toh(desc->status);
	if (!(status & IWX_RX_MPDU_RES_STATUS_CRC_OK) ||
	    !(status & IWX_RX_MPDU_RES_STATUS_OVERRUN_OK))
		return;
	len = le16toh(desc->mpdu_len);
	if (len < 10 || len > maxlen - descsz)
		return;
	frame = pktdata + descsz;

	/* Account for padding following the frame header. */
	if (desc->mac_flags2 & IWX_RX_MPDU_MFLG2_PAD) {
		hdrlen = iwx_header_length(frame);
		if ((status & IWX_RX_MPDU_RES_STATUS_SEC_ENC_MSK) ==
		    IWX_RX_MPDU_RES_STATUS_SEC_CCM_ENC)
			hdrlen += 8;	/* Padding is inserted after the IV. */
		if (len < hdrlen + 2)
			return;
		memmove(frame + 2, frame, hdrlen);
		frame += 2;
		len -= 2;
	}
	iwx_rx_deliver(sc, frame, len, iwx_rxmq_get_signal_strength(sc, desc),
	    gen3 ? desc->v3.channel : desc->v1.channel,
	    le32toh(gen3 ? desc->v3.gp2_on_air_rise : desc->v1.gp2_on_air_rise));
}

static void
iwx_rx_tx_cmd(struct iwx_softc *sc, struct iwx_rx_packet *pkt)
{
	int qid = pkt->hdr.qid, status;
	struct iwx_tx_ring *ring;
	struct iwx_tx_resp *tx_resp = (void *)pkt->data;
	uint32_t ssn, len = iwx_rx_packet_len(pkt);

	if (qid != sc->first_data_qid || sizeof(*tx_resp) + sizeof(ssn) + sizeof(tx_resp->status) > len ||
	    tx_resp->frame_count != 1)
		return;
	ring = &sc->txq[qid];
	status = le16toh(tx_resp->status.status) & IWX_TX_STATUS_MSK;

	/* The counter is an index of the ring, frames before it are done */
	memcpy(&ssn, (uint8_t *)&tx_resp->status + sizeof(tx_resp->status), sizeof(ssn));
	ssn = le32toh(ssn);
	if (ssn >= (uint32_t)sc->max_tfd_queue_size)
		return;
	if (status != IWX_TX_STATUS_SUCCESS && status != IWX_TX_STATUS_DIRECT_DONE)
		ring->data[(ssn - 1) % IWX_TX_RING_COUNT].failed = 1;
	iwx_txq_advance(sc, ring, (uint16_t)ssn);
	wakeup(ring);
}

#define SYNC_RESP_STRUCT(_var_, _pkt_) ((_var_) = (void *)((_pkt_) + 1))

static void
iwx_rx_pkt(struct iwx_softc *sc, struct iwx_rx_data *data)
{
	struct iwx_rx_packet *pkt;
	uint32_t offset = 0, len;
	const size_t minsz = sizeof(pkt->len_n_flags) + sizeof(pkt->hdr);
	int qid, idx, code, handled = 1;

	while (offset + minsz < IWX_RBUF_SIZE) {
		pkt = (struct iwx_rx_packet *)(data->vaddr + offset);
		qid = pkt->hdr.qid;
		idx = pkt->hdr.idx;

		code = IWX_WIDE_ID(pkt->hdr.flags, pkt->hdr.code);

		if (!iwx_rx_pkt_valid(pkt))
			break;

		/*
		 * XXX Intel inside (tm)
		 * Any commands in the LONG_GROUP could actually be in the
		 * LEGACY group. Firmware API versions >= 50 reject commands
		 * in group 0, forcing us to use this hack.
		 */
		if (iwx_cmd_groupid(code) == IWX_LONG_GROUP && !(qid & 0x80) && qid < nitems(sc->txq)) {
			struct iwx_tx_ring *ring = &sc->txq[qid];
			struct iwx_tx_data *txdata = &ring->data[idx];
			if (txdata->flags & IWX_TXDATA_FLAG_CMD_IS_NARROW)
				code = iwx_cmd_opcode(code);
		}

		len = sizeof(pkt->len_n_flags) + iwx_rx_packet_len(pkt);
		if (len < minsz || len > (IWX_RBUF_SIZE - offset))
			break;

		switch (code) {
		case IWX_REPLY_RX_PHY_CMD:
			iwx_rx_rx_phy_cmd(sc, pkt, data);
			break;

		case IWX_REPLY_RX_MPDU_CMD:
			iwx_rx_mpdu(sc, pkt->data, IWX_RBUF_SIZE - offset - minsz);
			break;

		case IWX_TX_CMD:
			iwx_rx_tx_cmd(sc, pkt);
			break;

		case IWX_BAR_FRAME_RELEASE:
		case IWX_BA_NOTIF:
		case IWX_MISSED_BEACONS_NOTIFICATION:
		case IWX_WIDE_ID(IWX_MAC_CONF_GROUP, IWX_MISSED_BEACONS_NOTIF):
			break;

		case IWX_MFUART_LOAD_NOTIFICATION:
			break;

		case IWX_ALIVE: {
			struct iwx_alive_resp_v4 *resp4;
			struct iwx_alive_resp_v5 *resp5;
			struct iwx_alive_resp_v6 *resp6;
			int notif_ver;

			notif_ver = iwx_lookup_notif_ver(sc,
			    IWX_LEGACY_GROUP, IWX_ALIVE);
			DPRINTF(("%s: firmware alive version %d\n", __func__, notif_ver));
			sc->sc_uc.uc_ok = 0;

			/*
			 * For v5 and above, we can check the version, for older
			 * versions we need to check the size.
			 */
			if (notif_ver == 6 || notif_ver == 7) {
				SYNC_RESP_STRUCT(resp6, pkt);
				if (iwx_rx_packet_payload_len(pkt) !=
				    sizeof(*resp6)) {
					sc->sc_uc.uc_intr = 1;
					wakeup(&sc->sc_uc);
					break;
				}
				sc->sc_uc.uc_lmac_error_event_table[0] = le32toh(
				    resp6->lmac_data[0].dbg_ptrs.error_event_table_ptr);
				sc->sc_uc.uc_lmac_error_event_table[1] = le32toh(
				    resp6->lmac_data[1].dbg_ptrs.error_event_table_ptr);
				sc->sc_uc.uc_log_event_table = le32toh(
				    resp6->lmac_data[0].dbg_ptrs.log_event_table_ptr);
				sc->sc_uc.uc_umac_error_event_table = le32toh(
				    resp6->umac_data.dbg_ptrs.error_info_addr);
				sc->sc_sku_id[0] =
				    le32toh(resp6->sku_id.data[0]);
				sc->sc_sku_id[1] =
				    le32toh(resp6->sku_id.data[1]);
				sc->sc_sku_id[2] =
				    le32toh(resp6->sku_id.data[2]);
				if (resp6->status == IWX_ALIVE_STATUS_OK)
					sc->sc_uc.uc_ok = 1;
			 } else if (notif_ver == 5) {
				SYNC_RESP_STRUCT(resp5, pkt);
				if (iwx_rx_packet_payload_len(pkt) !=
				    sizeof(*resp5)) {
					sc->sc_uc.uc_intr = 1;
					wakeup(&sc->sc_uc);
					break;
				}
				sc->sc_uc.uc_lmac_error_event_table[0] = le32toh(
				    resp5->lmac_data[0].dbg_ptrs.error_event_table_ptr);
				sc->sc_uc.uc_lmac_error_event_table[1] = le32toh(
				    resp5->lmac_data[1].dbg_ptrs.error_event_table_ptr);
				sc->sc_uc.uc_log_event_table = le32toh(
				    resp5->lmac_data[0].dbg_ptrs.log_event_table_ptr);
				sc->sc_uc.uc_umac_error_event_table = le32toh(
				    resp5->umac_data.dbg_ptrs.error_info_addr);
				sc->sc_sku_id[0] =
				    le32toh(resp5->sku_id.data[0]);
				sc->sc_sku_id[1] =
				    le32toh(resp5->sku_id.data[1]);
				sc->sc_sku_id[2] =
				    le32toh(resp5->sku_id.data[2]);
				if (resp5->status == IWX_ALIVE_STATUS_OK)
					sc->sc_uc.uc_ok = 1;
			} else if (iwx_rx_packet_payload_len(pkt) == sizeof(*resp4)) {
				SYNC_RESP_STRUCT(resp4, pkt);
				sc->sc_uc.uc_lmac_error_event_table[0] = le32toh(
				    resp4->lmac_data[0].dbg_ptrs.error_event_table_ptr);
				sc->sc_uc.uc_lmac_error_event_table[1] = le32toh(
				    resp4->lmac_data[1].dbg_ptrs.error_event_table_ptr);
				sc->sc_uc.uc_log_event_table = le32toh(
				    resp4->lmac_data[0].dbg_ptrs.log_event_table_ptr);
				sc->sc_uc.uc_umac_error_event_table = le32toh(
				    resp4->umac_data.dbg_ptrs.error_info_addr);
				if (resp4->status == IWX_ALIVE_STATUS_OK)
					sc->sc_uc.uc_ok = 1;
			}

			sc->sc_uc.uc_intr = 1;
			wakeup(&sc->sc_uc);
			break;
		}

		case IWX_STATISTICS_NOTIFICATION: {
			struct iwx_notif_statistics *stats;
			SYNC_RESP_STRUCT(stats, pkt);
			memcpy(&sc->sc_stats, stats, sizeof(sc->sc_stats));
			sc->sc_noise = iwx_get_noise(&stats->rx.general);
			break;
		}

		case IWX_DTS_MEASUREMENT_NOTIFICATION:
		case IWX_WIDE_ID(IWX_PHY_OPS_GROUP,
				 IWX_DTS_MEASUREMENT_NOTIF_WIDE):
		case IWX_WIDE_ID(IWX_PHY_OPS_GROUP,
				 IWX_TEMP_REPORTING_THRESHOLDS_CMD):
			break;

		case IWX_WIDE_ID(IWX_PHY_OPS_GROUP,
		    IWX_CT_KILL_NOTIFICATION): {
			struct iwx_ct_kill_notif *notif;
			SYNC_RESP_STRUCT(notif, pkt);
			DbgPrint("%s: device at critical temperature (%u degC), "
			    "stopping device\n",
			    DEVNAME(sc), le16toh(notif->temperature));
			sc->sc_flags |= IWX_FLAG_HW_ERR;
			sc->sc_need_reset = 1;
			break;
		}

		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP,
		    IWX_SCD_QUEUE_CONFIG_CMD):
		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP,
		    IWX_RX_BAID_ALLOCATION_CONFIG_CMD):
		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP,
		    IWX_SEC_KEY_CMD):
		case IWX_WIDE_ID(IWX_MAC_CONF_GROUP,
		    IWX_SESSION_PROTECTION_CMD):
		case IWX_WIDE_ID(IWX_MAC_CONF_GROUP,
		    IWX_MAC_CONFIG_CMD):
		case IWX_WIDE_ID(IWX_MAC_CONF_GROUP,
		    IWX_LINK_CONFIG_CMD):
		case IWX_WIDE_ID(IWX_MAC_CONF_GROUP,
		    IWX_STA_CONFIG_CMD):
		case IWX_WIDE_ID(IWX_MAC_CONF_GROUP,
		    IWX_STA_REMOVE_CMD):
		case IWX_WIDE_ID(IWX_REGULATORY_AND_NVM_GROUP,
		    IWX_NVM_GET_INFO):
		case IWX_ADD_STA_KEY:
		case IWX_MGMT_MCAST_KEY:
		case IWX_PHY_CONFIGURATION_CMD:
		case IWX_TX_ANT_CONFIGURATION_CMD:
		case IWX_ADD_STA:
		case IWX_MAC_CONTEXT_CMD:
		case IWX_REPLY_SF_CFG_CMD:
		case IWX_POWER_TABLE_CMD:
		case IWX_LTR_CONFIG:
		case IWX_PHY_CONTEXT_CMD:
		case IWX_BINDING_CONTEXT_CMD:
		case IWX_WIDE_ID(IWX_LONG_GROUP, IWX_SCAN_CFG_CMD):
		case IWX_WIDE_ID(IWX_LONG_GROUP, IWX_SCAN_REQ_UMAC):
		case IWX_WIDE_ID(IWX_LONG_GROUP, IWX_SCAN_ABORT_UMAC):
		case IWX_REPLY_BEACON_FILTERING_CMD:
		case IWX_MAC_PM_POWER_TABLE:
		case IWX_TIME_QUOTA_CMD:
		case IWX_REMOVE_STA:
		case IWX_TXPATH_FLUSH:
		case IWX_BT_CONFIG:
		case IWX_MCC_UPDATE_CMD:
		case IWX_TIME_EVENT_CMD:
		case IWX_STATISTICS_CMD:
		case IWX_SCD_QUEUE_CFG: {
			size_t pkt_len;

			if (qid != IWX_DQA_CMD_QUEUE || sc->sc_cmd_resp_pkt[idx] == NULL)
				break;

			pkt_len = sizeof(pkt->len_n_flags) +
			    iwx_rx_packet_len(pkt);

			if ((pkt->hdr.flags & IWX_CMD_FAILED_MSK) ||
			    pkt_len < sizeof(*pkt) ||
			    pkt_len > sc->sc_cmd_resp_len[idx]) {
				free(sc->sc_cmd_resp_pkt[idx], M_DEVBUF,
				    sc->sc_cmd_resp_len[idx]);
				sc->sc_cmd_resp_pkt[idx] = NULL;
				break;
			}

			memcpy(sc->sc_cmd_resp_pkt[idx], pkt, pkt_len);
			break;
		}

		case IWX_INIT_COMPLETE_NOTIF:
			sc->sc_init_complete |= IWX_INIT_COMPLETE;
			wakeup(&sc->sc_init_complete);
			break;

		case IWX_SCAN_COMPLETE_UMAC: {
			struct iwx_umac_scan_complete *notif;
			SYNC_RESP_STRUCT(notif, pkt);
			iwx_endscan(sc);
			break;
		}

		case IWX_SCAN_ITERATION_COMPLETE_UMAC: {
			struct iwx_umac_scan_iter_complete_notif *notif;
			SYNC_RESP_STRUCT(notif, pkt);
			iwx_endscan(sc);
			break;
		}

		case IWX_MCC_CHUB_UPDATE_CMD: {
			struct iwx_mcc_chub_notif *notif;
			SYNC_RESP_STRUCT(notif, pkt);
			iwx_mcc_update(sc, notif);
			break;
		}

		case IWX_REPLY_ERROR: {
			struct iwx_error_resp *resp;
			SYNC_RESP_STRUCT(resp, pkt);
			DbgPrint("%s: firmware error 0x%x, cmd 0x%x\n",
				DEVNAME(sc), le32toh(resp->error_type),
				resp->cmd_id);
			break;
		}

		case IWX_TIME_EVENT_NOTIFICATION: {
			struct iwx_time_event_notif *notif;
			uint32_t action;
			SYNC_RESP_STRUCT(notif, pkt);

			if (sc->sc_time_event_uid != le32toh(notif->unique_id))
				break;
			action = le32toh(notif->action);
			if (action & IWX_TE_V2_NOTIF_HOST_EVENT_END)
				sc->sc_flags &= ~IWX_FLAG_TE_ACTIVE;
			break;
		}

		case IWX_PSM_UAPSD_AP_MISBEHAVING_NOTIFICATION:
			break;

		case IWX_WIDE_ID(IWX_MAC_CONF_GROUP,
		    IWX_SESSION_PROTECTION_NOTIF): {
			struct iwx_session_prot_notif *notif;
			uint32_t status, start, conf_id;

			SYNC_RESP_STRUCT(notif, pkt);

			status = le32toh(notif->status);
			start = le32toh(notif->start);
			conf_id = le32toh(notif->conf_id);
			/* Check for end of successful PROTECT_CONF_ASSOC. */
			if (status == 1 && start == 0 &&
			    conf_id == IWX_SESSION_PROTECT_CONF_ASSOC)
				sc->sc_flags &= ~IWX_FLAG_TE_ACTIVE;
			break;
		}

		case IWX_WIDE_ID(IWX_MAC_CONF_GROUP,
		    IWX_CHANNEL_SWITCH_START_NOTIF): {
			/* The access point moves to another channel */
			if (sc->sc_ic.ic_state == IEEE80211_S_RUN)
				sc->sc_need_reset = 1;
			break;
		}

		case IWX_WIDE_ID(IWX_SYSTEM_GROUP,
		    IWX_FSEQ_VER_MISMATCH_NOTIFICATION):
		    break;

		/*
		 * Firmware versions 21 and 22 generate some DEBUG_LOG_MSG
		 * messages. Just ignore them for now.
		 */
		case IWX_DEBUG_LOG_MSG:
			break;

		case IWX_MCAST_FILTER_CMD:
			break;

		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP, IWX_DQA_ENABLE_CMD):
			break;

		case IWX_WIDE_ID(IWX_SYSTEM_GROUP, IWX_SOC_CONFIGURATION_CMD):
			break;

		case IWX_WIDE_ID(IWX_SYSTEM_GROUP, IWX_INIT_EXTENDED_CFG_CMD):
			break;

		case IWX_WIDE_ID(IWX_REGULATORY_AND_NVM_GROUP,
		    IWX_NVM_ACCESS_COMPLETE):
			break;

		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP, IWX_RX_NO_DATA_NOTIF):
			break; /* happens in monitor mode; ignore for now */

		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP, IWX_TLC_MNG_CONFIG_CMD):
			break;

		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP,
		    IWX_TLC_MNG_UPDATE_NOTIF):
			break;	/* the firmware picks the rates */

		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP, IWX_RLC_CONFIG_CMD):
			break;

		/*
		 * Ignore for now. The Linux driver only acts on this request
		 * with 160Mhz channels in 11ax mode.
		 */
		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP,
		    IWX_THERMAL_DUAL_CHAIN_REQUEST):
			DPRINTF(("%s: thermal dual-chain request received\n",
			    DEVNAME(sc)));
			break;

		/* undocumented notification from iwx-ty-a0-gf-a0-77 image */
		case IWX_WIDE_ID(IWX_DATA_PATH_GROUP, 0xf8):
			break;

		/* undocumented notification from iwx-bz-b0-gf-a0-92 image */
		case IWX_WIDE_ID(IWX_SYSTEM_GROUP, 0xfc):
			break;

		case IWX_WIDE_ID(IWX_REGULATORY_AND_NVM_GROUP,
		    IWX_PNVM_INIT_COMPLETE):
			sc->sc_init_complete |= IWX_PNVM_COMPLETE;
			wakeup(&sc->sc_init_complete);
			break;

		case IWX_WIDE_ID(IWX_SYSTEM_GROUP, IWX_SYSTEM_STATISTICS_CMD):
			break;

		case IWX_WIDE_ID(IWX_SYSTEM_GROUP,
		    IWX_SYSTEM_STATISTICS_END_NOTIF): {
			struct iwx_system_statistics_end_notif *notif;
			SYNC_RESP_STRUCT(notif, pkt);
			sc->sc_system_stats_cleared = 1;
			wakeup(&sc->sc_system_stats_cleared);
			break;
		}

		case IWX_WIDE_ID(IWX_STATISTICS_GROUP,
		    IWX_STATISTICS_OPER_NOTIF): {
			struct iwx_system_statistics_notif_oper *notif;
			SYNC_RESP_STRUCT(notif, pkt);
			break;
		}

		case IWX_WIDE_ID(IWX_STATISTICS_GROUP,
		    IWX_STATISTICS_OPER_PART1_NOTIF): {
			struct iwx_system_statistics_part1_notif_oper *notif;
			SYNC_RESP_STRUCT(notif, pkt);
			break;
		}

		case IWX_WIDE_ID(IWX_BT_COEX_GROUP, IWX_PROFILE_NOTIF):
			break;

		default:
			handled = 0;
			DbgPrint("%s: unhandled firmware response 0x%x/0x%x "
			    "rx ring %d[%d]\n",
			    DEVNAME(sc), code, pkt->len_n_flags,
			    (qid & ~0x80), idx);
			break;
		}

		/*
		 * uCode sets bit 0x80 when it originates the notification,
		 * i.e. when the notification is not a direct response to a
		 * command sent by the driver.
		 * For example, uCode issues IWX_REPLY_RX when it sends a
		 * received frame to the driver.
		 */
		if (handled && !(qid & (1 << 7))) {
			iwx_cmd_done(sc, qid, idx, code);
		}

		offset += roundup(len, IWX_FH_RSCSR_FRAME_ALIGN);

		/* AX210 devices ship only one packet per Rx buffer. */
		if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210)
			break;
	}

}

void
iwx_notif_intr(struct iwx_softc *sc)
{
	uint16_t hw;

	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210) {
		uint16_t *status = sc->rxq.stat_dma.vaddr;
		hw = le16toh(*status) & 0xfff;
	} else
		hw = le16toh(sc->rxq.stat->closed_rb_num) & 0xfff;
	hw &= (IWX_RX_MQ_RING_COUNT - 1);
	while (sc->rxq.cur != hw) {
		struct iwx_rx_data *data = &sc->rxq.data[sc->rxq.cur];
		iwx_rx_pkt(sc, data);
		sc->rxq.cur = (sc->rxq.cur + 1) % IWX_RX_MQ_RING_COUNT;
	}

	/*
	 * Tell the firmware what we have processed.
	 * Seems like the hardware gets upset unless we align the write by 8??
	 */
	hw = (hw == 0) ? IWX_RX_MQ_RING_COUNT - 1 : hw - 1;
	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_BZ) {
		IWX_WRITE(sc, IWX_HBUS_TARG_WRPTR,
		    (hw & ~7) | IWX_HBUS_TARG_WRPTR_RX_Q(0));
	} else
		IWX_WRITE(sc, IWX_RFH_Q0_FRBDCB_WIDX_TRG, hw & ~7);
}

/* Transmit *******************************************************************/

int
iwm_port_transmit_room(struct iwx_softc *sc)
{
	int room;

	splnet();
	room = IWX_TX_BUFS - 8 - sc->txq[IWX_DQA_CMD_QUEUE + 1].queued;
	splx(0);
	return room > 0 ? room : 0;
}

/* The slowest rate of the band, for frames that everybody has to understand */
static uint32_t
iwx_lowest_rate(struct iwx_softc *sc)
{
	struct ieee80211_channel *c = sc->sc_node.in_ni.ni_chan;
	int cck = c == NULL || IEEE80211_IS_CHAN_2GHZ(c);

	/* 6 Mbit/s and 1 Mbit/s are the first ones of their tables */
	if (sc->sc_rate_n_flags_version >= 2)
		return IWX_RATE_MCS_ANT_A_MSK | (cck ? IWX_RATE_MCS_CCK_MSK : IWX_RATE_MCS_LEGACY_OFDM_MSK);
	return IWX_RATE_MCS_ANT_A_MSK | (cck ? (IWX_RATE_MCS_CCK_MSK_V1 | IWX_RATE_1M_PLCP) : IWX_RATE_6M_PLCP);
}

int
iwm_port_transmit(struct iwx_softc *sc, const UCHAR *Frame, ULONG HeaderLength, ULONG Length, BOOLEAN LowRate,
    void *Cookie)
{
	const struct ieee80211_frame *wh = (const void *)Frame;
	struct iwx_tx_ring *ring = &sc->txq[IWX_DQA_CMD_QUEUE + 1];
	struct iwx_tx_data *data;
	struct iwx_tfh_tfd *desc;
	struct iwx_device_cmd *cmd;
	uint32_t body = Length - HeaderLength, pad, rate = 0, offload, slot;
	uint16_t flags = IWX_TX_FLAGS_ENCRYPT_DIS, num_tbs = 2;	/* already protected */
	int type = wh->i_fc[0] & 0x0c;
	size_t txsize;
	uint64_t paddr;

	if (HeaderLength < sizeof(*wh) || HeaderLength > 32 || Length < HeaderLength || body > IWX_TX_BUF_SIZE)
		return EINVAL;

	splnet();
	if (!(sc->sc_flags & IWX_FLAG_STA_ACTIVE) || (sc->sc_flags & IWX_FLAG_TXFLUSH) || sc->sc_need_reset ||
	    !(sc->qenablemsk & (1 << ring->qid)) || ring->queued >= IWX_TX_BUFS - 1) {
		splx(0);
		return EBUSY;
	}

	desc = &ring->desc[ring->cur];
	memset(desc, 0, sizeof(*desc));
	data = &ring->data[ring->cur];
	cmd = &ring->cmd[ring->cur];
	memset(cmd, 0, sizeof(*cmd));
	cmd->hdr.code = IWX_TX_CMD;
	cmd->hdr.qid = ring->qid;
	cmd->hdr.idx = ring->cur;

	/* The firmware picks the rate of ordinary data */
	if (type != 0x08 || (wh->i_addr1[0] & 1) || LowRate) {
		rate = iwx_lowest_rate(sc);
		flags |= IWX_TX_FLAGS_CMD_RATE;
		if (type == 0x08 && LowRate)
			flags |= IWX_TX_FLAGS_HIGH_PRI;
	}

	/* First segment length must be a multiple of 4. */
	pad = (4 - (HeaderLength & 3)) & 3;
	offload = IWX_TX_CMD_OFFLD_MH_SIZE((HeaderLength / 2) & IWX_TX_CMD_OFFLD_MH_MASK);
	if (pad)
		offload |= IWX_TX_CMD_OFFLD_PAD;

	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210) {
		struct iwx_tx_cmd_gen3 *tx = (void *)cmd->data;

		tx->len = htole16((uint16_t)Length);
		tx->offload_assist = htole32(offload);
		tx->flags = htole16(flags);
		tx->rate_n_flags = htole32(rate);
		memcpy(tx->hdr, Frame, HeaderLength);
		txsize = sizeof(*tx);
	} else {
		struct iwx_tx_cmd_gen2 *tx = (void *)cmd->data;

		tx->len = htole16((uint16_t)Length);
		tx->offload_assist = htole16((uint16_t)offload);
		tx->flags = htole32(flags);
		tx->rate_n_flags = htole32(rate);
		memcpy(tx->hdr, Frame, HeaderLength);
		txsize = sizeof(*tx);
	}

	/* There are never more frames in the queue than buffers, so this one is free */
	slot = ring->cur % IWX_TX_BUFS;
	memcpy((uint8_t *)sc->sc_txbuf_dma.vaddr + slot * IWX_TX_BUF_SIZE, Frame + HeaderLength, body);

	desc->tbs[0].tb_len = htole16(IWX_FIRST_TB_SIZE);
	paddr = htole64(data->cmd_paddr);
	memcpy(&desc->tbs[0].addr, &paddr, sizeof(paddr));
	desc->tbs[1].tb_len = htole16((uint16_t)(sizeof(struct iwx_cmd_header) + txsize + HeaderLength + pad -
	    IWX_FIRST_TB_SIZE));
	paddr = htole64(data->cmd_paddr + IWX_FIRST_TB_SIZE);
	memcpy(&desc->tbs[1].addr, &paddr, sizeof(paddr));
	if (body) {
		desc->tbs[2].tb_len = htole16((uint16_t)body);
		paddr = htole64(sc->sc_txbuf_dma.paddr + slot * IWX_TX_BUF_SIZE);
		memcpy(&desc->tbs[2].addr, &paddr, sizeof(paddr));
		num_tbs = 3;
	}
	desc->num_tbs = htole16(num_tbs);

	data->used = 1;
	data->failed = 0;
	data->cookie = Cookie;
	iwx_tx_update_byte_tbl(sc, ring, ring->cur, (uint16_t)Length, num_tbs);
	KeMemoryBarrier();

	/* Kick TX ring. */
	ring->queued++;
	ring->cur = (ring->cur + 1) % IWX_TX_RING_COUNT;
	ring->cur_hw = (ring->cur_hw + 1) % sc->max_tfd_queue_size;
	IWX_WRITE(sc, IWX_HBUS_TARG_WRPTR, ring->qid << 16 | ring->cur_hw);
	splx(0);
	return 0;
}

/* The firmware looks after the rates itself, it only has to know which ones there are */
static int
iwx_send_rates(struct iwx_softc *sc)
{
	struct ieee80211_rateset *rs = &sc->sc_node.in_ni.ni_rates;
	struct iwx_tlc_config_cmd_v3 v3;
	struct iwx_tlc_config_cmd_v4 v4;
	uint32_t cmd_id = iwx_cmd_id(IWX_TLC_MNG_CONFIG_CMD, IWX_DATA_PATH_GROUP, 0);
	uint16_t rates = 0;
	int i, idx;

	for (i = 0; i < rs->rs_nrates; i++) {
		idx = iwx_rs_rval2idx(rs->rs_rates[i] & IEEE80211_RATE_VAL);
		if (idx >= 0)
			rates |= 1 << idx;
	}
	if (iwx_lookup_cmd_ver(sc, IWX_DATA_PATH_GROUP, IWX_TLC_MNG_CONFIG_CMD) == 4) {
		memset(&v4, 0, sizeof(v4));
		v4.sta_id = IWX_STATION_ID;
		v4.max_ch_width = IWX_TLC_MNG_CH_WIDTH_20MHZ;
		v4.mode = IWX_TLC_MNG_MODE_NON_HT;
		v4.chains = IWX_TLC_MNG_CHAIN_A_MSK;
		v4.non_ht_rates = htole16(rates);
		v4.max_mpdu_len = htole16(IEEE80211_MAX_LEN);
		return iwx_send_cmd_pdu(sc, cmd_id, IWX_CMD_ASYNC, sizeof(v4), &v4);
	}
	memset(&v3, 0, sizeof(v3));
	v3.sta_id = IWX_STATION_ID;
	v3.max_ch_width = IWX_TLC_MNG_CH_WIDTH_20MHZ;
	v3.mode = IWX_TLC_MNG_MODE_NON_HT;
	v3.chains = IWX_TLC_MNG_CHAIN_A_MSK;
	v3.non_ht_rates = htole16(rates);
	v3.max_mpdu_len = htole16(IEEE80211_MAX_LEN);
	return iwx_send_cmd_pdu(sc, cmd_id, IWX_CMD_ASYNC, sizeof(v3), &v3);
}

void
iwm_port_rate_tick(struct iwx_softc *sc)
{
	UNREFERENCED_PARAMETER(sc);
}

/* Interrupts *****************************************************************/

BOOLEAN
iwm_port_interrupt_pending(struct iwx_softc *sc)
{
	uint32_t cause;

	if (sc->sc_sh == NULL)
		return FALSE;
	/* An MSI-X vector is masked by the device until iwx_intr_msix() is done */
	if (sc->sc_msix)
		return TRUE;
	cause = IWX_READ(sc, IWX_CSR_INT);
	if (cause == 0 || cause == 0xffffffff || !(cause & IWX_READ(sc, IWX_CSR_INT_MASK)))
		return FALSE;
	/* iwx_intr() turns them on again */
	IWX_WRITE(sc, IWX_CSR_INT_MASK, 0);
	return TRUE;
}

void
iwm_port_interrupt(struct iwx_softc *sc)
{
	splnet();
	if (sc->sc_msix) {
		iwx_intr_msix(sc);
		IWX_WRITE(sc, IWX_CSR_MSIX_AUTOMASK_ST_AD, 1);	/* also after an error */
	} else {
		iwx_intr(sc);
	}
	splx(0);
}

void
iwm_port_mask_interrupts(struct iwx_softc *sc)
{
	if (sc->sc_msix) {
		IWX_WRITE(sc, IWX_CSR_MSIX_FH_INT_MASK_AD, ~0);
		IWX_WRITE(sc, IWX_CSR_MSIX_HW_INT_MASK_AD, ~0);
	} else {
		IWX_WRITE(sc, IWX_CSR_INT_MASK, 0);
	}
}

void
iwm_port_unmask_interrupts(struct iwx_softc *sc)
{
	if (sc->sc_msix) {
		IWX_WRITE(sc, IWX_CSR_MSIX_FH_INT_MASK_AD, ~sc->sc_fh_mask);
		IWX_WRITE(sc, IWX_CSR_MSIX_HW_INT_MASK_AD, ~sc->sc_hw_mask);
	} else {
		IWX_WRITE(sc, IWX_CSR_INT_MASK, sc->sc_intmask);
	}
}

/* What the 802.11 layer asks for *********************************************/

BOOLEAN
iwm_port_needs_reset(struct iwx_softc *sc)
{
	return sc->sc_need_reset != 0;
}

BOOLEAN
iwm_port_radio_blocked(struct iwx_softc *sc)
{
	return iwx_check_rfkill(sc) != 0;
}

const struct ieee80211_rateset ieee80211_std_rateset_11a = { 8, { 12, 18, 24, 36, 48, 72, 96, 108 } };
const struct ieee80211_rateset ieee80211_std_rateset_11b = { 4, { 2, 4, 11, 22 } };
const struct ieee80211_rateset ieee80211_std_rateset_11g = { 12, { 2, 4, 11, 22, 12, 18, 24, 36, 48, 72, 96, 108 } };

/* What the driver has to know about the chip and cannot ask it, as in iwx_attach() */
static int
iwx_identify(struct iwx_softc *sc)
{
	const struct iwx_device_cfg *cfg;

	switch (sc->sc_pid) {
	case 0x2723:
		sc->sc_fwname = IWX_CC_A_FW;
		sc->sc_device_family = IWX_DEVICE_FAMILY_22000;
		sc->sc_integrated = 0;
		sc->sc_ltr_delay = IWX_SOC_FLAGS_LTR_APPLY_DELAY_NONE;
		sc->sc_low_latency_xtal = 0;
		sc->sc_xtal_latency = 0;
		sc->sc_tx_with_siso_diversity = 0;
		sc->sc_uhb_supported = 0;
		break;
	case 0x02f0:
	case 0x06f0:
		/* These devices should be QuZ only. */
		if (sc->sc_hw_rev != IWX_CSR_HW_REV_TYPE_QUZ) {
			DbgPrint("%s: unsupported AX201 adapter\n", DEVNAME(sc));
			return ENXIO;
		}
		sc->sc_fwname = IWX_QUZ_A_HR_B_FW;
		sc->sc_device_family = IWX_DEVICE_FAMILY_22000;
		sc->sc_integrated = 1;
		sc->sc_ltr_delay = IWX_SOC_FLAGS_LTR_APPLY_DELAY_200;
		sc->sc_low_latency_xtal = 0;
		sc->sc_xtal_latency = 500;
		sc->sc_tx_with_siso_diversity = 0;
		sc->sc_uhb_supported = 0;
		break;
	case 0xa0f0:
		if (sc->sc_hw_rev == IWX_CSR_HW_REV_TYPE_QU_C0)
			sc->sc_fwname = IWX_QU_C_HR_B_FW;
		else if (sc->sc_hw_rev == IWX_CSR_HW_REV_TYPE_QUZ) {
			uint32_t rf_id = IWX_CSR_HW_RFID_TYPE(sc->sc_hw_rf_id);
			if (rf_id == IWX_CFG_RF_TYPE_JF1 ||
			    rf_id == IWX_CFG_RF_TYPE_JF2)
				sc->sc_fwname = IWX_QUZ_A_JF_B_FW;
			else
				sc->sc_fwname = IWX_QUZ_A_HR_B_FW;
		} else
			sc->sc_fwname = IWX_QU_B_HR_B_FW;
		sc->sc_device_family = IWX_DEVICE_FAMILY_22000;
		sc->sc_integrated = 1;
		sc->sc_ltr_delay = IWX_SOC_FLAGS_LTR_APPLY_DELAY_200;
		sc->sc_low_latency_xtal = 0;
		sc->sc_xtal_latency = 500;
		sc->sc_tx_with_siso_diversity = 0;
		sc->sc_uhb_supported = 0;
		break;
	case 0x34f0:
	case 0x3df0:
	case 0x4df0:
		if (sc->sc_hw_rev == IWX_CSR_HW_REV_TYPE_QU_C0)
			sc->sc_fwname = IWX_QU_C_HR_B_FW;
		else if (sc->sc_hw_rev == IWX_CSR_HW_REV_TYPE_QUZ)
			sc->sc_fwname = IWX_QUZ_A_HR_B_FW;
		else
			sc->sc_fwname = IWX_QU_B_HR_B_FW;
		sc->sc_device_family = IWX_DEVICE_FAMILY_22000;
		sc->sc_integrated = 1;
		sc->sc_ltr_delay = IWX_SOC_FLAGS_LTR_APPLY_DELAY_1820;
		sc->sc_low_latency_xtal = 0;
		sc->sc_xtal_latency = 1820;
		sc->sc_tx_with_siso_diversity = 0;
		sc->sc_uhb_supported = 0;
		break;
	case 0x43f0:
		if (sc->sc_hw_rev == IWX_CSR_HW_REV_TYPE_QU_C0)
			sc->sc_fwname = IWX_QU_C_HR_B_FW;
		else if (sc->sc_hw_rev == IWX_CSR_HW_REV_TYPE_QUZ)
			sc->sc_fwname = IWX_QUZ_A_HR_B_FW;
		else
			sc->sc_fwname = IWX_QU_B_HR_B_FW;
		sc->sc_device_family = IWX_DEVICE_FAMILY_22000;
		sc->sc_integrated = 1;
		sc->sc_ltr_delay = IWX_SOC_FLAGS_LTR_APPLY_DELAY_2500;
		sc->sc_low_latency_xtal = 1;
		sc->sc_xtal_latency = 12000;
		sc->sc_tx_with_siso_diversity = 0;
		sc->sc_uhb_supported = 0;
		break;
	case 0x2725:
	case 0x2726:
	case 0x51f0:
	case 0x7af0:
	case 0x7f70:
	case 0x54f0:
		sc->sc_fwname = IWX_SO_A_GF_A_FW;
		sc->sc_pnvm_name = IWX_SO_A_GF_A_PNVM;
		sc->sc_device_family = IWX_DEVICE_FAMILY_AX210;
		sc->sc_integrated = 0;
		sc->sc_ltr_delay = IWX_SOC_FLAGS_LTR_APPLY_DELAY_NONE;
		sc->sc_low_latency_xtal = 0;
		sc->sc_xtal_latency = 0;
		sc->sc_tx_with_siso_diversity = 0;
		sc->sc_uhb_supported = 1;
		break;
	case 0x7a70:
	case 0x51f1:
		sc->sc_fwname = IWX_SO_A_GF_A_FW;
		sc->sc_pnvm_name = IWX_SO_A_GF_A_PNVM;
		sc->sc_device_family = IWX_DEVICE_FAMILY_AX210;
		sc->sc_integrated = 1;
		sc->sc_ltr_delay = IWX_SOC_FLAGS_LTR_APPLY_DELAY_2500;
		sc->sc_low_latency_xtal = 1;
		sc->sc_xtal_latency = 12000;
		sc->sc_tx_with_siso_diversity = 0;
		sc->sc_uhb_supported = 0;
		sc->sc_imr_enabled = 1;
		break;
	case 0x7e40:
		sc->sc_fwname = IWX_MA_B_GF_A_FW;
		sc->sc_pnvm_name = IWX_MA_B_GF_A_PNVM;
		sc->sc_device_family = IWX_DEVICE_FAMILY_AX210;
		sc->sc_integrated = 1;
		sc->sc_ltr_delay = IWX_SOC_FLAGS_LTR_APPLY_DELAY_NONE;
		sc->sc_low_latency_xtal = 0;
		sc->sc_xtal_latency = 0;
		sc->sc_tx_with_siso_diversity = 0;
		sc->sc_uhb_supported = 1;
		break;
	case 0x7740:
		sc->sc_fwname = IWX_BZ_B_GF_A_FW;
		sc->sc_pnvm_name = IWX_BZ_B_GF_A_PNVM;
		sc->sc_device_family = IWX_DEVICE_FAMILY_BZ;
		sc->sc_integrated = 1;
		sc->sc_ltr_delay = IWX_SOC_FLAGS_LTR_APPLY_DELAY_2500;
		sc->sc_xtal_latency = 12000;
		sc->sc_low_latency_xtal = true;
		sc->sc_tx_with_siso_diversity = 0;
		sc->sc_uhb_supported = 1;
		break;
	default:
		DbgPrint("%s: unknown adapter type\n", DEVNAME(sc));
		return ENXIO;
	}

	cfg = iwx_find_device_cfg(sc);
	if (cfg) {
		sc->sc_fwname = cfg->fw_name;
		sc->sc_pnvm_name = cfg->pnvm_name;
		sc->sc_tx_with_siso_diversity = cfg->tx_with_siso_diversity;
		sc->sc_uhb_supported = cfg->uhb_supported;
		if (cfg->xtal_latency) {
			sc->sc_xtal_latency = cfg->xtal_latency;
			sc->sc_low_latency_xtal = cfg->low_latency_xtal;
		}
	}

	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_BZ)
		sc->mac_addr_from_csr = 0x30;
	else
		sc->mac_addr_from_csr = 0x380;

	if (sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210) {
		sc->sc_umac_prph_offset = 0x300000;
		sc->max_tfd_queue_size = IWX_TFD_QUEUE_SIZE_MAX_GEN3;
	} else
		sc->max_tfd_queue_size = IWX_TFD_QUEUE_SIZE_MAX;

	if (iwx_apm_init(sc) == 0 && iwx_nic_lock(sc)) {
		iwx_get_crf_id(sc);
		iwx_nic_unlock(sc);
		iwx_apm_stop(sc);
	}
	return 0;
}

/* Offset of a PCI capability, or 0 */
static UCHAR
iwx_find_capability(struct iwx_softc *sc, UCHAR id)
{
	ULONG value;
	UCHAR cap = (UCHAR)(IwmPciRead(sc, 0x34) & 0xfc);
	int i;

	for (i = 0; cap >= 0x40 && i < 48; i++) {
		value = IwmPciRead(sc, cap);
		if ((value & 0xff) == id)
			return cap;
		cap = (UCHAR)((value >> 8) & 0xfc);
	}
	return 0;
}

static int
iwx_do_attach(struct iwx_softc *sc, USHORT DeviceId)
{
	struct ieee80211com *ic = &sc->sc_ic;
	ULONG value;
	UCHAR cap;
	int i, err;

	sc->sc_pid = DeviceId;
	sc->sc_cap_off = iwx_find_capability(sc, 0x10);	/* PCI Express */
	if (!sc->sc_cap_off)
		return ENXIO;
	/* The bus driver has set up the interrupt by now, MSI-X if it can */
	cap = iwx_find_capability(sc, 0x11);
	if (cap && (IwmPciRead(sc, cap) & 0x80000000))
		sc->sc_msix = 1;

	/*
	 * We disable the RETRY_TIMEOUT register (0x41) to keep
	 * PCI Tx retries from interfering with C3 CPU state.
	 */
	value = IwmPciRead(sc, 0x40);
	IwmPciWrite(sc, 0x40, value & ~0xff00);

	sc->sc_hw_rev = IWX_READ(sc, IWX_CSR_HW_REV);
	if ((uint32_t)sc->sc_hw_rev == 0xffffffff)
		return ENXIO;
	sc->sc_hw_rf_id = IWX_READ(sc, IWX_CSR_HW_RF_ID);
	DbgPrint("IWXWIFI: device %04x hw %x rf %x msix %d\n", DeviceId, sc->sc_hw_rev, sc->sc_hw_rf_id, sc->sc_msix);
	/* The step is kept where older chips have it */
	sc->sc_hw_rev = (sc->sc_hw_rev & 0xfff0) | (IWX_CSR_HW_REV_STEP(sc->sc_hw_rev << 2) << 2);

	/* Clear pending interrupts. */
	IWX_WRITE(sc, IWX_CSR_INT_MASK, 0);
	IWX_WRITE(sc, IWX_CSR_INT, ~0);
	IWX_WRITE(sc, IWX_CSR_FH_INT_STATUS, ~0);

	err = iwx_identify(sc);
	if (err)
		return err;

	/* The tables have to be there before the device is started */
	err = iwx_dma_contig_alloc(sc, &sc->ctxt_info_dma, sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210 ?
	    sizeof(struct iwx_context_info_gen3) : sizeof(struct iwx_context_info), 0);
	if (!err && sc->sc_device_family >= IWX_DEVICE_FAMILY_AX210) {
		err = iwx_dma_contig_alloc(sc, &sc->prph_scratch_dma, sizeof(struct iwx_prph_scratch), 0);
		/* The second half is given to the device for indices nobody reads */
		if (!err)
			err = iwx_dma_contig_alloc(sc, &sc->prph_info_dma, PAGE_SIZE, 0);
	}
	if (!err)
		err = iwx_dma_contig_alloc(sc, &sc->ict_dma, IWX_ICT_SIZE, 1 << IWX_ICT_PADDR_SHIFT);
	if (!err)
		err = iwx_dma_contig_alloc(sc, &sc->sc_txbuf_dma, IWX_TX_BUFS * IWX_TX_BUF_SIZE, 16);
	if (!err)
		err = iwx_dma_contig_alloc(sc, &sc->sc_bigcmd_dma, 8192, 64);
	for (i = 0; !err && i < nitems(sc->txq); i++)
		err = iwx_alloc_tx_ring(sc, &sc->txq[i], i);
	if (!err)
		err = iwx_alloc_rx_ring(sc, &sc->rxq);
	if (err)
		return err;

	ic->ic_if.if_softc = sc;
	ic->ic_opmode = IEEE80211_M_STA;
	ic->ic_state = IEEE80211_S_INIT;
	ic->ic_bss = &sc->sc_node.in_ni;
	ic->ic_bss->ni_ic = ic;
	ic->ic_ibss_chan = &ic->ic_channels[1];
	ic->ic_sup_rates[IEEE80211_MODE_11A] = ieee80211_std_rateset_11a;
	ic->ic_sup_rates[IEEE80211_MODE_11B] = ieee80211_std_rateset_11b;
	ic->ic_sup_rates[IEEE80211_MODE_11G] = ieee80211_std_rateset_11g;
	ic->ic_edca_ac[EDCA_AC_BE] = (struct ieee80211_edca_ac_params){ 4, 10, 3, 0 };
	ic->ic_edca_ac[EDCA_AC_BK] = (struct ieee80211_edca_ac_params){ 4, 10, 7, 0 };
	ic->ic_edca_ac[EDCA_AC_VI] = (struct ieee80211_edca_ac_params){ 3, 4, 2, 94 };
	ic->ic_edca_ac[EDCA_AC_VO] = (struct ieee80211_edca_ac_params){ 2, 3, 2, 47 };
	for (i = 0; i < nitems(sc->sc_phyctxt); i++) {
		sc->sc_phyctxt[i].id = (uint16_t)i;
		sc->sc_phyctxt[i].sco = IEEE80211_HTOP0_SCO_SCN;
		sc->sc_phyctxt[i].vht_chan_width = IEEE80211_VHTOP0_CHAN_WIDTH_HT;
	}

	/* The first start only reads the address and the channels of the card */
	err = iwx_read_firmware(sc);
	if (err)
		return err;
	err = iwx_start_hw(sc);
	if (err)
		return err;
	err = iwx_run_init_mvm_ucode(sc, 1);
	splnet();
	iwx_stop_device(sc);
	splx(0);
	if (err)
		return err;
	sc->attached = 1;
	DbgPrint("IWXWIFI: revision 0x%x firmware %s pnvm %08x\n", sc->sc_hw_rev & IWX_CSR_HW_REV_TYPE_MSK,
	    sc->sc_fwver, sc->sc_pnvm_ver);
	return 0;
}

int
iwm_port_attach(struct iwx_softc *sc, USHORT DeviceId)
{
	int err = iwx_do_attach(sc, DeviceId);

	DbgPrint("IWXWIFI: setup result %d\n", err);
	iwx_log_save();
	return err;
}

void
iwm_port_detach(struct iwx_softc *sc)
{
	int i;

	for (i = 0; i < nitems(sc->txq); i++) {
		iwx_dma_contig_free(&sc->txq[i].desc_dma);
		iwx_dma_contig_free(&sc->txq[i].cmd_dma);
		iwx_dma_contig_free(&sc->txq[i].bc_tbl);
	}
	iwx_free_rx_ring(sc, &sc->rxq);
	iwx_ctxt_info_free_fw_img(sc);
	iwx_ctxt_info_free_paging(sc);
	iwx_dma_contig_free(&sc->pnvm_dma);
	for (i = 0; i < sc->pnvm_segs; i++)
		iwx_dma_contig_free(&sc->pnvm_seg_dma[i]);
	iwx_dma_contig_free(&sc->iml_dma);
	iwx_dma_contig_free(&sc->sc_bigcmd_dma);
	iwx_dma_contig_free(&sc->sc_txbuf_dma);
	iwx_dma_contig_free(&sc->ict_dma);
	iwx_dma_contig_free(&sc->prph_info_dma);
	iwx_dma_contig_free(&sc->prph_scratch_dma);
	iwx_dma_contig_free(&sc->ctxt_info_dma);
	if (sc->sc_fw.fw_rawdata != NULL)
		iwx_fw_info_free(&sc->sc_fw);
}

static int
iwx_do_start(struct iwx_softc *sc)
{
	int err;

	err = iwx_start_hw(sc);
	if (err)
		return err;
	sc->sc_need_reset = 0;
	sc->sc_flags &= ~(IWX_FLAG_SCANNING | IWX_FLAG_MAC_ACTIVE | IWX_FLAG_BINDING_ACTIVE | IWX_FLAG_STA_ACTIVE |
	    IWX_FLAG_TE_ACTIVE | IWX_FLAG_HW_ERR | IWX_FLAG_TXFLUSH | IWX_FLAG_SHUTDOWN | IWX_FLAG_PHY_ACTIVE);
	err = iwx_init_hw(sc);
	if (err) {
		splnet();
		iwx_stop_device(sc);
		splx(0);
		return err;
	}
	sc->sc_ic.ic_state = IEEE80211_S_SCAN;
	return 0;
}

int
iwm_port_start(struct iwx_softc *sc)
{
	int err = iwx_do_start(sc);

	DbgPrint("IWXWIFI: start result %d\n", err);
	iwx_log_save();
	return err;
}

void
iwm_port_stop(struct iwx_softc *sc)
{
	int i;

	splnet();
	sc->sc_generation++;	/* nobody may wait for this firmware any more */
	sc->sc_ic.ic_state = IEEE80211_S_INIT;
	for (i = 0; i < IWX_TX_RING_COUNT && sc->txq[IWX_DQA_CMD_QUEUE].desc != NULL; i++)
		wakeup(&sc->txq[IWX_DQA_CMD_QUEUE].desc[i]);
	sc->sc_flags &= ~IWX_FLAG_STA_ACTIVE;	/* no more frames */
	iwx_stop_device(sc);
	sc->sc_node.in_ni.ni_chan = NULL;
	sc->sc_flags &= ~(IWX_FLAG_SCANNING | IWX_FLAG_MAC_ACTIVE | IWX_FLAG_BINDING_ACTIVE | IWX_FLAG_STA_ACTIVE |
	    IWX_FLAG_TE_ACTIVE | IWX_FLAG_TXFLUSH | IWX_FLAG_PHY_ACTIVE);
	splx(0);
}

static int
iwx_do_scan(struct iwx_softc *sc, const UCHAR *Ssid, UCHAR SsidLength, const volatile BOOLEAN *Cancel)
{
	struct ieee80211com *ic = &sc->sc_ic;
	int err, wait;

	splnet();
	ic->ic_des_esslen = MIN(SsidLength, sizeof(ic->ic_des_essid));
	if (ic->ic_des_esslen)
		memcpy(ic->ic_des_essid, Ssid, ic->ic_des_esslen);
	/* Set before the command, a short scan could end before it returns */
	sc->sc_flags |= IWX_FLAG_SCANNING;
	err = iwx_initiate_scan(sc, 0);
	for (wait = 0; !err && wait < 60 && (sc->sc_flags & IWX_FLAG_SCANNING) && !*Cancel && !sc->sc_need_reset; wait++)
		tsleep_nsec(&sc->sc_flags, 0, "iwmscan", MSEC_TO_NSEC(200));
	if (!err && (sc->sc_flags & IWX_FLAG_SCANNING)) {
		err = ETIMEDOUT;
		sc->sc_need_reset = 1;
	}
	sc->sc_flags &= ~IWX_FLAG_SCANNING;
	splx(0);
	return err;
}

int
iwm_port_scan(struct iwx_softc *sc, const UCHAR *Ssid, UCHAR SsidLength, const volatile BOOLEAN *Cancel)
{
	static int LastScan = -1;
	int err = iwx_do_scan(sc, Ssid, SsidLength, Cancel);

	/* There are many scans */
	if (err != LastScan)
		DbgPrint("IWXWIFI: scan result %d\n", err);
	LastScan = err;
	iwx_log_save();
	return err;
}

static int
iwx_do_join(struct iwx_softc *sc, const IWM_JOIN *Join)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwx_node *in = &sc->sc_node;
	struct ieee80211_node *ni = &in->in_ni;
	int err, i;

	if (Join->Channel == 0 || Join->Channel > IEEE80211_CHAN_MAX || !ic->ic_channels[Join->Channel].ic_flags)
		return EINVAL;

	splnet();
	memset(in, 0, sizeof(*in));
	ni->ni_ic = ic;
	ni->ni_chan = &ic->ic_channels[Join->Channel];
	ni->ni_intval = Join->BeaconInterval ? Join->BeaconInterval : 100;
	ni->ni_flags = Join->Qos ? IEEE80211_NODE_QOS : 0;
	IEEE80211_ADDR_COPY(ni->ni_macaddr, Join->Bssid);

	/* Rates both sides know, slowest first */
	for (i = 0; i < iwx_rate_count; i++) {
		int j;

		if (iwx_rates[i].plcp == IWX_RATE_INVM_PLCP ||
		    (IEEE80211_IS_CHAN_5GHZ(ni->ni_chan) && i < 4 /* OFDM */))
			continue;
		for (j = 0; j < Join->RateCount; j++) {
			if ((Join->Rates[j] & IEEE80211_RATE_VAL) == iwx_rates[i].rate &&
			    ni->ni_rates.rs_nrates < IEEE80211_RATE_MAXSIZE) {
				ni->ni_rates.rs_rates[ni->ni_rates.rs_nrates++] = Join->Rates[j];
				break;
			}
		}
	}
	if (!ni->ni_rates.rs_nrates)
		ni->ni_rates = ic->ic_sup_rates[IEEE80211_IS_CHAN_5GHZ(ni->ni_chan) ?
		    IEEE80211_MODE_11A : IEEE80211_MODE_11B];
	sc->sc_last_seq = 0xffff;

	ic->ic_flags = 0;
	if (Join->Capability & 0x0020)
		ic->ic_flags |= IEEE80211_F_SHPREAMBLE;
	if ((Join->Capability & 0x0400) || IEEE80211_IS_CHAN_5GHZ(ni->ni_chan))
		ic->ic_flags |= IEEE80211_F_SHSLOT;
	if (Join->Protection)
		ic->ic_flags |= IEEE80211_F_USEPROT;

	err = iwx_auth(sc);
	if (err) {
		ni->ni_chan = NULL;
		sc->sc_need_reset = 1;
	} else {
		ic->ic_state = IEEE80211_S_AUTH;
	}
	splx(0);
	return err;
}

int
iwm_port_join(struct iwx_softc *sc, const IWM_JOIN *Join)
{
	int err = iwx_do_join(sc, Join);

	DbgPrint("IWXWIFI: join on channel %u result %d\n", Join->Channel, err);
	iwx_log_save();
	return err;
}

/* Stay on the channel for another try to join */
void
iwm_port_protect(struct iwx_softc *sc)
{
	struct iwx_node *in = &sc->sc_node;

	splnet();
	if ((sc->sc_flags & (IWX_FLAG_MAC_ACTIVE | IWX_FLAG_TE_ACTIVE)) == IWX_FLAG_MAC_ACTIVE)
		iwx_schedule_session_protection(sc, in, in->in_ni.ni_intval * 9);
	splx(0);
}

static int
iwx_do_associated(struct iwx_softc *sc, USHORT AssociationId)
{
	struct iwx_node *in = &sc->sc_node;
	struct ieee80211_node *ni = &in->in_ni;
	int err, wait;

	splnet();
	/* The firmware needs the timing of the beacons */
	for (wait = 0; wait < 5 && !ni->ni_dtimperiod; wait++)
		tsleep_nsec(&ni->ni_dtimperiod, 0, "iwmbcn", MSEC_TO_NSEC(100));

	ni->ni_associd = AssociationId;
	err = iwx_add_sta_cmd(sc, in, 1);
	if (!err)
		err = iwx_mac_ctxt_cmd(sc, in, IWX_FW_CTXT_ACTION_MODIFY, 1);
	if (!err)
		err = iwx_sf_config(sc, IWX_SF_FULL_ON);
	if (!err)
		err = iwx_allow_mcast(sc);
	if (!err)
		err = iwx_set_pslevel(sc, 0, 0, 1);
	if (!err)
		err = iwx_send_rates(sc);
	if (!err) {
		sc->sc_ic.ic_state = IEEE80211_S_RUN;
	} else {
		sc->sc_need_reset = 1;
	}
	splx(0);
	return err;
}

int
iwm_port_associated(struct iwx_softc *sc, USHORT AssociationId)
{
	int err = iwx_do_associated(sc, AssociationId);

	DbgPrint("IWXWIFI: associated, result %d\n", err);
	iwx_log_save();
	return err;
}

int
iwm_port_leave(struct iwx_softc *sc)
{
	struct iwx_node *in = &sc->sc_node;
	int err = 0;

	splnet();
	if (sc->sc_need_reset || in->in_ni.ni_chan == NULL) {
		splx(0);
		return 0;	/* the reset clears everything */
	}
	if (sc->sc_ic.ic_state == IEEE80211_S_RUN) {
		err = iwx_flush_sta(sc, in);
		if (!err)
			err = iwx_sf_config(sc, IWX_SF_INIT_OFF);
		if (!err)
			iwx_disable_beacon_filter(sc);
		if (!err)
			err = iwx_mac_ctxt_cmd(sc, in, IWX_FW_CTXT_ACTION_MODIFY, 0);
	}
	if (!err)
		err = iwx_deauth(sc);
	if (err)
		sc->sc_need_reset = 1;
	in->in_ni.ni_chan = NULL;
	sc->sc_ic.ic_state = IEEE80211_S_SCAN;
	splx(0);
	return err;
}

void
iwm_port_lock(void)
{
	splnet();
}

void
iwm_port_unlock(void)
{
	splx(0);
}

struct iwx_softc *
iwm_port_create(void *Adapter, void *Registers, void *Context)
{
	struct iwx_softc *sc = IwmAlloc(sizeof(*sc));

	if (sc != NULL) {
		sc->sc_adapter = Adapter;
		sc->sc_sh = Registers;
		sc->sc_context = Context;
	}
	return sc;
}

void
iwm_port_destroy(struct iwx_softc *sc)
{
	IwmFree(sc);
}

void *
iwm_port_context(struct iwx_softc *sc)
{
	return sc->sc_context;
}

void
iwm_port_get_address(struct iwx_softc *sc, UCHAR *Address)
{
	memcpy(Address, sc->sc_nvm.hw_addr, ETHER_ADDR_LEN);
	memcpy(sc->sc_ic.ic_myaddr, sc->sc_nvm.hw_addr, ETHER_ADDR_LEN);
}

BOOLEAN
iwm_port_has_5ghz(struct iwx_softc *sc)
{
	return sc->sc_nvm.sku_cap_band_52GHz_enable != 0;
}
