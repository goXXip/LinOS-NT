/*
 * PROJECT:     LinOS NT Intel Wireless Native 802.11 Miniport
 * LICENSE:     ISC (see iwm_hw.c)
 * PURPOSE:     Functions of the OpenBSD iwm(4) hardware code and what the port adds to them
 */

#pragma once

#include "bsd.h"
#include "if_iwmreg.h"
#include "if_iwmvar.h"

#define DEVNAME(s) "IWMWIFI"
#define IC2IFP(ic) (&(ic)->ic_if)
#define DPRINTF(x) ((void)0)
#define DPRINTFN(n, x) ((void)0)

/* The device keeps using one interrupt when the message table of the 9000 family is off */
#define IWM_MSIX_OFF(sc) iwm_msix_off(sc)

struct iwm_nvm_section;

struct iwm_rate {
	uint16_t rate;
	uint8_t plcp;
	uint8_t ht_plcp;
};
extern const struct iwm_rate iwm_rates[];
extern const int iwm_rate_count;

/* port.c */
int iwm_dma_contig_alloc(struct iwm_softc *sc, struct iwm_dma_info *dma, bus_size_t size, bus_size_t alignment);
void iwm_dma_contig_free(struct iwm_dma_info *dma);
void iwm_reset_tx_ring(struct iwm_softc *sc, struct iwm_tx_ring *ring);
void iwm_ict_reset(struct iwm_softc *sc);
void iwm_msix_off(struct iwm_softc *sc);
int iwm_mimo_enabled(struct iwm_softc *sc);
uint8_t iwm_get_vht_ctrl_pos(struct ieee80211com *ic, struct ieee80211_channel *chan);
int iwm_send_cmd(struct iwm_softc *sc, struct iwm_host_cmd *hcmd);
void iwm_set_rate_table(struct iwm_node *in, struct iwm_lq_cmd *lqcmd);
void iwm_notif_intr(struct iwm_softc *sc);

/* iwm_hw.c */
uint8_t iwm_lookup_cmd_ver(struct iwm_softc *sc, uint8_t grp, uint8_t cmd);
int iwm_store_cscheme(struct iwm_softc *sc, uint8_t *data, size_t dlen);
int iwm_firmware_store_section(struct iwm_softc *sc, enum iwm_ucode_type type, uint8_t *data, size_t dlen);
int iwm_set_default_calib(struct iwm_softc *sc, const void *data);
void iwm_fw_info_free(struct iwm_fw_info *fw);
void iwm_fw_version_str(char *buf, size_t bufsize, uint32_t major, uint32_t minor, uint32_t api);
int iwm_read_firmware(struct iwm_softc *sc);
uint32_t iwm_read_prph_unlocked(struct iwm_softc *sc, uint32_t addr);
uint32_t iwm_read_prph(struct iwm_softc *sc, uint32_t addr);
void iwm_write_prph_unlocked(struct iwm_softc *sc, uint32_t addr, uint32_t val);
void iwm_write_prph(struct iwm_softc *sc, uint32_t addr, uint32_t val);
void iwm_write_prph64(struct iwm_softc *sc, uint64_t addr, uint64_t val);
int iwm_read_mem(struct iwm_softc *sc, uint32_t addr, void *buf, int dwords);
int iwm_write_mem(struct iwm_softc *sc, uint32_t addr, const void *buf, int dwords);
int iwm_write_mem32(struct iwm_softc *sc, uint32_t addr, uint32_t val);
int iwm_poll_bit(struct iwm_softc *sc, int reg, uint32_t bits, uint32_t mask, int timo);
int iwm_nic_lock(struct iwm_softc *sc);
void iwm_nic_assert_locked(struct iwm_softc *sc);
void iwm_nic_unlock(struct iwm_softc *sc);
int iwm_set_bits_mask_prph(struct iwm_softc *sc, uint32_t reg, uint32_t bits, uint32_t mask);
int iwm_set_bits_prph(struct iwm_softc *sc, uint32_t reg, uint32_t bits);
int iwm_clear_bits_prph(struct iwm_softc *sc, uint32_t reg, uint32_t bits);
void iwm_disable_rx_dma(struct iwm_softc *sc);
void iwm_reset_rx_ring(struct iwm_softc *sc, struct iwm_rx_ring *ring);
void iwm_enable_rfkill_int(struct iwm_softc *sc);
int iwm_check_rfkill(struct iwm_softc *sc);
void iwm_enable_interrupts(struct iwm_softc *sc);
void iwm_enable_fwload_interrupt(struct iwm_softc *sc);
void iwm_restore_interrupts(struct iwm_softc *sc);
void iwm_disable_interrupts(struct iwm_softc *sc);
int iwm_set_hw_ready(struct iwm_softc *sc);
int iwm_prepare_card_hw(struct iwm_softc *sc);
void iwm_apm_config(struct iwm_softc *sc);
int iwm_apm_init(struct iwm_softc *sc);
void iwm_apm_stop(struct iwm_softc *sc);
int iwm_clear_persistence_bit(struct iwm_softc *sc);
int iwm_start_hw(struct iwm_softc *sc);
void iwm_stop_device(struct iwm_softc *sc);
void iwm_nic_config(struct iwm_softc *sc);
int iwm_nic_rx_init(struct iwm_softc *sc);
int iwm_nic_rx_mq_init(struct iwm_softc *sc);
int iwm_nic_rx_legacy_init(struct iwm_softc *sc);
int iwm_nic_tx_init(struct iwm_softc *sc);
int iwm_nic_init(struct iwm_softc *sc);
int iwm_enable_ac_txq(struct iwm_softc *sc, int qid, int fifo);
int iwm_enable_txq(struct iwm_softc *sc, int sta_id, int qid, int fifo, int aggregate, uint8_t tid, uint16_t ssn);
int iwm_post_alive(struct iwm_softc *sc);
struct iwm_phy_db_entry * iwm_phy_db_get_section(struct iwm_softc *sc, uint16_t type, uint16_t chg_id);
int iwm_phy_db_set_section(struct iwm_softc *sc, struct iwm_calib_res_notif_phy_db *phy_db_notif);
int iwm_is_valid_channel(uint16_t ch_id);
uint8_t iwm_ch_id_to_ch_index(uint16_t ch_id);
uint16_t iwm_channel_id_to_papd(uint16_t ch_id);
uint16_t iwm_channel_id_to_txp(struct iwm_softc *sc, uint16_t ch_id);
int iwm_phy_db_get_section_data(struct iwm_softc *sc, uint32_t type, uint8_t **data, uint16_t *size, uint16_t ch_id);
int iwm_send_phy_db_cmd(struct iwm_softc *sc, uint16_t type, uint16_t length, void *data);
int iwm_phy_db_send_all_channel_groups(struct iwm_softc *sc, uint16_t type, uint8_t max_ch_groups);
int iwm_send_phy_db_data(struct iwm_softc *sc);
int iwm_send_time_event_cmd(struct iwm_softc *sc, const struct iwm_time_event_cmd *cmd);
void iwm_protect_session(struct iwm_softc *sc, struct iwm_node *in, uint32_t duration, uint32_t max_delay);
void iwm_unprotect_session(struct iwm_softc *sc, struct iwm_node *in);
int iwm_nvm_read_chunk(struct iwm_softc *sc, uint16_t section, uint16_t offset, uint16_t length, uint8_t *data, uint16_t *len);
int iwm_nvm_read_section(struct iwm_softc *sc, uint16_t section, uint8_t *data, uint16_t *len, size_t max_len);
uint8_t iwm_fw_valid_tx_ant(struct iwm_softc *sc);
uint8_t iwm_fw_valid_rx_ant(struct iwm_softc *sc);
int iwm_valid_siso_ant_rate_mask(struct iwm_softc *sc);
void iwm_init_channel_map(struct iwm_softc *sc, const uint16_t * const nvm_ch_flags, const uint8_t *nvm_channels, int nchan);
void iwm_set_hw_address_8000(struct iwm_softc *sc, struct iwm_nvm_data *data, const uint16_t *mac_override, const uint16_t *nvm_hw);
int iwm_parse_nvm_data(struct iwm_softc *sc, const uint16_t *nvm_hw, const uint16_t *nvm_sw, const uint16_t *nvm_calib, const uint16_t *mac_override, const uint16_t *phy_sku, const uint16_t *regulatory, int n_regulatory);
int iwm_parse_nvm_sections(struct iwm_softc *sc, struct iwm_nvm_section *sections);
int iwm_nvm_init(struct iwm_softc *sc);
int iwm_firmware_load_sect(struct iwm_softc *sc, uint32_t dst_addr, const uint8_t *section, uint32_t byte_cnt);
int iwm_firmware_load_chunk(struct iwm_softc *sc, uint32_t dst_addr, const uint8_t *chunk, uint32_t byte_cnt);
int iwm_load_firmware_7000(struct iwm_softc *sc, enum iwm_ucode_type ucode_type);
int iwm_load_cpu_sections_8000(struct iwm_softc *sc, struct iwm_fw_sects *fws, int cpu, int *first_ucode_section);
int iwm_load_firmware_8000(struct iwm_softc *sc, enum iwm_ucode_type ucode_type);
int iwm_load_firmware(struct iwm_softc *sc, enum iwm_ucode_type ucode_type);
int iwm_start_fw(struct iwm_softc *sc, enum iwm_ucode_type ucode_type);
int iwm_send_tx_ant_cfg(struct iwm_softc *sc, uint8_t valid_tx_ant);
int iwm_send_phy_cfg_cmd(struct iwm_softc *sc);
int iwm_send_dqa_cmd(struct iwm_softc *sc);
int iwm_load_ucode_wait_alive(struct iwm_softc *sc, enum iwm_ucode_type ucode_type);
int iwm_run_init_mvm_ucode(struct iwm_softc *sc, int justnvm);
int iwm_config_ltr(struct iwm_softc *sc);
int iwm_get_signal_strength(struct iwm_softc *sc, struct iwm_rx_phy_info *phy_info);
int iwm_rxmq_get_signal_strength(struct iwm_softc *sc, struct iwm_rx_mpdu_desc *desc);
void iwm_rx_rx_phy_cmd(struct iwm_softc *sc, struct iwm_rx_packet *pkt, struct iwm_rx_data *data);
int iwm_get_noise(const struct iwm_statistics_rx_non_phy *stats);
int iwm_binding_cmd(struct iwm_softc *sc, struct iwm_node *in, uint32_t action);
void iwm_phy_ctxt_cmd_hdr(struct iwm_softc *sc, struct iwm_phy_ctxt *ctxt, struct iwm_phy_context_cmd *cmd, uint32_t action, uint32_t apply_time);
void iwm_phy_ctxt_cmd_data(struct iwm_softc *sc, struct iwm_phy_context_cmd *cmd, struct ieee80211_channel *chan, uint8_t chains_static, uint8_t chains_dynamic, uint8_t sco, uint8_t vht_chan_width);
int iwm_phy_ctxt_cmd_uhb(struct iwm_softc *sc, struct iwm_phy_ctxt *ctxt, uint8_t chains_static, uint8_t chains_dynamic, uint32_t action, uint32_t apply_time, uint8_t sco, uint8_t vht_chan_width);
int iwm_phy_ctxt_cmd(struct iwm_softc *sc, struct iwm_phy_ctxt *ctxt, uint8_t chains_static, uint8_t chains_dynamic, uint32_t action, uint32_t apply_time, uint8_t sco, uint8_t vht_chan_width);
int iwm_send_cmd_pdu(struct iwm_softc *sc, uint32_t id, uint32_t flags, uint16_t len, const void *data);
int iwm_send_cmd_status(struct iwm_softc *sc, struct iwm_host_cmd *cmd, uint32_t *status);
int iwm_send_cmd_pdu_status(struct iwm_softc *sc, uint32_t id, uint16_t len, const void *data, uint32_t *status);
void iwm_free_resp(struct iwm_softc *sc, struct iwm_host_cmd *hcmd);
void iwm_update_sched(struct iwm_softc *sc, int qid, int idx, uint8_t sta_id, uint16_t len);
void iwm_reset_sched(struct iwm_softc *sc, int qid, int idx, uint8_t sta_id);
int iwm_flush_tx_path(struct iwm_softc *sc, int tfd_queue_msk);
int iwm_wait_tx_queues_empty(struct iwm_softc *sc);
void iwm_led_enable(struct iwm_softc *sc);
void iwm_led_disable(struct iwm_softc *sc);
int iwm_led_is_enabled(struct iwm_softc *sc);
int iwm_beacon_filter_send_cmd(struct iwm_softc *sc, struct iwm_beacon_filter_cmd *cmd);
void iwm_beacon_filter_set_cqm_params(struct iwm_softc *sc, struct iwm_node *in, struct iwm_beacon_filter_cmd *cmd);
int iwm_update_beacon_abort(struct iwm_softc *sc, struct iwm_node *in, int enable);
void iwm_power_build_cmd(struct iwm_softc *sc, struct iwm_node *in, struct iwm_mac_power_cmd *cmd);
int iwm_power_mac_update_mode(struct iwm_softc *sc, struct iwm_node *in);
int iwm_power_update_device(struct iwm_softc *sc);
int iwm_disable_beacon_filter(struct iwm_softc *sc);
int iwm_add_sta_cmd(struct iwm_softc *sc, struct iwm_node *in, int update);
int iwm_add_aux_sta(struct iwm_softc *sc);
int iwm_drain_sta(struct iwm_softc *sc, struct iwm_node* in, int drain);
int iwm_flush_sta(struct iwm_softc *sc, struct iwm_node *in);
int iwm_rm_sta_cmd(struct iwm_softc *sc, struct iwm_node *in);
uint16_t iwm_scan_rx_chain(struct iwm_softc *sc);
uint32_t iwm_scan_rate_n_flags(struct iwm_softc *sc, int flags, int no_cck);
uint8_t iwm_lmac_scan_fill_channels(struct iwm_softc *sc, struct iwm_scan_channel_cfg_lmac *chan, int n_ssids, int bgscan);
uint8_t iwm_umac_scan_fill_channels(struct iwm_softc *sc, struct iwm_scan_channel_cfg_umac *chan, int n_ssids, int bgscan);
int iwm_fill_probe_req_v1(struct iwm_softc *sc, struct iwm_scan_probe_req_v1 *preq1);
int iwm_fill_probe_req(struct iwm_softc *sc, struct iwm_scan_probe_req *preq);
int iwm_lmac_scan(struct iwm_softc *sc, int bgscan);
int iwm_config_umac_scan(struct iwm_softc *sc);
int iwm_umac_scan_size(struct iwm_softc *sc);
struct iwm_scan_umac_chan_param * iwm_get_scan_req_umac_chan_param(struct iwm_softc *sc, struct iwm_scan_req_umac *req);
void * iwm_get_scan_req_umac_data(struct iwm_softc *sc, struct iwm_scan_req_umac *req);
int iwm_umac_scan(struct iwm_softc *sc, int bgscan);
uint8_t iwm_ridx2rate(struct ieee80211_rateset *rs, int ridx);
int iwm_rval2ridx(int rval);
void iwm_ack_rates(struct iwm_softc *sc, struct iwm_node *in, int *cck_rates, int *ofdm_rates);
void iwm_mac_ctxt_cmd_common(struct iwm_softc *sc, struct iwm_node *in, struct iwm_mac_ctx_cmd *cmd, uint32_t action);
void iwm_mac_ctxt_cmd_fill_sta(struct iwm_softc *sc, struct iwm_node *in, struct iwm_mac_data_sta *sta, int assoc);
int iwm_mac_ctxt_cmd(struct iwm_softc *sc, struct iwm_node *in, uint32_t action, int assoc);
int iwm_update_quotas(struct iwm_softc *sc, struct iwm_node *in, int running);
int iwm_phy_ctxt_update(struct iwm_softc *sc, struct iwm_phy_ctxt *phyctxt, struct ieee80211_channel *chan, uint8_t chains_static, uint8_t chains_dynamic, uint32_t apply_time, uint8_t sco, uint8_t vht_chan_width);
int iwm_auth(struct iwm_softc *sc);
int iwm_deauth(struct iwm_softc *sc);
void iwm_setrates(struct iwm_node *in, int async);
void iwm_endscan(struct iwm_softc *sc);
void iwm_fill_sf_command(struct iwm_softc *sc, struct iwm_sf_cfg_cmd *sf_cmd, struct ieee80211_node *ni);
int iwm_sf_config(struct iwm_softc *sc, int new_state);
int iwm_send_bt_init_conf(struct iwm_softc *sc);
int iwm_send_soc_conf(struct iwm_softc *sc);
int iwm_send_update_mcc_cmd(struct iwm_softc *sc, const char *alpha2);
int iwm_send_temp_report_ths_cmd(struct iwm_softc *sc);
void iwm_tt_tx_backoff(struct iwm_softc *sc, uint32_t backoff);
void iwm_free_fw_paging(struct iwm_softc *sc);
int iwm_fill_paging_mem(struct iwm_softc *sc, const struct iwm_fw_sects *image);
int iwm_alloc_fw_paging_mem(struct iwm_softc *sc, const struct iwm_fw_sects *image);
int iwm_save_fw_paging(struct iwm_softc *sc, const struct iwm_fw_sects *fw);
int iwm_send_paging_cmd(struct iwm_softc *sc, const struct iwm_fw_sects *fw);
int iwm_init_hw(struct iwm_softc *sc);
int iwm_allow_mcast(struct iwm_softc *sc);
void iwm_nic_umac_error(struct iwm_softc *sc);
const char * iwm_desc_lookup(uint32_t num);
void iwm_nic_error(struct iwm_softc *sc);
void iwm_dump_driver_status(struct iwm_softc *sc);
int iwm_rx_pkt_valid(struct iwm_rx_packet *pkt);
int iwm_intr(void *arg);
