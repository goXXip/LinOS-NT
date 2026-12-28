/*
 * PROJECT:     LinOS NT Intel Wireless Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Rings, frames and commands of the hardware code, and the calls the 802.11 layer uses
 * COPYRIGHT:   Copyright 2026 LinOS Team
 *              Parts follow the OpenBSD iwm(4) driver, see iwm_hw.c for its authors and terms
 */

#include "iwm_hw.h"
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
iwm_dma_contig_alloc(struct iwm_softc *sc, struct iwm_dma_info *dma, bus_size_t size, bus_size_t alignment)
{
    NDIS_PHYSICAL_ADDRESS Physical;
    ULONG Depth;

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
iwm_dma_contig_free(struct iwm_dma_info *dma)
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
iwm_alloc_rx_ring(struct iwm_softc *sc, struct iwm_rx_ring *ring)
{
    int count = sc->sc_mqrx_supported ? IWM_RX_MQ_RING_COUNT : IWM_RX_RING_COUNT;
    size_t descsz = sc->sc_mqrx_supported ? sizeof(uint64_t) : sizeof(uint32_t);
    int i, err;

    ring->cur = 0;
    err = iwm_dma_contig_alloc(sc, &ring->free_desc_dma, count * descsz, 256);
    if (err)
        return err;
    ring->desc = ring->free_desc_dma.vaddr;
    err = iwm_dma_contig_alloc(sc, &ring->stat_dma, sizeof(*ring->stat), 16);
    if (err)
        return err;
    ring->stat = ring->stat_dma.vaddr;
    if (sc->sc_mqrx_supported)
    {
        err = iwm_dma_contig_alloc(sc, &ring->used_desc_dma, count * sizeof(uint32_t), 256);
        if (err)
            return err;
    }

    /* Frames are copied out of the buffers, so each buffer keeps its place in the ring */
    for (i = 0; i < count; i++)
    {
        struct iwm_dma_info *chunk = &sc->sc_rxbuf_dma[i / IWM_RX_CHUNK_BUFS];
        struct iwm_rx_data *data = &ring->data[i];

        if (i % IWM_RX_CHUNK_BUFS == 0)
        {
            err = iwm_dma_contig_alloc(sc, chunk, IWM_RX_CHUNK_BUFS * IWM_RBUF_SIZE, 4096);
            if (err)
                return err;
        }
        data->vaddr = (uint8_t *)chunk->vaddr + (i % IWM_RX_CHUNK_BUFS) * IWM_RBUF_SIZE;
        data->paddr = chunk->paddr + (i % IWM_RX_CHUNK_BUFS) * IWM_RBUF_SIZE;
        if (sc->sc_mqrx_supported)
            ((uint64_t *)ring->desc)[i] = htole64(data->paddr);
        else
            ((uint32_t *)ring->desc)[i] = htole32((uint32_t)(data->paddr >> 8));
    }
    return 0;
}

static void
iwm_free_rx_ring(struct iwm_softc *sc, struct iwm_rx_ring *ring)
{
    int i;

    for (i = 0; i < IWM_RX_CHUNKS; i++)
        iwm_dma_contig_free(&sc->sc_rxbuf_dma[i]);
    iwm_dma_contig_free(&ring->free_desc_dma);
    iwm_dma_contig_free(&ring->stat_dma);
    iwm_dma_contig_free(&ring->used_desc_dma);
}

static int
iwm_alloc_tx_ring(struct iwm_softc *sc, struct iwm_tx_ring *ring, int qid)
{
    bus_addr_t paddr;
    int i, err;

    ring->qid = qid;
    ring->queued = ring->cur = ring->tail = 0;
    err = iwm_dma_contig_alloc(sc, &ring->desc_dma, IWM_TX_RING_COUNT * sizeof(struct iwm_tfd), 256);
    if (err)
        return err;
    ring->desc = ring->desc_dma.vaddr;

    /* Queues above are never used, but the firmware is given their addresses. Block ack queues neither. */
    if (qid >= IWM_FIRST_AGG_TX_QUEUE)
        return 0;

    err = iwm_dma_contig_alloc(sc, &ring->cmd_dma, IWM_TX_RING_COUNT * sizeof(struct iwm_device_cmd), 4);
    if (err)
        return err;
    ring->cmd = ring->cmd_dma.vaddr;
    paddr = ring->cmd_dma.paddr;
    for (i = 0; i < IWM_TX_RING_COUNT; i++)
    {
        struct iwm_tx_data *data = &ring->data[i];

        data->cmd_paddr = paddr;
        data->scratch_paddr = paddr + sizeof(struct iwm_cmd_header) + offsetof(struct iwm_tx_cmd, scratch);
        paddr += sizeof(struct iwm_device_cmd);
    }
    return 0;
}

static void
iwm_txd_done(struct iwm_softc *sc, struct iwm_tx_data *txd, int ok)
{
    void *cookie = txd->cookie;

    txd->cookie = NULL;
    txd->used = 0;
    if (cookie)
        iwm_port_sent(sc, cookie, ok);
}

void
iwm_reset_tx_ring(struct iwm_softc *sc, struct iwm_tx_ring *ring)
{
    int i;

    splnet();
    for (i = 0; i < IWM_TX_RING_COUNT; i++)
    {
        if (ring->data[i].used)
            iwm_txd_done(sc, &ring->data[i], 0);
        if (ring->data[i].big)
        {
            ring->data[i].big = 0;
            sc->sc_bigcmd_busy = 0;
        }
    }
    if (ring->desc)
        memset(ring->desc, 0, ring->desc_dma.size);
    sc->qfullmsk &= ~(1u << ring->qid);
    sc->qenablemsk &= ~(1u << ring->qid);
    /* 7000 family NICs are locked while commands are in progress. */
    if (ring->qid == sc->cmdqid && ring->queued > 0 && sc->sc_device_family == IWM_DEVICE_FAMILY_7000)
        iwm_nic_unlock(sc);
    ring->queued = ring->cur = ring->tail = 0;
    splx(0);
}

/* The interrupt cause table saves reads, but not on a line that other devices share */
void
iwm_ict_reset(struct iwm_softc *sc)
{
    iwm_disable_interrupts(sc);
    sc->sc_flags &= ~IWM_FLAG_USE_ICT;
    IWM_WRITE(sc, IWM_CSR_INT, ~0);
    iwm_enable_interrupts(sc);
}

void
iwm_msix_off(struct iwm_softc *sc)
{
    /* Newer chips default to MSIX. */
    if (sc->sc_mqrx_supported && iwm_nic_lock(sc))
    {
        iwm_write_prph(sc, IWM_UREG_CHICK, IWM_UREG_CHICK_MSI_ENABLE);
        iwm_nic_unlock(sc);
    }
}

int
iwm_mimo_enabled(struct iwm_softc *sc)
{
    UNREFERENCED_PARAMETER(sc);
    return 0;
}

uint8_t
iwm_get_vht_ctrl_pos(struct ieee80211com *ic, struct ieee80211_channel *chan)
{
    UNREFERENCED_PARAMETER(ic);
    UNREFERENCED_PARAMETER(chan);
    return IWM_PHY_VHT_CTRL_POS_1_BELOW;
}

/* Commands *******************************************************************/


int
iwm_send_cmd(struct iwm_softc *sc, struct iwm_host_cmd *hcmd)
{
	struct iwm_tx_ring *ring = &sc->txq[sc->cmdqid];
	struct iwm_tfd *desc;
	struct iwm_tx_data *txdata;
	struct iwm_device_cmd *cmd;
	bus_addr_t paddr;
	uint32_t addr_lo;
	int err = 0, i, paylen, off, s;
	int idx, code, async, group_id;
	size_t hdrlen, datasz;
	uint8_t *data;
	int generation = sc->sc_generation;

	code = hcmd->id;
	async = hcmd->flags & IWM_CMD_ASYNC;
	idx = ring->cur;

	for (i = 0, paylen = 0; i < nitems(hcmd->len); i++) {
		paylen += hcmd->len[i];
	}

	/* If this command waits for a response, allocate response buffer. */
	hcmd->resp_pkt = NULL;
	if (hcmd->flags & IWM_CMD_WANT_RESP) {
		uint8_t *resp_buf;
		KASSERT(!async);
		KASSERT(hcmd->resp_pkt_len >= sizeof(struct iwm_rx_packet));
		KASSERT(hcmd->resp_pkt_len <= IWM_CMD_RESP_MAX);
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

	group_id = iwm_cmd_groupid(code);
	if (group_id != 0) {
		hdrlen = sizeof(cmd->hdr_wide);
		datasz = sizeof(cmd->data_wide);
	} else {
		hdrlen = sizeof(cmd->hdr);
		datasz = sizeof(cmd->data);
	}

	if (paylen > datasz) {
		/* Command is too large to fit in pre-allocated space. */
		size_t totlen = hdrlen + paylen;
		if (paylen > IWM_MAX_CMD_PAYLOAD_SIZE) {
			DbgPrint("%s: firmware command too long (%Iu bytes)\n",
			    DEVNAME(sc), totlen);
			err = EINVAL;
			goto out;
		}
		if (sc->sc_bigcmd_busy || totlen > sc->sc_bigcmd_dma.size) {
			err = EBUSY;
			goto out;
		}
		sc->sc_bigcmd_busy = 1;	/* until iwm_cmd_done() */
		txdata->big = 1;
		cmd = sc->sc_bigcmd_dma.vaddr;
		paddr = sc->sc_bigcmd_dma.paddr;
	} else {
		cmd = &ring->cmd[idx];
		paddr = txdata->cmd_paddr;
	}

	if (group_id != 0) {
		cmd->hdr_wide.opcode = iwm_cmd_opcode(code);
		cmd->hdr_wide.group_id = group_id;
		cmd->hdr_wide.qid = ring->qid;
		cmd->hdr_wide.idx = idx;
		cmd->hdr_wide.length = htole16(paylen);
		cmd->hdr_wide.version = iwm_cmd_version(code);
		data = cmd->data_wide;
	} else {
		cmd->hdr.code = code;
		cmd->hdr.flags = 0;
		cmd->hdr.qid = ring->qid;
		cmd->hdr.idx = idx;
		data = cmd->data;
	}

	for (i = 0, off = 0; i < nitems(hcmd->data); i++) {
		if (hcmd->len[i] == 0)
			continue;
		memcpy(data + off, hcmd->data[i], hcmd->len[i]);
		off += hcmd->len[i];
	}
	KASSERT(off == paylen);

	/* lo field is not aligned */
	addr_lo = htole32((uint32_t)paddr);
	memcpy(&desc->tbs[0].lo, &addr_lo, sizeof(uint32_t));
	desc->tbs[0].hi_n_len  = htole16(iwm_get_dma_hi_addr(paddr)
	    | ((hdrlen + paylen) << 4));
	desc->num_tbs = 1;

	/*
	 * Wake up the NIC to make sure that the firmware will see the host
	 * command - we will let the NIC sleep once all the host commands
	 * returned. This needs to be done only on 7000 family NICs.
	 */
	if (sc->sc_device_family == IWM_DEVICE_FAMILY_7000) {
		if (ring->queued == 0 && !iwm_nic_lock(sc)) {
			if (txdata->big) {
				txdata->big = 0;
				sc->sc_bigcmd_busy = 0;
			}
			err = EBUSY;
			goto out;
		}
	}

	iwm_update_sched(sc, ring->qid, ring->cur, 0, 0);

	/* Kick command ring. */
	ring->queued++;
	ring->cur = (ring->cur + 1) % IWM_TX_RING_COUNT;
	IWM_WRITE(sc, IWM_HBUS_TARG_WRPTR, ring->qid << 8 | ring->cur);

	if (!async) {
		err = tsleep_nsec(desc, PCATCH, "iwmcmd", SEC_TO_NSEC(1));
		if (err == 0) {
			/* if hardware is no longer up, return error */
			if (generation != sc->sc_generation) {
				err = ENXIO;
				goto out;
			}

			/* Response buffer will be freed in iwm_free_resp(). */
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
	if (err && !async)
		DbgPrint("IWMWIFI: command 0x%x failed (error %d)\n", code, err);
	splx(s);

	return err;
}


static void
iwm_cmd_done(struct iwm_softc *sc, int qid, int idx, int code)
{
	struct iwm_tx_ring *ring = &sc->txq[sc->cmdqid];
	struct iwm_tx_data *data;

	if (qid != sc->cmdqid) {
		return;	/* Not a command ack. */
	}

	data = &ring->data[idx];

	if (data->big) {
		data->big = 0;
		sc->sc_bigcmd_busy = 0;
	}
	wakeup(&ring->desc[idx]);

	if (ring->queued == 0) {
		DPRINTF(("%s: unexpected firmware response to command 0x%x\n",
		    DEVNAME(sc), code));
	} else if (--ring->queued == 0) {
		/* 
		 * 7000 family NICs are locked while commands are in progress.
		 * All commands are now done so we may unlock the NIC again.
		 */
		if (sc->sc_device_family == IWM_DEVICE_FAMILY_7000)
			iwm_nic_unlock(sc);
	}
}

/* Receive ********************************************************************/

static void
iwm_rx_deliver(struct iwm_softc *sc, uint8_t *frame, uint32_t len, int rssi, int channel, uint32_t device_time)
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

static void
iwm_rx_mpdu(struct iwm_softc *sc, uint8_t *pktdata, size_t maxlen)
{
	struct iwm_rx_phy_info *phy_info = &sc->sc_last_phy_info;
	struct iwm_rx_mpdu_res_start *rx_res = (void *)pktdata;
	uint32_t len = le16toh(rx_res->byte_count), status;

	if (maxlen < sizeof(*rx_res) + sizeof(status) ||
	    len > maxlen - sizeof(*rx_res) - sizeof(status) ||
	    phy_info->cfg_phy_cnt > 20)
		return;
	memcpy(&status, pktdata + sizeof(*rx_res) + len, sizeof(status));
	if (!(status & IWM_RX_MPDU_RES_STATUS_CRC_OK) ||
	    !(status & IWM_RX_MPDU_RES_STATUS_OVERRUN_OK))
		return;
	iwm_rx_deliver(sc, pktdata + sizeof(*rx_res), len,
	    iwm_get_signal_strength(sc, phy_info), le16toh(phy_info->channel),
	    le32toh(phy_info->system_timestamp));
}

static uint32_t
iwm_header_length(const uint8_t *frame)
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
iwm_rx_mpdu_mq(struct iwm_softc *sc, uint8_t *pktdata, size_t maxlen)
{
	struct iwm_rx_mpdu_desc *desc = (void *)pktdata;
	uint32_t len, hdrlen;
	uint8_t *frame;

	if (maxlen < sizeof(*desc))
		return;
	if (!(desc->status & htole16(IWM_RX_MPDU_RES_STATUS_CRC_OK)) ||
	    !(desc->status & htole16(IWM_RX_MPDU_RES_STATUS_OVERRUN_OK)))
		return;
	len = le16toh(desc->mpdu_len);
	if (len < 10 || len > maxlen - sizeof(*desc))
		return;
	frame = pktdata + sizeof(*desc);

	/* Account for padding following the frame header. */
	if (desc->mac_flags2 & IWM_RX_MPDU_MFLG2_PAD) {
		hdrlen = iwm_header_length(frame);
		if ((le16toh(desc->status) &
		    IWM_RX_MPDU_RES_STATUS_SEC_ENC_MSK) ==
		    IWM_RX_MPDU_RES_STATUS_SEC_CCM_ENC)
			hdrlen += 8;	/* Padding is inserted after the IV. */
		if (len < hdrlen + 2)
			return;
		memmove(frame + 2, frame, hdrlen);
		frame += 2;
		len -= 2;
	}
	iwm_rx_deliver(sc, frame, len, iwm_rxmq_get_signal_strength(sc, desc),
	    desc->v1.channel, le32toh(desc->v1.gp2_on_air_rise));
}

static void
iwm_rx_tx_cmd(struct iwm_softc *sc, struct iwm_rx_packet *pkt)
{
	int idx = pkt->hdr.idx, qid = pkt->hdr.qid;
	struct iwm_tx_ring *ring;
	struct iwm_tx_resp *tx_resp = (void *)pkt->data;
	uint32_t ssn, len = iwm_rx_packet_len(pkt);
	int status, ok;

	if (sizeof(*tx_resp) > len || qid >= IWM_FIRST_AGG_TX_QUEUE ||
	    tx_resp->frame_count != 1)
		return;
	if (sizeof(*tx_resp) + sizeof(ssn) + sizeof(tx_resp->status) > len)
		return;

	ring = &sc->txq[qid];
	if (!ring->data[idx].used)
		return;

	status = le16toh(tx_resp->status.status) & IWM_TX_STATUS_MSK;
	ok = status == IWM_TX_STATUS_SUCCESS ||
	    status == IWM_TX_STATUS_DIRECT_DONE;
	if (ring->data[idx].data &&
	    ring->data[idx].txrate == sc->sc_node.in_ni.ni_txrate) {
		sc->sc_tx_count++;
		if (!ok || tx_resp->failure_frame > 0)
			sc->sc_tx_retries++;
	}

	/* Only frames before the firmware's starting sequence number are done. */
	memcpy(&ssn, (uint8_t *)&tx_resp->status + sizeof(tx_resp->status),
	    sizeof(ssn));
	ssn = IWM_AGG_SSN_TO_TXQ_IDX(le32toh(ssn) & 0xfff);
	while (ring->tail != (int)ssn && ring->queued > 0) {
		struct iwm_tx_data *txd = &ring->data[ring->tail];

		if (txd->used) {
			iwm_reset_sched(sc, ring->qid, ring->tail,
			    IWM_STATION_ID);
			iwm_txd_done(sc, txd, ring->tail != idx || ok);
			ring->queued--;
		}
		ring->tail = (ring->tail + 1) % IWM_TX_RING_COUNT;
	}
	wakeup(ring);
}

#define SYNC_RESP_STRUCT(_var_, _pkt_) ((_var_) = (void *)((_pkt_) + 1))
#define ADVANCE_RXQ(sc) (sc->rxq.cur = (sc->rxq.cur + 1) % count)


static void
iwm_rx_pkt(struct iwm_softc *sc, struct iwm_rx_data *data)
{
	struct iwm_rx_packet *pkt;
	uint32_t offset = 0, len;
	const size_t minsz = sizeof(pkt->len_n_flags) + sizeof(pkt->hdr);
	int qid, idx, code, handled = 1;

	bus_dmamap_sync(sc->sc_dmat, data->map, 0, IWM_RBUF_SIZE,
	    BUS_DMASYNC_POSTREAD);

	while (offset + minsz < IWM_RBUF_SIZE) {
		pkt = (struct iwm_rx_packet *)(data->vaddr + offset);
		qid = pkt->hdr.qid;
		idx = pkt->hdr.idx;

		code = IWM_WIDE_ID(pkt->hdr.flags, pkt->hdr.code);

		if (!iwm_rx_pkt_valid(pkt))
			break;

		len = sizeof(pkt->len_n_flags) + iwm_rx_packet_len(pkt);
		if (len < minsz || len > (IWM_RBUF_SIZE - offset))
			break;

		switch (code) {
		case IWM_REPLY_RX_PHY_CMD:
			iwm_rx_rx_phy_cmd(sc, pkt, data);
			break;

		case IWM_REPLY_RX_MPDU_CMD:
			if (sc->sc_mqrx_supported)
				iwm_rx_mpdu_mq(sc, pkt->data, IWM_RBUF_SIZE - offset - minsz);
			else
				iwm_rx_mpdu(sc, pkt->data, IWM_RBUF_SIZE - offset - minsz);
			break;

		case IWM_TX_CMD:
			iwm_rx_tx_cmd(sc, pkt);
			break;

		case IWM_BA_NOTIF:
		case IWM_MISSED_BEACONS_NOTIFICATION:
		case IWM_MFUART_LOAD_NOTIFICATION:
			break;

		case IWM_ALIVE: {
			struct iwm_alive_resp_v1 *resp1;
			struct iwm_alive_resp_v2 *resp2;
			struct iwm_alive_resp_v3 *resp3;

			if (iwm_rx_packet_payload_len(pkt) == sizeof(*resp1)) {
				SYNC_RESP_STRUCT(resp1, pkt);
				sc->sc_uc.uc_error_event_table
				    = le32toh(resp1->error_event_table_ptr);
				sc->sc_uc.uc_log_event_table
				    = le32toh(resp1->log_event_table_ptr);
				sc->sched_base = le32toh(resp1->scd_base_ptr);
				if (resp1->status == IWM_ALIVE_STATUS_OK)
					sc->sc_uc.uc_ok = 1;
				else
					sc->sc_uc.uc_ok = 0;
			}

			if (iwm_rx_packet_payload_len(pkt) == sizeof(*resp2)) {
				SYNC_RESP_STRUCT(resp2, pkt);
				sc->sc_uc.uc_error_event_table
				    = le32toh(resp2->error_event_table_ptr);
				sc->sc_uc.uc_log_event_table
				    = le32toh(resp2->log_event_table_ptr);
				sc->sched_base = le32toh(resp2->scd_base_ptr);
				sc->sc_uc.uc_umac_error_event_table
				    = le32toh(resp2->error_info_addr);
				if (resp2->status == IWM_ALIVE_STATUS_OK)
					sc->sc_uc.uc_ok = 1;
				else
					sc->sc_uc.uc_ok = 0;
			}

			if (iwm_rx_packet_payload_len(pkt) == sizeof(*resp3)) {
				SYNC_RESP_STRUCT(resp3, pkt);
				sc->sc_uc.uc_error_event_table
				    = le32toh(resp3->error_event_table_ptr);
				sc->sc_uc.uc_log_event_table
				    = le32toh(resp3->log_event_table_ptr);
				sc->sched_base = le32toh(resp3->scd_base_ptr);
				sc->sc_uc.uc_umac_error_event_table
				    = le32toh(resp3->error_info_addr);
				if (resp3->status == IWM_ALIVE_STATUS_OK)
					sc->sc_uc.uc_ok = 1;
				else
					sc->sc_uc.uc_ok = 0;
			}

			sc->sc_uc.uc_intr = 1;
			wakeup(&sc->sc_uc);
			break;
		}

		case IWM_CALIB_RES_NOTIF_PHY_DB: {
			struct iwm_calib_res_notif_phy_db *phy_db_notif;
			SYNC_RESP_STRUCT(phy_db_notif, pkt);
			iwm_phy_db_set_section(sc, phy_db_notif);
			sc->sc_init_complete |= IWM_CALIB_COMPLETE;
			wakeup(&sc->sc_init_complete);
			break;
		}

		case IWM_STATISTICS_NOTIFICATION: {
			struct iwm_notif_statistics *stats;
			SYNC_RESP_STRUCT(stats, pkt);
			memcpy(&sc->sc_stats, stats, sizeof(sc->sc_stats));
			sc->sc_noise = iwm_get_noise(&stats->rx.general);
			break;
		}

		case IWM_MCC_CHUB_UPDATE_CMD:
			break;

		case IWM_DTS_MEASUREMENT_NOTIFICATION:
		case IWM_WIDE_ID(IWM_PHY_OPS_GROUP,
				 IWM_DTS_MEASUREMENT_NOTIF_WIDE):
		case IWM_WIDE_ID(IWM_PHY_OPS_GROUP,
				 IWM_TEMP_REPORTING_THRESHOLDS_CMD):
			break;

		case IWM_WIDE_ID(IWM_PHY_OPS_GROUP,
		    IWM_CT_KILL_NOTIFICATION): {
			struct iwm_ct_kill_notif *notif;
			SYNC_RESP_STRUCT(notif, pkt);
			DbgPrint("%s: device at critical temperature (%u degC), "
			    "stopping device\n",
			    DEVNAME(sc), le16toh(notif->temperature));
			sc->sc_flags |= IWM_FLAG_HW_ERR;
			sc->sc_need_reset = 1;
			break;
		}

		case IWM_ADD_STA_KEY:
		case IWM_PHY_CONFIGURATION_CMD:
		case IWM_TX_ANT_CONFIGURATION_CMD:
		case IWM_ADD_STA:
		case IWM_MAC_CONTEXT_CMD:
		case IWM_REPLY_SF_CFG_CMD:
		case IWM_POWER_TABLE_CMD:
		case IWM_LTR_CONFIG:
		case IWM_PHY_CONTEXT_CMD:
		case IWM_BINDING_CONTEXT_CMD:
		case IWM_WIDE_ID(IWM_LONG_GROUP, IWM_SCAN_CFG_CMD):
		case IWM_WIDE_ID(IWM_LONG_GROUP, IWM_SCAN_REQ_UMAC):
		case IWM_WIDE_ID(IWM_LONG_GROUP, IWM_SCAN_ABORT_UMAC):
		case IWM_SCAN_OFFLOAD_REQUEST_CMD:
		case IWM_SCAN_OFFLOAD_ABORT_CMD:
		case IWM_REPLY_BEACON_FILTERING_CMD:
		case IWM_MAC_PM_POWER_TABLE:
		case IWM_TIME_QUOTA_CMD:
		case IWM_REMOVE_STA:
		case IWM_TXPATH_FLUSH:
		case IWM_LQ_CMD:
		case IWM_WIDE_ID(IWM_LONG_GROUP,
				 IWM_FW_PAGING_BLOCK_CMD):
		case IWM_BT_CONFIG:
		case IWM_REPLY_THERMAL_MNG_BACKOFF:
		case IWM_NVM_ACCESS_CMD:
		case IWM_MCC_UPDATE_CMD:
		case IWM_TIME_EVENT_CMD: {
			size_t pkt_len;

			if (sc->sc_cmd_resp_pkt[idx] == NULL)
				break;

			bus_dmamap_sync(sc->sc_dmat, data->map, 0,
			    sizeof(*pkt), BUS_DMASYNC_POSTREAD);

			pkt_len = sizeof(pkt->len_n_flags) +
			    iwm_rx_packet_len(pkt);

			if ((pkt->hdr.flags & IWM_CMD_FAILED_MSK) ||
			    pkt_len < sizeof(*pkt) ||
			    pkt_len > sc->sc_cmd_resp_len[idx]) {
				free(sc->sc_cmd_resp_pkt[idx], M_DEVBUF,
				    sc->sc_cmd_resp_len[idx]);
				sc->sc_cmd_resp_pkt[idx] = NULL;
				break;
			}

			bus_dmamap_sync(sc->sc_dmat, data->map, sizeof(*pkt),
			    pkt_len - sizeof(*pkt), BUS_DMASYNC_POSTREAD);
			memcpy(sc->sc_cmd_resp_pkt[idx], pkt, pkt_len);
			break;
		}

		/* ignore */
		case IWM_PHY_DB_CMD:
			break;

		case IWM_INIT_COMPLETE_NOTIF:
			sc->sc_init_complete |= IWM_INIT_COMPLETE;
			wakeup(&sc->sc_init_complete);
			break;

		case IWM_SCAN_OFFLOAD_COMPLETE: {
			struct iwm_periodic_scan_complete *notif;
			SYNC_RESP_STRUCT(notif, pkt);
			break;
		}

		case IWM_SCAN_ITERATION_COMPLETE: {
			struct iwm_lmac_scan_complete_notif *notif;
			SYNC_RESP_STRUCT(notif, pkt);
			iwm_endscan(sc);
			break;
		}

		case IWM_SCAN_COMPLETE_UMAC: {
			struct iwm_umac_scan_complete *notif;
			SYNC_RESP_STRUCT(notif, pkt);
			iwm_endscan(sc);
			break;
		}

		case IWM_SCAN_ITERATION_COMPLETE_UMAC: {
			struct iwm_umac_scan_iter_complete_notif *notif;
			SYNC_RESP_STRUCT(notif, pkt);
			iwm_endscan(sc);
			break;
		}

		case IWM_REPLY_ERROR: {
			struct iwm_error_resp *resp;
			SYNC_RESP_STRUCT(resp, pkt);
			DbgPrint("%s: firmware error 0x%x, cmd 0x%x\n",
				DEVNAME(sc), le32toh(resp->error_type),
				resp->cmd_id);
			break;
		}

		case IWM_TIME_EVENT_NOTIFICATION: {
			struct iwm_time_event_notif *notif;
			uint32_t action;
			SYNC_RESP_STRUCT(notif, pkt);

			if (sc->sc_time_event_uid != le32toh(notif->unique_id))
				break;
			action = le32toh(notif->action);
			if (action & IWM_TE_V2_NOTIF_HOST_EVENT_END)
				sc->sc_flags &= ~IWM_FLAG_TE_ACTIVE;
			break;
		}

		case IWM_WIDE_ID(IWM_SYSTEM_GROUP,
		    IWM_FSEQ_VER_MISMATCH_NOTIFICATION):
		    break;

		/*
		 * Firmware versions 21 and 22 generate some DEBUG_LOG_MSG
		 * messages. Just ignore them for now.
		 */
		case IWM_DEBUG_LOG_MSG:
			break;

		case IWM_MCAST_FILTER_CMD:
			break;

		case IWM_SCD_QUEUE_CFG: {
			struct iwm_scd_txq_cfg_rsp *rsp;
			SYNC_RESP_STRUCT(rsp, pkt);

			break;
		}

		case IWM_WIDE_ID(IWM_DATA_PATH_GROUP, IWM_DQA_ENABLE_CMD):
			break;

		case IWM_WIDE_ID(IWM_SYSTEM_GROUP, IWM_SOC_CONFIGURATION_CMD):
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
		 * For example, uCode issues IWM_REPLY_RX when it sends a
		 * received frame to the driver.
		 */
		if (handled && !(qid & (1 << 7))) {
			iwm_cmd_done(sc, qid, idx, code);
		}

		offset += roundup(len, IWM_FH_RSCSR_FRAME_ALIGN);
	}

}


void
iwm_notif_intr(struct iwm_softc *sc)
{
	uint32_t wreg;
	uint16_t hw;
	int count;

	bus_dmamap_sync(sc->sc_dmat, sc->rxq.stat_dma.map,
	    0, sc->rxq.stat_dma.size, BUS_DMASYNC_POSTREAD);

	if (sc->sc_mqrx_supported) {
		count = IWM_RX_MQ_RING_COUNT;
		wreg = IWM_RFH_Q0_FRBDCB_WIDX_TRG;
	} else {
		count = IWM_RX_RING_COUNT;
		wreg = IWM_FH_RSCSR_CHNL0_WPTR;
	}

	hw = le16toh(sc->rxq.stat->closed_rb_num) & 0xfff;
	hw &= (count - 1);
	while (sc->rxq.cur != hw) {
		struct iwm_rx_data *data = &sc->rxq.data[sc->rxq.cur];
		iwm_rx_pkt(sc, data);
		ADVANCE_RXQ(sc);
	}

	/*
	 * Tell the firmware what we have processed.
	 * Seems like the hardware gets upset unless we align the write by 8??
	 */
	hw = (hw == 0) ? count - 1 : hw - 1;
	IWM_WRITE(sc, wreg, hw & ~7);
}

/* Transmit *******************************************************************/

static struct iwm_tx_ring *
iwm_port_tx_ring(struct iwm_softc *sc)
{
	if (isset(sc->sc_enabled_capa, IWM_UCODE_TLV_CAPA_DQA_SUPPORT))
		return &sc->txq[IWM_DQA_MIN_MGMT_QUEUE + EDCA_AC_BE];
	return &sc->txq[EDCA_AC_BE];
}

int
iwm_port_transmit_room(struct iwm_softc *sc)
{
	int room;

	splnet();
	room = IWM_TX_BUFS - 8 - iwm_port_tx_ring(sc)->queued;
	splx(0);
	return room > 0 ? room : 0;
}

static int
iwm_lowest_rate(struct iwm_softc *sc)
{
	struct ieee80211_channel *c = sc->sc_node.in_ni.ni_chan;

	return c != NULL && IEEE80211_IS_CHAN_5GHZ(c) ? IWM_FIRST_OFDM_RATE : IWM_FIRST_CCK_RATE;
}

int
iwm_port_transmit(struct iwm_softc *sc, const UCHAR *Frame, ULONG HeaderLength, ULONG Length, BOOLEAN LowRate,
    void *Cookie)
{
	const struct ieee80211_frame *wh = (const void *)Frame;
	struct iwm_tx_ring *ring;
	struct iwm_tx_data *data;
	struct iwm_tfd *desc;
	struct iwm_device_cmd *cmd;
	struct iwm_tx_cmd *tx;
	uint32_t flags = 0, pad, body = Length - HeaderLength, slot;
	int type = wh->i_fc[0] & 0x0c, subtype = wh->i_fc[0] & 0xf0;
	int unicast = !(wh->i_addr1[0] & 1);
	int hasqos = type == 0x08 && (subtype & 0x80);
	bus_addr_t paddr;
	uint8_t *copy;

	if (HeaderLength < sizeof(*wh) || HeaderLength > 32 || Length < HeaderLength || body > IWM_TX_BUF_SIZE)
		return EINVAL;

	splnet();
	ring = iwm_port_tx_ring(sc);
	if (!(sc->sc_flags & IWM_FLAG_STA_ACTIVE) || (sc->sc_flags & IWM_FLAG_TXFLUSH) || sc->sc_need_reset ||
	    ring->queued >= IWM_TX_BUFS - 1) {
		splx(0);
		return EBUSY;
	}

	desc = &ring->desc[ring->cur];
	memset(desc, 0, sizeof(*desc));
	data = &ring->data[ring->cur];
	cmd = &ring->cmd[ring->cur];
	cmd->hdr.code = IWM_TX_CMD;
	cmd->hdr.flags = 0;
	cmd->hdr.qid = ring->qid;
	cmd->hdr.idx = ring->cur;

	tx = (void *)cmd->data;
	memset(tx, 0, sizeof(*tx));
	tx->rts_retry_limit = IWM_RTS_DFAULT_RETRY_LIMIT;
	data->data = 0;
	if (type != 0x08 || !unicast || LowRate) {
		int ridx = iwm_lowest_rate(sc);
		uint32_t rate = iwm_valid_siso_ant_rate_mask(sc) | iwm_rates[ridx].plcp;

		if (ridx < IWM_FIRST_OFDM_RATE)
			rate |= IWM_RATE_MCS_CCK_MSK;
		tx->data_retry_limit = type == 0x08 ? IWM_LOW_RETRY_LIMIT : IWM_MGMT_DFAULT_RETRY_LIMIT;
		tx->rate_n_flags = htole32(rate);
	} else {
		/* Use firmware rateset retry table. */
		tx->data_retry_limit = IWM_LOW_RETRY_LIMIT;
		tx->initial_rate_index = 0;
		flags |= IWM_TX_CMD_FLG_STA_RATE;
		data->data = 1;
		data->txrate = sc->sc_node.in_ni.ni_txrate;
	}

	if (unicast)
		flags |= IWM_TX_CMD_FLG_ACK;
	if (type == 0x08 && unicast && (sc->sc_ic.ic_flags & IEEE80211_F_USEPROT))
		flags |= IWM_TX_CMD_FLG_PROT_REQUIRE;
	tx->sta_id = IWM_STATION_ID;
	if (type == 0x00)
		tx->pm_frame_timeout = htole16(subtype == 0x00 || subtype == 0x20 ? 3 : 2);

	/* First segment length must be a multiple of 4. */
	pad = (4 - (HeaderLength & 3)) & 3;
	if (pad) {
		flags |= IWM_TX_CMD_FLG_MH_PAD;
		tx->offload_assist |= htole16(IWM_TX_CMD_OFFLD_PAD);
	}

	tx->len = htole16((uint16_t)Length);
	tx->tid_tspec = type == 0x08 ? IWM_TID_NON_QOS : IWM_MAX_TID_COUNT;
	tx->life_time = htole32(IWM_TX_CMD_LIFE_TIME_INFINITE);
	tx->dram_lsb_ptr = htole32((uint32_t)data->scratch_paddr);
	tx->dram_msb_ptr = iwm_get_dma_hi_addr(data->scratch_paddr);

	/* Copy 802.11 header in TX command. */
	copy = (uint8_t *)tx + sizeof(*tx);
	memcpy(copy, Frame, HeaderLength);
	flags |= IWM_TX_CMD_FLG_BT_DIS;
	if (hasqos) {
		uint16_t seq = htole16((uint16_t)(sc->sc_qos_seq++ << 4));

		memcpy(copy + offsetof(struct ieee80211_frame, i_seq), &seq, sizeof(seq));
	} else {
		flags |= IWM_TX_CMD_FLG_SEQ_CTL;
	}
	tx->tx_flags = htole32(flags);

	/* There are never more frames in the queue than buffers, so this one is free */
	slot = ring->cur % IWM_TX_BUFS;
	memcpy((uint8_t *)sc->sc_txbuf_dma.vaddr + slot * IWM_TX_BUF_SIZE, Frame + HeaderLength, body);
	paddr = sc->sc_txbuf_dma.paddr + slot * IWM_TX_BUF_SIZE;

	desc->tbs[0].lo = htole32((uint32_t)data->cmd_paddr);
	desc->tbs[0].hi_n_len = htole16(iwm_get_dma_hi_addr(data->cmd_paddr) | (16 << 4));
	desc->tbs[1].lo = htole32((uint32_t)(data->cmd_paddr + 16));
	desc->tbs[1].hi_n_len = htole16((uint16_t)(iwm_get_dma_hi_addr(data->cmd_paddr) |
	    ((sizeof(struct iwm_cmd_header) + sizeof(*tx) + HeaderLength + pad - 16) << 4)));
	desc->num_tbs = 2;
	if (body) {
		desc->tbs[2].lo = htole32((uint32_t)paddr);
		desc->tbs[2].hi_n_len = htole16((uint16_t)(iwm_get_dma_hi_addr(paddr) | (body << 4)));
		desc->num_tbs = 3;
	}

	data->used = 1;
	data->cookie = Cookie;
	iwm_update_sched(sc, ring->qid, ring->cur, tx->sta_id, (uint16_t)Length);
	KeMemoryBarrier();

	/* Kick TX ring. */
	ring->queued++;
	ring->cur = (ring->cur + 1) % IWM_TX_RING_COUNT;
	IWM_WRITE(sc, IWM_HBUS_TARG_WRPTR, ring->qid << 8 | ring->cur);
	splx(0);
	return 0;
}

/* The rate now in use first, then the ones below it for retries */
void
iwm_set_rate_table(struct iwm_node *in, struct iwm_lq_cmd *lqcmd)
{
	struct ieee80211_node *ni = &in->in_ni;
	struct iwm_softc *sc = ni->ni_ic->ic_if.if_softc;
	struct ieee80211_rateset *rs = &ni->ni_rates;
	int ridx, i, j = 0, low = iwm_lowest_rate(sc);
	uint32_t tab;

	for (ridx = iwm_rate_count - 1; ridx >= low && j < nitems(lqcmd->rs_table); ridx--) {
		if (iwm_rates[ridx].plcp == IWM_RATE_INVM_PLCP)
			continue;
		for (i = MIN(ni->ni_txrate, rs->rs_nrates - 1); i >= 0; i--) {
			if (iwm_rates[ridx].rate == (rs->rs_rates[i] & IEEE80211_RATE_VAL))
				break;
		}
		if (i < 0)
			continue;
		tab = iwm_rates[ridx].plcp | iwm_valid_siso_ant_rate_mask(sc);
		if (ridx < IWM_FIRST_OFDM_RATE)
			tab |= IWM_RATE_MCS_CCK_MSK;
		lqcmd->rs_table[j++] = htole32(tab);
	}

	tab = iwm_rates[low].plcp | iwm_valid_siso_ant_rate_mask(sc);
	if (low < IWM_FIRST_OFDM_RATE)
		tab |= IWM_RATE_MCS_CCK_MSK;
	while (j < nitems(lqcmd->rs_table))
		lqcmd->rs_table[j++] = htole32(tab);
}

void
iwm_port_rate_tick(struct iwm_softc *sc)
{
	struct ieee80211_node *ni = &sc->sc_node.in_ni;
	uint32_t count, retries;
	int change = 0;

	splnet();
	count = sc->sc_tx_count;
	retries = sc->sc_tx_retries;
	if (sc->sc_ic.ic_state == IEEE80211_S_RUN && count >= 10 && !sc->sc_need_reset) {
		sc->sc_tx_count = sc->sc_tx_retries = 0;
		if (retries * 3 > count) {
			sc->sc_rate_ok = 0;
			if (ni->ni_txrate > 0)
				change = -1;
		} else if (retries * 10 < count) {
			if (++sc->sc_rate_ok >= 3 && ni->ni_txrate < ni->ni_rates.rs_nrates - 1) {
				sc->sc_rate_ok = 0;
				change = 1;
			}
		}
		if (change) {
			ni->ni_txrate += change;
			iwm_setrates(&sc->sc_node, 0);
		}
	}
	splx(0);
}

/* Interrupts *****************************************************************/

BOOLEAN
iwm_port_interrupt_pending(struct iwm_softc *sc)
{
	uint32_t cause;

	if (sc->sc_sh == NULL)
		return FALSE;
	cause = IWM_READ(sc, IWM_CSR_INT);
	if (cause == 0 || cause == 0xffffffff || !(cause & IWM_READ(sc, IWM_CSR_INT_MASK)))
		return FALSE;
	/* iwm_intr() turns them on again */
	IWM_WRITE(sc, IWM_CSR_INT_MASK, 0);
	return TRUE;
}

void
iwm_port_interrupt(struct iwm_softc *sc)
{
	splnet();
	iwm_intr(sc);
	splx(0);
}

/* What the 802.11 layer asks for *********************************************/

BOOLEAN
iwm_port_needs_reset(struct iwm_softc *sc)
{
	return sc->sc_need_reset != 0;
}

BOOLEAN
iwm_port_radio_blocked(struct iwm_softc *sc)
{
	return iwm_check_rfkill(sc) != 0;
}

static const struct {
	USHORT Device;
	const char *Firmware;
	uint8_t Family;
	uint8_t HostInterruptMode;
	uint8_t Integrated;
	enum iwm_nvm_type Nvm;
} iwm_chips[] = {
	{ 0x08b3, "iwlwifi-3160-17", IWM_DEVICE_FAMILY_7000, 1, 0, IWM_NVM },
	{ 0x08b4, "iwlwifi-3160-17", IWM_DEVICE_FAMILY_7000, 1, 0, IWM_NVM },
	{ 0x3165, "iwlwifi-7265D-29", IWM_DEVICE_FAMILY_7000, 0, 0, IWM_NVM },
	{ 0x3166, "iwlwifi-7265D-29", IWM_DEVICE_FAMILY_7000, 0, 0, IWM_NVM },
	{ 0x24fb, "iwlwifi-3168-29", IWM_DEVICE_FAMILY_7000, 0, 0, IWM_NVM_SDP },
	{ 0x08b1, "iwlwifi-7260-17", IWM_DEVICE_FAMILY_7000, 1, 0, IWM_NVM },
	{ 0x08b2, "iwlwifi-7260-17", IWM_DEVICE_FAMILY_7000, 1, 0, IWM_NVM },
	{ 0x095a, "iwlwifi-7265-17", IWM_DEVICE_FAMILY_7000, 0, 0, IWM_NVM },
	{ 0x095b, "iwlwifi-7265-17", IWM_DEVICE_FAMILY_7000, 0, 0, IWM_NVM },
	{ 0x24f3, "iwlwifi-8000C-36", IWM_DEVICE_FAMILY_8000, 0, 0, IWM_NVM_EXT },
	{ 0x24f4, "iwlwifi-8000C-36", IWM_DEVICE_FAMILY_8000, 0, 0, IWM_NVM_EXT },
	{ 0x24fd, "iwlwifi-8265-36", IWM_DEVICE_FAMILY_8000, 0, 0, IWM_NVM_EXT },
	{ 0x2526, "iwlwifi-9260-th-b0-jf-b0-46", IWM_DEVICE_FAMILY_9000, 0, 0, IWM_NVM_EXT },
	{ 0x9df0, "iwlwifi-9000-pu-b0-jf-b0-46", IWM_DEVICE_FAMILY_9000, 0, 1, IWM_NVM_EXT },
	{ 0xa370, "iwlwifi-9000-pu-b0-jf-b0-46", IWM_DEVICE_FAMILY_9000, 0, 1, IWM_NVM_EXT },
	{ 0x31dc, "iwlwifi-9000-pu-b0-jf-b0-46", IWM_DEVICE_FAMILY_9000, 0, 2, IWM_NVM_EXT },
};

static const struct ieee80211_rateset iwm_rates_11a = { 8, { 12, 18, 24, 36, 48, 72, 96, 108 } };
static const struct ieee80211_rateset iwm_rates_11b = { 4, { 2, 4, 11, 22 } };
static const struct ieee80211_rateset iwm_rates_11g = { 12, { 2, 4, 11, 22, 12, 18, 24, 36, 48, 72, 96, 108 } };

static int
iwm_find_step(struct iwm_softc *sc)
{
	uint32_t hw_step;

	/*
	 * In the 8000 HW family the format of the 4 bytes of CSR_HW_REV have
	 * changed, and now the revision step also includes bit 0-1 (no more
	 * "dash" value). To keep hw_rev backwards compatible - we'll store it
	 * in the old format.
	 */
	sc->sc_hw_rev = (sc->sc_hw_rev & 0xfff0) |
	    (IWM_CSR_HW_REV_STEP(sc->sc_hw_rev << 2) << 2);
	if (iwm_prepare_card_hw(sc) != 0)
		return EIO;

	/*
	 * In order to recognize C step the driver should read the
	 * chip version id located at the AUX bus MISC address.
	 */
	IWM_SETBITS(sc, IWM_CSR_GP_CNTRL, IWM_CSR_GP_CNTRL_REG_FLAG_INIT_DONE);
	DELAY(2);
	if (!iwm_poll_bit(sc, IWM_CSR_GP_CNTRL,
	    IWM_CSR_GP_CNTRL_REG_FLAG_MAC_CLOCK_READY,
	    IWM_CSR_GP_CNTRL_REG_FLAG_MAC_CLOCK_READY, 25000))
		return ETIMEDOUT;
	if (!iwm_nic_lock(sc))
		return EBUSY;
	hw_step = iwm_read_prph(sc, IWM_WFPM_CTRL_REG);
	hw_step |= IWM_ENABLE_WFPM;
	iwm_write_prph(sc, IWM_WFPM_CTRL_REG, hw_step);
	hw_step = iwm_read_prph(sc, IWM_AUX_MISC_REG);
	hw_step = (hw_step >> IWM_HW_STEP_LOCATION_BITS) & 0xF;
	if (hw_step == 0x3)
		sc->sc_hw_rev = (sc->sc_hw_rev & 0xFFFFFFF3) |
		    (IWM_SILICON_C_STEP << 2);
	iwm_nic_unlock(sc);
	return 0;
}

int
iwm_port_attach(struct iwm_softc *sc, USHORT DeviceId)
{
	struct ieee80211com *ic = &sc->sc_ic;
	ULONG value;
	UCHAR cap;
	int i, err;

	for (i = 0; i < nitems(iwm_chips); i++) {
		if (iwm_chips[i].Device == DeviceId)
			break;
	}
	if (i == nitems(iwm_chips))
		return ENXIO;
	sc->sc_fwname = iwm_chips[i].Firmware;
	sc->sc_device_family = iwm_chips[i].Family;
	sc->host_interrupt_operation_mode = iwm_chips[i].HostInterruptMode;
	sc->nvm_type = iwm_chips[i].Nvm;
	sc->sc_fwdmasegsz = sc->sc_device_family == IWM_DEVICE_FAMILY_7000 ?
	    IWM_FWDMASEGSZ : IWM_FWDMASEGSZ_8000;
	sc->sc_nvm_max_section_size =
	    sc->sc_device_family == IWM_DEVICE_FAMILY_7000 ? 16384 : 32768;
	if (sc->sc_device_family == IWM_DEVICE_FAMILY_9000)
		sc->sc_mqrx_supported = 1;
	if (iwm_chips[i].Integrated) {
		sc->sc_integrated = 1;
		sc->sc_xtal_latency = iwm_chips[i].Integrated == 2 ? 670 : 650;
		if (iwm_chips[i].Integrated == 2)
			sc->sc_extra_phy_config = IWM_FW_PHY_CFG_SHARED_CLK;
	}

	/* PCI Express capability */
	cap = (UCHAR)(IwmPciRead(sc, 0x34) & 0xfc);
	for (i = 0; cap >= 0x40 && i < 48; i++) {
		value = IwmPciRead(sc, cap);
		if ((value & 0xff) == 0x10)
			break;
		cap = (UCHAR)((value >> 8) & 0xfc);
	}
	if (cap < 0x40 || i == 48)
		return ENXIO;
	sc->sc_cap_off = cap;

	/*
	 * We disable the RETRY_TIMEOUT register (0x41) to keep
	 * PCI Tx retries from interfering with C3 CPU state.
	 */
	value = IwmPciRead(sc, 0x40);
	IwmPciWrite(sc, 0x40, value & ~0xff00);

	sc->sc_hw_rev = IWM_READ(sc, IWM_CSR_HW_REV);
	if ((uint32_t)sc->sc_hw_rev == 0xffffffff)
		return ENXIO;
	if (sc->sc_device_family >= IWM_DEVICE_FAMILY_8000) {
		err = iwm_find_step(sc);
		if (err)
			return err;
	}

	/* The tables have to be there before the device is started */
	err = iwm_dma_contig_alloc(sc, &sc->fw_dma, sc->sc_fwdmasegsz, 16);
	if (!err)
		err = iwm_dma_contig_alloc(sc, &sc->kw_dma, 4096, 4096);
	if (!err)
		err = iwm_dma_contig_alloc(sc, &sc->ict_dma, IWM_ICT_SIZE, 1 << IWM_ICT_PADDR_SHIFT);
	if (!err)
		err = iwm_dma_contig_alloc(sc, &sc->sched_dma,
		    nitems(sc->txq) * sizeof(struct iwm_agn_scd_bc_tbl), 1024);
	if (!err)
		err = iwm_dma_contig_alloc(sc, &sc->sc_txbuf_dma, IWM_TX_BUFS * IWM_TX_BUF_SIZE, 16);
	if (!err)
		err = iwm_dma_contig_alloc(sc, &sc->sc_bigcmd_dma, 8192, 16);
	for (i = 0; !err && i < nitems(sc->txq); i++)
		err = iwm_alloc_tx_ring(sc, &sc->txq[i], i);
	if (!err)
		err = iwm_alloc_rx_ring(sc, &sc->rxq);
	if (err)
		return err;

	/* Clear pending interrupts. */
	IWM_WRITE(sc, IWM_CSR_INT, 0xffffffff);

	ic->ic_if.if_softc = sc;
	ic->ic_opmode = IEEE80211_M_STA;
	ic->ic_state = IEEE80211_S_INIT;
	ic->ic_bss = &sc->sc_node.in_ni;
	ic->ic_bss->ni_ic = ic;
	ic->ic_ibss_chan = &ic->ic_channels[1];
	ic->ic_sup_rates[IEEE80211_MODE_11A] = iwm_rates_11a;
	ic->ic_sup_rates[IEEE80211_MODE_11B] = iwm_rates_11b;
	ic->ic_sup_rates[IEEE80211_MODE_11G] = iwm_rates_11g;
	ic->ic_edca_ac[EDCA_AC_BE] = (struct ieee80211_edca_ac_params){ 4, 10, 3, 0 };
	ic->ic_edca_ac[EDCA_AC_BK] = (struct ieee80211_edca_ac_params){ 4, 10, 7, 0 };
	ic->ic_edca_ac[EDCA_AC_VI] = (struct ieee80211_edca_ac_params){ 3, 4, 2, 94 };
	ic->ic_edca_ac[EDCA_AC_VO] = (struct ieee80211_edca_ac_params){ 2, 3, 2, 47 };
	for (i = 0; i < nitems(sc->sc_phyctxt); i++)
		sc->sc_phyctxt[i].id = (uint16_t)i;

	/* The first start only reads the address and the channels of the card */
	err = iwm_read_firmware(sc);
	if (err)
		return err;
	err = iwm_start_hw(sc);
	if (err)
		return err;
	err = iwm_run_init_mvm_ucode(sc, 1);
	splnet();
	iwm_stop_device(sc);
	splx(0);
	if (err)
		return err;
	sc->attached = 1;
	DbgPrint("IWMWIFI: device %04x revision 0x%x firmware %s\n", DeviceId,
	    sc->sc_hw_rev & IWM_CSR_HW_REV_TYPE_MSK, sc->sc_fwver);
	return 0;
}

void
iwm_port_detach(struct iwm_softc *sc)
{
	int i;

	for (i = 0; i < nitems(sc->txq); i++) {
		iwm_dma_contig_free(&sc->txq[i].desc_dma);
		iwm_dma_contig_free(&sc->txq[i].cmd_dma);
	}
	iwm_free_rx_ring(sc, &sc->rxq);
	iwm_free_fw_paging(sc);
	iwm_dma_contig_free(&sc->sc_bigcmd_dma);
	iwm_dma_contig_free(&sc->sc_txbuf_dma);
	iwm_dma_contig_free(&sc->sched_dma);
	iwm_dma_contig_free(&sc->ict_dma);
	iwm_dma_contig_free(&sc->kw_dma);
	iwm_dma_contig_free(&sc->fw_dma);
	if (sc->sc_fw.fw_rawdata != NULL)
		iwm_fw_info_free(&sc->sc_fw);
}

int
iwm_port_start(struct iwm_softc *sc)
{
	int err;

	err = iwm_start_hw(sc);
	if (err)
		return err;
	sc->sc_need_reset = 0;
	sc->sc_flags &= ~(IWM_FLAG_SCANNING | IWM_FLAG_MAC_ACTIVE | IWM_FLAG_BINDING_ACTIVE | IWM_FLAG_STA_ACTIVE |
	    IWM_FLAG_TE_ACTIVE | IWM_FLAG_HW_ERR | IWM_FLAG_TXFLUSH | IWM_FLAG_SHUTDOWN);
	err = iwm_init_hw(sc);
	if (err) {
		splnet();
		iwm_stop_device(sc);
		splx(0);
		return err;
	}
	sc->sc_ic.ic_state = IEEE80211_S_SCAN;
	return 0;
}

void
iwm_port_stop(struct iwm_softc *sc)
{
	int i;

	splnet();
	sc->sc_generation++;	/* nobody may wait for this firmware any more */
	sc->sc_ic.ic_state = IEEE80211_S_INIT;
	for (i = 0; i < IWM_TX_RING_COUNT; i++)
		wakeup(&sc->txq[sc->cmdqid].desc[i]);
	sc->sc_flags &= ~IWM_FLAG_STA_ACTIVE;	/* no more frames */
	iwm_stop_device(sc);
	sc->sc_node.in_ni.ni_chan = NULL;
	sc->sc_flags &= ~(IWM_FLAG_SCANNING | IWM_FLAG_MAC_ACTIVE | IWM_FLAG_BINDING_ACTIVE | IWM_FLAG_STA_ACTIVE |
	    IWM_FLAG_TE_ACTIVE | IWM_FLAG_TXFLUSH);
	splx(0);
}

int
iwm_port_scan(struct iwm_softc *sc, const UCHAR *Ssid, UCHAR SsidLength, const volatile BOOLEAN *Cancel)
{
	struct ieee80211com *ic = &sc->sc_ic;
	int err, wait;

	splnet();
	ic->ic_des_esslen = MIN(SsidLength, sizeof(ic->ic_des_essid));
	if (ic->ic_des_esslen)
		memcpy(ic->ic_des_essid, Ssid, ic->ic_des_esslen);
	/* Set before the command, a short scan could end before it returns */
	sc->sc_flags |= IWM_FLAG_SCANNING;
	if (isset(sc->sc_enabled_capa, IWM_UCODE_TLV_CAPA_UMAC_SCAN))
		err = iwm_umac_scan(sc, 0);
	else
		err = iwm_lmac_scan(sc, 0);
	for (wait = 0; !err && wait < 60 && (sc->sc_flags & IWM_FLAG_SCANNING) && !*Cancel && !sc->sc_need_reset; wait++)
		tsleep_nsec(&sc->sc_flags, 0, "iwmscan", MSEC_TO_NSEC(200));
	if (!err && (sc->sc_flags & IWM_FLAG_SCANNING)) {
		err = ETIMEDOUT;
		sc->sc_need_reset = 1;
	}
	sc->sc_flags &= ~IWM_FLAG_SCANNING;
	splx(0);
	return err;
}

int
iwm_port_join(struct iwm_softc *sc, const IWM_JOIN *Join)
{
	struct ieee80211com *ic = &sc->sc_ic;
	struct iwm_node *in = &sc->sc_node;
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
	for (i = 0; i < iwm_rate_count; i++) {
		int j;

		if (iwm_rates[i].plcp == IWM_RATE_INVM_PLCP ||
		    (IEEE80211_IS_CHAN_5GHZ(ni->ni_chan) && i < IWM_FIRST_OFDM_RATE))
			continue;
		for (j = 0; j < Join->RateCount; j++) {
			if ((Join->Rates[j] & IEEE80211_RATE_VAL) == iwm_rates[i].rate &&
			    ni->ni_rates.rs_nrates < IEEE80211_RATE_MAXSIZE) {
				ni->ni_rates.rs_rates[ni->ni_rates.rs_nrates++] = Join->Rates[j];
				break;
			}
		}
	}
	if (!ni->ni_rates.rs_nrates)
		ni->ni_rates = ic->ic_sup_rates[IEEE80211_IS_CHAN_5GHZ(ni->ni_chan) ?
		    IEEE80211_MODE_11A : IEEE80211_MODE_11B];
	/* Begin in the middle, iwm_port_rate_tick() finds the right one */
	ni->ni_txrate = ni->ni_rates.rs_nrates * 2 / 3;
	sc->sc_tx_count = sc->sc_tx_retries = 0;
	sc->sc_rate_ok = 0;
	sc->sc_last_seq = 0xffff;

	ic->ic_flags = 0;
	if (Join->Capability & 0x0020)
		ic->ic_flags |= IEEE80211_F_SHPREAMBLE;
	if ((Join->Capability & 0x0400) || IEEE80211_IS_CHAN_5GHZ(ni->ni_chan))
		ic->ic_flags |= IEEE80211_F_SHSLOT;
	if (Join->Protection)
		ic->ic_flags |= IEEE80211_F_USEPROT;

	err = iwm_auth(sc);
	if (err) {
		ni->ni_chan = NULL;
		sc->sc_need_reset = 1;
	} else {
		ic->ic_state = IEEE80211_S_AUTH;
	}
	splx(0);
	return err;
}

/* Stay on the channel for another try to join */
void
iwm_port_protect(struct iwm_softc *sc)
{
	struct iwm_node *in = &sc->sc_node;

	splnet();
	if (sc->sc_flags & IWM_FLAG_MAC_ACTIVE)
		iwm_protect_session(sc, in, in->in_ni.ni_intval * 5, in->in_ni.ni_intval / 2);
	splx(0);
}

int
iwm_port_associated(struct iwm_softc *sc, USHORT AssociationId)
{
	struct iwm_node *in = &sc->sc_node;
	struct ieee80211_node *ni = &in->in_ni;
	int err, wait;

	splnet();
	/* The firmware needs the timing of the beacons */
	for (wait = 0; wait < 5 && !ni->ni_dtimperiod; wait++)
		tsleep_nsec(&ni->ni_dtimperiod, 0, "iwmbcn", MSEC_TO_NSEC(100));

	ni->ni_associd = AssociationId;
	err = iwm_phy_ctxt_update(sc, in->in_phyctxt, in->in_phyctxt->channel, 1, 1, 0, IEEE80211_HTOP0_SCO_SCN,
	    IEEE80211_VHTOP0_CHAN_WIDTH_HT);
	if (!err)
		err = iwm_add_sta_cmd(sc, in, 1);
	if (!err)
		err = iwm_mac_ctxt_cmd(sc, in, IWM_FW_CTXT_ACTION_MODIFY, 1);
	if (!err)
		err = iwm_sf_config(sc, IWM_SF_FULL_ON);
	if (!err)
		err = iwm_allow_mcast(sc);
	if (!err)
		err = iwm_power_update_device(sc);
	if (!err)
		err = iwm_power_mac_update_mode(sc, in);
	if (!err && !isset(sc->sc_enabled_capa, IWM_UCODE_TLV_CAPA_DYNAMIC_QUOTA))
		err = iwm_update_quotas(sc, in, 1);
	if (!err) {
		iwm_setrates(in, 0);
		iwm_led_enable(sc);
		sc->sc_ic.ic_state = IEEE80211_S_RUN;
	} else {
		sc->sc_need_reset = 1;
	}
	splx(0);
	return err;
}

int
iwm_port_leave(struct iwm_softc *sc)
{
	struct iwm_node *in = &sc->sc_node;
	int err = 0;

	splnet();
	if (sc->sc_need_reset || in->in_ni.ni_chan == NULL) {
		splx(0);
		return 0;	/* the reset clears everything */
	}
	if (sc->sc_ic.ic_state == IEEE80211_S_RUN) {
		err = iwm_sf_config(sc, IWM_SF_INIT_OFF);
		if (!err)
			iwm_disable_beacon_filter(sc);
		if (!err && !isset(sc->sc_enabled_capa, IWM_UCODE_TLV_CAPA_DYNAMIC_QUOTA))
			err = iwm_update_quotas(sc, in, 0);
		if (!err)
			err = iwm_mac_ctxt_cmd(sc, in, IWM_FW_CTXT_ACTION_MODIFY, 0);
		iwm_led_disable(sc);
	}
	if (!err)
		err = iwm_deauth(sc);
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

struct iwm_softc *
iwm_port_create(void *Adapter, void *Registers, void *Context)
{
	struct iwm_softc *sc = IwmAlloc(sizeof(*sc));

	if (sc != NULL) {
		sc->sc_adapter = Adapter;
		sc->sc_sh = Registers;
		sc->sc_context = Context;
	}
	return sc;
}

void
iwm_port_destroy(struct iwm_softc *sc)
{
	IwmFree(sc);
}

void *
iwm_port_context(struct iwm_softc *sc)
{
	return sc->sc_context;
}

void
iwm_port_mask_interrupts(struct iwm_softc *sc)
{
	IWM_WRITE(sc, IWM_CSR_INT_MASK, 0);
}

void
iwm_port_unmask_interrupts(struct iwm_softc *sc)
{
	IWM_WRITE(sc, IWM_CSR_INT_MASK, sc->sc_intmask);
}

void
iwm_port_get_address(struct iwm_softc *sc, UCHAR *Address)
{
	memcpy(Address, sc->sc_nvm.hw_addr, ETHER_ADDR_LEN);
	memcpy(sc->sc_ic.ic_myaddr, sc->sc_nvm.hw_addr, ETHER_ADDR_LEN);
}

BOOLEAN
iwm_port_has_5ghz(struct iwm_softc *sc)
{
	return sc->sc_nvm.sku_cap_band_52GHz_enable != 0;
}
