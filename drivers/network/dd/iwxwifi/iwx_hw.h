/*
 * PROJECT:     LinOS NT Intel Wi-Fi 6 Native 802.11 Miniport
 * LICENSE:     ISC (see iwx_hw.c)
 * PURPOSE:     Functions of the OpenBSD iwx(4) hardware code and what the port adds to them
 */

#pragma once

/* The 802.11 layer is the one of iwmwifi, it knows the hardware as struct iwm_softc */
#define iwm_softc iwx_softc
#include "bsd.h"
#include "log.h"
#include "if_iwxreg.h"
#include "if_iwxvar.h"

#define DEVNAME(s) "IWXWIFI"
#define DPRINTF(x) ((void)0)
#define DPRINTFN(n, x) ((void)0)

struct iwx_rate {
	uint16_t rate;
	uint8_t plcp;
	uint8_t ht_plcp;
};
extern const struct iwx_rate iwx_rates[];
extern const int iwx_rate_count;

/* port.c */
int iwx_dma_contig_alloc(struct iwx_softc *sc, struct iwx_dma_info *dma, bus_size_t size, bus_size_t alignment);
void iwx_dma_contig_free(struct iwx_dma_info *dma);
void iwx_reset_tx_ring(struct iwx_softc *sc, struct iwx_tx_ring *ring);
void iwx_txd_done(struct iwx_softc *sc, struct iwx_tx_data *txd, int ok);
void iwx_ict_reset(struct iwx_softc *sc);
int iwx_mimo_enabled(struct iwx_softc *sc);
uint8_t iwx_get_vht_ctrl_pos(struct ieee80211com *ic, struct ieee80211_channel *chan);
int iwx_send_cmd(struct iwx_softc *sc, struct iwx_host_cmd *hcmd);
void iwx_notif_intr(struct iwx_softc *sc);

/* iwx_hw.c */
uint8_t iwx_lookup_cmd_ver(struct iwx_softc *sc, uint8_t grp, uint8_t cmd);
uint8_t iwx_lookup_notif_ver(struct iwx_softc *sc, uint8_t grp, uint8_t cmd);
int iwx_store_cscheme(struct iwx_softc *sc, uint8_t *data, size_t dlen);
int iwx_ctxt_info_alloc_dma(struct iwx_softc *sc, const struct iwx_fw_onesect *sec, struct iwx_dma_info *dram);
void iwx_ctxt_info_free_paging(struct iwx_softc *sc);
int iwx_get_num_sections(const struct iwx_fw_sects *fws, int start);
int iwx_init_fw_sec(struct iwx_softc *sc, const struct iwx_fw_sects *fws, struct iwx_context_info_dram *ctxt_dram);
void iwx_fw_version_str(char *buf, size_t bufsize, uint32_t major, uint32_t minor, uint32_t api);
int iwx_alloc_fw_monitor_block(struct iwx_softc *sc, uint8_t max_power, uint8_t min_power);
int iwx_alloc_fw_monitor(struct iwx_softc *sc, uint8_t max_power);
int iwx_apply_debug_destination(struct iwx_softc *sc);
void iwx_set_ltr(struct iwx_softc *sc);
int iwx_ctxt_info_init(struct iwx_softc *sc, const struct iwx_fw_sects *fws);
int iwx_ctxt_info_gen3_init(struct iwx_softc *sc, const struct iwx_fw_sects *fws);
void iwx_ctxt_info_free_fw_img(struct iwx_softc *sc);
int iwx_firmware_store_section(struct iwx_softc *sc, enum iwx_ucode_type type, uint8_t *data, size_t dlen);
int iwx_set_default_calib(struct iwx_softc *sc, const void *data);
void iwx_fw_info_free(struct iwx_fw_info *fw);
int iwx_read_firmware(struct iwx_softc *sc);
uint32_t iwx_prph_addr_mask(struct iwx_softc *sc);
uint32_t iwx_read_prph_unlocked(struct iwx_softc *sc, uint32_t addr);
uint32_t iwx_read_prph(struct iwx_softc *sc, uint32_t addr);
void iwx_write_prph_unlocked(struct iwx_softc *sc, uint32_t addr, uint32_t val);
void iwx_write_prph(struct iwx_softc *sc, uint32_t addr, uint32_t val);
uint32_t iwx_read_umac_prph_unlocked(struct iwx_softc *sc, uint32_t addr);
uint32_t iwx_read_umac_prph(struct iwx_softc *sc, uint32_t addr);
void iwx_write_umac_prph_unlocked(struct iwx_softc *sc, uint32_t addr, uint32_t val);
void iwx_write_umac_prph(struct iwx_softc *sc, uint32_t addr, uint32_t val);
int iwx_read_mem(struct iwx_softc *sc, uint32_t addr, void *buf, int dwords);
int iwx_write_mem(struct iwx_softc *sc, uint32_t addr, const void *buf, int dwords);
int iwx_write_mem32(struct iwx_softc *sc, uint32_t addr, uint32_t val);
int iwx_poll_bit(struct iwx_softc *sc, int reg, uint32_t bits, uint32_t mask, int timo);
int iwx_nic_lock(struct iwx_softc *sc);
void iwx_nic_assert_locked(struct iwx_softc *sc);
void iwx_nic_unlock(struct iwx_softc *sc);
int iwx_set_bits_mask_prph(struct iwx_softc *sc, uint32_t reg, uint32_t bits, uint32_t mask);
int iwx_set_bits_prph(struct iwx_softc *sc, uint32_t reg, uint32_t bits);
int iwx_clear_bits_prph(struct iwx_softc *sc, uint32_t reg, uint32_t bits);
void iwx_disable_rx_dma(struct iwx_softc *sc);
void iwx_reset_rx_ring(struct iwx_softc *sc, struct iwx_rx_ring *ring);
void iwx_enable_rfkill_int(struct iwx_softc *sc);
int iwx_check_rfkill(struct iwx_softc *sc);
void iwx_enable_interrupts(struct iwx_softc *sc);
void iwx_enable_fwload_interrupt(struct iwx_softc *sc);
void iwx_restore_interrupts(struct iwx_softc *sc);
void iwx_disable_interrupts(struct iwx_softc *sc);
int iwx_set_hw_ready(struct iwx_softc *sc);
int iwx_prepare_card_hw(struct iwx_softc *sc);
int iwx_force_power_gating(struct iwx_softc *sc);
void iwx_apm_config(struct iwx_softc *sc);
int iwx_apm_init(struct iwx_softc *sc);
void iwx_apm_stop(struct iwx_softc *sc);
void iwx_init_msix_hw(struct iwx_softc *sc);
void iwx_conf_msix_hw(struct iwx_softc *sc, int stopped);
int iwx_clear_persistence_bit(struct iwx_softc *sc);
void iwx_sw_reset(struct iwx_softc *sc);
int iwx_start_hw(struct iwx_softc *sc);
void iwx_stop_device(struct iwx_softc *sc);
void iwx_nic_config(struct iwx_softc *sc);
int iwx_nic_rx_init(struct iwx_softc *sc);
int iwx_nic_init(struct iwx_softc *sc);
int iwx_enable_txq(struct iwx_softc *sc, int sta_id, int qid, int tid, int num_slots);
int iwx_disable_txq(struct iwx_softc *sc, int sta_id, int qid, uint8_t tid);
void iwx_post_alive(struct iwx_softc *sc);
int iwx_schedule_session_protection(struct iwx_softc *sc, struct iwx_node *in, uint32_t duration_tu);
void iwx_unprotect_session(struct iwx_softc *sc, struct iwx_node *in);
uint8_t iwx_fw_valid_tx_ant(struct iwx_softc *sc);
uint8_t iwx_fw_valid_rx_ant(struct iwx_softc *sc);
int iwx_fw_num_ant(uint8_t ant);
void iwx_init_channel_map(struct iwx_softc *sc, uint16_t *channel_profile_v3, uint32_t *channel_profile_v4, int nchan_profile);
void iwx_set_mac_addr_from_csr(struct iwx_softc *sc, struct iwx_nvm_data *data);
int iwx_is_valid_mac_addr(const uint8_t *addr);
void iwx_flip_hw_address(uint32_t mac_addr0, uint32_t mac_addr1, uint8_t *dest);
int iwx_nvm_get(struct iwx_softc *sc);
int iwx_load_firmware(struct iwx_softc *sc);
int iwx_start_fw(struct iwx_softc *sc);
int iwx_pnvm_setup_fragmented(struct iwx_softc *sc, uint8_t **pnvm_data, size_t *pnvm_size, int pnvm_segs);
int iwx_pnvm_setup(struct iwx_softc *sc, uint8_t **pnvm_data, size_t *pnvm_size, int pnvm_segs);
int iwx_pnvm_handle_section(struct iwx_softc *sc, const uint8_t *data, size_t len);
int iwx_pnvm_parse(struct iwx_softc *sc, const uint8_t *data, size_t len);
void iwx_ctxt_info_gen3_set_pnvm(struct iwx_softc *sc);
int iwx_load_pnvm(struct iwx_softc *sc);
int iwx_send_tx_ant_cfg(struct iwx_softc *sc, uint8_t valid_tx_ant);
int iwx_send_phy_cfg_cmd(struct iwx_softc *sc);
int iwx_send_dqa_cmd(struct iwx_softc *sc);
int iwx_load_ucode_wait_alive(struct iwx_softc *sc);
int iwx_run_init_mvm_ucode(struct iwx_softc *sc, int readnvm);
int iwx_config_ltr(struct iwx_softc *sc);
void iwx_update_rx_desc(struct iwx_softc *sc, struct iwx_rx_ring *ring, int idx);
int iwx_rxmq_get_signal_strength(struct iwx_softc *sc, struct iwx_rx_mpdu_desc *desc);
void iwx_rx_rx_phy_cmd(struct iwx_softc *sc, struct iwx_rx_packet *pkt, struct iwx_rx_data *data);
int iwx_get_noise(const struct iwx_statistics_rx_non_phy *stats);
void iwx_clear_tx_desc(struct iwx_softc *sc, struct iwx_tx_ring *ring, int idx);
void iwx_txq_advance(struct iwx_softc *sc, struct iwx_tx_ring *ring, uint16_t idx);
int iwx_binding_cmd(struct iwx_softc *sc, struct iwx_node *in, uint32_t action);
int iwx_phy_ctxt_cmd_uhb_v3_v4(struct iwx_softc *sc, struct iwx_phy_ctxt *ctxt, uint8_t chains_static, uint8_t chains_dynamic, uint32_t action, uint8_t sco, uint8_t vht_chan_width, int cmdver);
int iwx_phy_ctxt_cmd_v3_v4(struct iwx_softc *sc, struct iwx_phy_ctxt *ctxt, uint8_t chains_static, uint8_t chains_dynamic, uint32_t action, uint8_t sco, uint8_t vht_chan_width, int cmdver);
int iwx_phy_ctxt_cmd(struct iwx_softc *sc, struct iwx_phy_ctxt *ctxt, uint8_t chains_static, uint8_t chains_dynamic, uint32_t action, uint32_t apply_time, uint8_t sco, uint8_t vht_chan_width);
int iwx_send_cmd_pdu(struct iwx_softc *sc, uint32_t id, uint32_t flags, uint16_t len, const void *data);
int iwx_send_cmd_status(struct iwx_softc *sc, struct iwx_host_cmd *cmd, uint32_t *status);
int iwx_send_cmd_pdu_status(struct iwx_softc *sc, uint32_t id, uint16_t len, const void *data, uint32_t *status);
void iwx_free_resp(struct iwx_softc *sc, struct iwx_host_cmd *hcmd);
uint32_t iwx_fw_rateidx_ofdm(uint8_t rval);
uint32_t iwx_fw_rateidx_cck(uint8_t rval);
void iwx_tx_update_byte_tbl(struct iwx_softc *sc, struct iwx_tx_ring *txq, int idx, uint16_t byte_cnt, uint16_t num_tbs);
int iwx_flush_sta_tids(struct iwx_softc *sc, int sta_id, uint16_t tids);
int iwx_drain_sta(struct iwx_softc *sc, struct iwx_node* in, int drain);
int iwx_flush_sta(struct iwx_softc *sc, struct iwx_node *in);
int iwx_beacon_filter_send_cmd(struct iwx_softc *sc, struct iwx_beacon_filter_cmd *cmd);
int iwx_update_beacon_abort(struct iwx_softc *sc, struct iwx_node *in, int enable);
int iwx_set_pslevel(struct iwx_softc *sc, int dtim, int level, int async);
int iwx_enable_beacon_filter(struct iwx_softc *sc, struct iwx_node *in);
int iwx_disable_beacon_filter(struct iwx_softc *sc);
int iwx_add_sta_cmd(struct iwx_softc *sc, struct iwx_node *in, int update);
void iwx_mld_modify_link_fill(struct iwx_softc *sc, struct iwx_node *in, struct iwx_link_config_cmd *cmd, int changes, int active);
int iwx_mld_add_sta_cmd(struct iwx_softc *sc, struct iwx_node *in, int update);
int iwx_rm_sta_cmd(struct iwx_softc *sc, struct iwx_node *in);
int iwx_rm_sta(struct iwx_softc *sc, struct iwx_node *in);
int iwx_mld_rm_sta_cmd(struct iwx_softc *sc, struct iwx_node *in);
uint8_t iwx_umac_scan_fill_channels(struct iwx_softc *sc, struct iwx_scan_channel_cfg_umac *chan, size_t chan_nitems, int n_ssids, uint32_t channel_cfg_flags);
uint8_t iwx_umac_scan_fill_channels_v5(struct iwx_softc *sc, struct iwx_scan_channel_cfg_umac_v5 *chan, size_t chan_nitems, int n_ssids, uint32_t channel_cfg_flags);
int iwx_fill_probe_req(struct iwx_softc *sc, struct iwx_scan_probe_req *preq);
int iwx_config_umac_scan_reduced(struct iwx_softc *sc);
uint16_t iwx_scan_umac_flags_v2(struct iwx_softc *sc, int bgscan);
void iwx_scan_umac_dwell_v10(struct iwx_softc *sc, struct iwx_scan_general_params_v10 *general_params, int bgscan);
void iwx_scan_umac_dwell_v11(struct iwx_softc *sc, struct iwx_scan_general_params_v11 *general_params, int bgscan);
void iwx_scan_umac_fill_general_p_v10(struct iwx_softc *sc, struct iwx_scan_general_params_v10 *gp, uint16_t gen_flags, int bgscan);
void iwx_scan_umac_fill_general_p_v11(struct iwx_softc *sc, struct iwx_scan_general_params_v11 *gp, uint16_t gen_flags, int bgscan);
void iwx_scan_umac_fill_ch_p_v6(struct iwx_softc *sc, struct iwx_scan_channel_params_v6 *cp, uint32_t channel_cfg_flags, int n_ssid);
void iwx_scan_umac_fill_ch_p_v7(struct iwx_softc *sc, struct iwx_scan_channel_params_v7 *cp, uint32_t channel_cfg_flags, int n_ssid);
int iwx_umac_scan_v14(struct iwx_softc *sc, int bgscan);
int iwx_umac_scan_v17(struct iwx_softc *sc, int bgscan);
void iwx_mcc_update(struct iwx_softc *sc, struct iwx_mcc_chub_notif *notif);
uint8_t iwx_ridx2rate(struct ieee80211_rateset *rs, int ridx);
int iwx_rval2ridx(int rval);
void iwx_ack_rates(struct iwx_softc *sc, struct iwx_node *in, int *cck_rates, int *ofdm_rates);
void iwx_mac_ctxt_cmd_common(struct iwx_softc *sc, struct iwx_node *in, struct iwx_mac_ctx_cmd *cmd, uint32_t action);
void iwx_mac_ctxt_cmd_fill_sta(struct iwx_softc *sc, struct iwx_node *in, struct iwx_mac_data_sta *sta, int assoc);
int iwx_mac_ctxt_cmd(struct iwx_softc *sc, struct iwx_node *in, uint32_t action, int assoc);
int iwx_mld_mac_ctxt_cmd(struct iwx_softc *sc, struct iwx_node *in, uint32_t action, int assoc);
int iwx_send_statistics_cmd_clear(struct iwx_softc *sc);
int iwx_send_system_statistics_cmd_clear(struct iwx_softc *sc);
int iwx_clear_statistics(struct iwx_softc *sc);
int iwx_initiate_scan(struct iwx_softc *sc, int bgscan);
int iwx_enable_mgmt_queue(struct iwx_softc *sc);
int iwx_disable_mgmt_queue(struct iwx_softc *sc);
int iwx_rs_rval2idx(uint8_t rval);
int iwx_phy_send_rlc(struct iwx_softc *sc, struct iwx_phy_ctxt *phyctxt, uint8_t chains_static, uint8_t chains_dynamic);
int iwx_phy_ctxt_update(struct iwx_softc *sc, struct iwx_phy_ctxt *phyctxt, struct ieee80211_channel *chan, uint8_t chains_static, uint8_t chains_dynamic, uint32_t apply_time, uint8_t sco, uint8_t vht_chan_width);
int iwx_auth(struct iwx_softc *sc);
int iwx_deauth(struct iwx_softc *sc);
void iwx_endscan(struct iwx_softc *sc);
void iwx_fill_sf_command(struct iwx_softc *sc, struct iwx_sf_cfg_cmd *sf_cmd, struct ieee80211_node *ni);
int iwx_sf_config(struct iwx_softc *sc, int new_state);
int iwx_send_bt_init_conf(struct iwx_softc *sc);
int iwx_send_soc_conf(struct iwx_softc *sc);
int iwx_send_update_mcc_cmd(struct iwx_softc *sc, const char *alpha2);
int iwx_send_temp_report_ths_cmd(struct iwx_softc *sc);
int iwx_init_hw(struct iwx_softc *sc);
int iwx_allow_mcast(struct iwx_softc *sc);
void iwx_nic_umac_error(struct iwx_softc *sc);
const char * iwx_desc_lookup(uint32_t num);
void iwx_nic_error(struct iwx_softc *sc);
int iwx_rx_pkt_valid(struct iwx_rx_packet *pkt);
int iwx_intr(void *arg);
int iwx_intr_msix(void *arg);
void iwx_get_crf_id(struct iwx_softc *sc);
const struct iwx_device_cfg * iwx_find_device_cfg(struct iwx_softc *sc);
