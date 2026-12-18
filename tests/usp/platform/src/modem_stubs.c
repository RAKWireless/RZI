/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <zephyr/ztest.h>
#include <smtc_modem_api.h>
#include <smtc_modem_hal.h>
#include <smtc_rac_api.h>

#include "backend/usp/lorawan_backend_usp_priv.h"
#include "backend/usp/lorawan_backend_usp_lbm.h"
#include "usp_platform.h"

uint32_t smtc_modem_hal_get_time_in_ms(void)
{
	return k_uptime_get_32();
}

void smtc_modem_hal_start_radio_tcxo(void)
{
}

void smtc_modem_hal_set_ant_switch(bool tx)
{
	ARG_UNUSED(tx);
}

ralf_t *smtc_rac_get_radio(void)
{
	return NULL;
}

radio_planner_t *smtc_rac_get_rp(void)
{
	return NULL;
}

void rp_disable_failsafe(radio_planner_t *rp, bool disable)
{
	ARG_UNUSED(rp);
	ARG_UNUSED(disable);
}

smtc_rac_return_code_t smtc_rac_lock_radio_access(uint8_t id, smtc_rac_scheduler_config_t cfg)
{
	ARG_UNUSED(id);
	ARG_UNUSED(cfg);
	return SMTC_RAC_NOT_SUPPORTED;
}

smtc_rac_return_code_t smtc_rac_unlock_radio_access(uint8_t id)
{
	return smtc_rac_abort_radio_submit(id);
}

bool fail_rx_open;
unsigned int open_count;

uint8_t smtc_rac_open_radio(smtc_rac_priority_t priority)
{
	zassert_true(rzi_usp_is_ready(), "P2P allocated a radio before rzi_init()");
	if (fail_rx_open && priority == RAC_VERY_LOW_PRIORITY) {
		return UINT8_MAX;
	}
	open_count++;
	return priority;
}

smtc_rac_context_t *smtc_rac_get_context(uint8_t id)
{
	static smtc_rac_context_t tx, rx;

	return id == RAC_LOW_PRIORITY ? &tx : &rx;
}

smtc_rac_return_code_t smtc_rac_submit_radio_transaction(uint8_t id)
{
	ARG_UNUSED(id);
	return SMTC_RAC_SUCCESS;
}

smtc_rac_return_code_t smtc_rac_abort_radio_submit(uint8_t id)
{
	smtc_rac_get_context(id)->scheduler_config.callback_post_radio_transaction(
		RP_STATUS_TASK_ABORTED);
	return SMTC_RAC_SUCCESS;
}

smtc_rac_return_code_t smtc_rac_close_radio(uint8_t id)
{
	open_count--;
	ARG_UNUSED(id);
	return SMTC_RAC_SUCCESS;
}

uint16_t rzi_usp_region_rate_mask(uint8_t stack_id)
{
	ARG_UNUSED(stack_id);
	/* The simulated modem supports DR0 through DR5. */
	return BIT_MASK(6);
}

struct rzi_usp_beacon_frame modem_beacon;
uint32_t modem_beacon_count;
uint32_t modem_beacon_freq = 869525000;

uint8_t rzi_usp_lbm_beacon_dr(uint8_t stack)
{
	ARG_UNUSED(stack);
	return 3;
}

uint32_t rzi_usp_lbm_beacon_frequency(uint8_t stack)
{
	ARG_UNUSED(stack);
	return modem_beacon_freq;
}

uint32_t rzi_usp_lbm_beacon_count(uint8_t stack)
{
	ARG_UNUSED(stack);
	return modem_beacon_count;
}

bool rzi_usp_lbm_beacon_frame(uint8_t stack, struct rzi_usp_beacon_frame *frame)
{
	ARG_UNUSED(stack);
	*frame = modem_beacon;
	return frame->size > 0;
}

uint8_t modem_rx_delay_s = 3;
uint8_t modem_rx2_dr = 8;
uint16_t modem_nonce;

uint8_t rzi_usp_lbm_delay_s(uint8_t stack, bool join)
{
	ARG_UNUSED(stack);
	return join ? 5 : modem_rx_delay_s;
}

uint8_t rzi_usp_lbm_rx2_dr(uint8_t stack)
{
	ARG_UNUSED(stack);
	return modem_rx2_dr;
}

uint32_t rzi_usp_lbm_rx2_frequency(uint8_t stack)
{
	ARG_UNUSED(stack);
	return 923300000;
}

uint8_t lorawan_api_next_power_get(uint8_t stack)
{
	ARG_UNUSED(stack);
	return (uint8_t)-2;
}

uint16_t lorawan_api_devnonce_get(uint8_t stack)
{
	ARG_UNUSED(stack);
	return modem_nonce;
}

const struct rzi_lorawan_network_ops usp_network_ops = {
	.get_active_channel_mask = usp_get_active_channel_mask,
	.get_tx_power = usp_get_tx_power,
	.get_rx_delay = usp_get_rx_delay,
	.get_rx2_data_rate = usp_get_rx2_data_rate,
	.get_rx2_frequency = usp_get_rx2_frequency,
	.get_join_backoff_bypass = usp_get_join_backoff_bypass,
	.set_join_backoff_bypass = usp_set_join_backoff_bypass,
	.get_public_network = usp_get_public_network,
	.set_public_network = usp_set_public_network,
	.get_lbt = usp_get_lbt,
	.set_lbt = usp_set_lbt,
	.get_lbt_rssi = usp_get_lbt_rssi,
	.set_lbt_rssi = usp_set_lbt_rssi,
	.get_lbt_scan_time = usp_get_lbt_scan_time,
	.set_lbt_scan_time = usp_set_lbt_scan_time,
};

static bool modem_public = true;
static bool lbt_enabled;
static int16_t lbt_threshold = -80;
static uint32_t lbt_time_ms = 5;
static uint32_t lbt_bw_hz = 125000;
unsigned int lbt_writes;
unsigned int fail_lbt_read;

smtc_modem_return_code_t smtc_modem_get_network_type(uint8_t stack, bool *enabled)
{
	ARG_UNUSED(stack);
	*enabled = modem_public;
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_set_network_type(uint8_t stack, bool enabled)
{
	ARG_UNUSED(stack);
	modem_public = enabled;
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_lbt_get_state(uint8_t stack, bool *enabled)
{
	ARG_UNUSED(stack);
	*enabled = lbt_enabled;
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_lbt_set_state(uint8_t stack, bool enabled)
{
	ARG_UNUSED(stack);
	lbt_enabled = enabled;
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_lbt_get_parameters(uint8_t stack, uint32_t *ms,
						       int16_t *threshold, uint32_t *bw)
{
	ARG_UNUSED(stack);
	if (fail_lbt_read != 0 && --fail_lbt_read == 0) {
		return SMTC_MODEM_RC_FAIL;
	}
	*ms = lbt_time_ms;
	*threshold = lbt_threshold;
	*bw = lbt_bw_hz;
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_lbt_set_parameters(uint8_t stack, uint32_t ms,
						       int16_t threshold, uint32_t bw)
{
	ARG_UNUSED(stack);
	lbt_writes++;
	lbt_time_ms = ms;
	lbt_threshold = threshold;
	lbt_bw_hz = bw;
	return SMTC_MODEM_RC_OK;
}

bool modem_otaa;
uint32_t modem_net_id;
uint8_t modem_channels[9];

bool rzi_usp_lbm_otaa_net_id(uint8_t stack, uint32_t *net_id)
{
	ARG_UNUSED(stack);
	if (modem_otaa) {
		*net_id = modem_net_id;
	}
	return modem_otaa;
}

bool rzi_usp_lbm_active_channels(uint8_t stack, uint8_t *mask, uint8_t bytes)
{
	ARG_UNUSED(stack);
	zassert_equal(bytes, sizeof(modem_channels));
	memcpy(mask, modem_channels, bytes);
	return true;
}

uint32_t lorawan_api_devaddr_get(uint8_t stack)
{
	ARG_UNUSED(stack);
	return 0;
}

smtc_se_return_code_t smtc_secure_element_get_key(smtc_se_key_identifier_t id,
						  uint8_t key[SMTC_SE_KEY_SIZE], uint8_t stack)
{
	ARG_UNUSED(id);
	ARG_UNUSED(key);
	ARG_UNUSED(stack);
	return SMTC_SE_RC_ERROR;
}

/* Class B and C share the same four LBM groups. */
struct rzi_lorawan_multicast_session modem_groups[4];
uint8_t modem_running;
uint8_t modem_waiting;
uint8_t fail_group_read_mask;
unsigned int modem_group_status_reads;

smtc_modem_return_code_t
smtc_modem_multicast_get_grp_config(uint8_t stack, smtc_modem_mc_grp_id_t group, uint32_t *addr)
{
	ARG_UNUSED(stack);
	*addr = modem_groups[group].dev_addr;
	return (fail_group_read_mask & BIT(group)) ? SMTC_MODEM_RC_FAIL : SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t
smtc_modem_multicast_set_grp_config(uint8_t stack, smtc_modem_mc_grp_id_t group, uint32_t addr,
				    const uint8_t nwk[SMTC_MODEM_KEY_LENGTH],
				    const uint8_t app[SMTC_MODEM_KEY_LENGTH])
{
	ARG_UNUSED(stack);
	ARG_UNUSED(nwk);
	ARG_UNUSED(app);
	modem_groups[group].dev_addr = addr;
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t
smtc_modem_multicast_class_c_get_session_status(uint8_t stack, smtc_modem_mc_grp_id_t group,
						bool *running, uint32_t *hz, uint8_t *dr)
{
	ARG_UNUSED(stack);
	modem_group_status_reads++;
	*running = (modem_running & BIT(group)) != 0;
	*hz = modem_groups[group].frequency_hz;
	*dr = modem_groups[group].data_rate;
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_multicast_class_b_get_session_status(
	uint8_t stack, smtc_modem_mc_grp_id_t group, bool *running, bool *waiting, uint32_t *hz,
	uint8_t *dr, smtc_modem_class_b_ping_slot_periodicity_t *periodicity)
{
	*waiting = (modem_waiting & BIT(group)) != 0;
	*periodicity = modem_groups[group].periodicity;
	return smtc_modem_multicast_class_c_get_session_status(stack, group, running, hz, dr);
}

smtc_modem_return_code_t smtc_modem_multicast_class_c_start_session(uint8_t stack,
								    smtc_modem_mc_grp_id_t group,
								    uint32_t hz, uint8_t dr)
{
	ARG_UNUSED(stack);
	modem_groups[group].frequency_hz = hz;
	modem_groups[group].data_rate = dr;
	modem_running |= BIT(group);
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t
smtc_modem_multicast_class_b_start_session(uint8_t stack, smtc_modem_mc_grp_id_t group, uint32_t hz,
					   uint8_t dr,
					   smtc_modem_class_b_ping_slot_periodicity_t periodicity)
{
	ARG_UNUSED(stack);
	modem_groups[group].frequency_hz = hz;
	modem_groups[group].data_rate = dr;
	modem_groups[group].periodicity = periodicity;
	modem_waiting |= BIT(group);
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_multicast_class_c_stop_session(uint8_t stack,
								   smtc_modem_mc_grp_id_t group)
{
	ARG_UNUSED(stack);
	modem_running &= ~BIT(group);
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_multicast_class_b_stop_session(uint8_t stack,
								   smtc_modem_mc_grp_id_t group)
{
	modem_waiting &= ~BIT(group);
	return smtc_modem_multicast_class_c_stop_session(stack, group);
}

smtc_modem_return_code_t smtc_modem_multicast_class_c_stop_all_sessions(uint8_t stack)
{
	ARG_UNUSED(stack);
	modem_running = 0;
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_multicast_class_b_stop_all_sessions(uint8_t stack)
{
	modem_waiting = 0;
	return smtc_modem_multicast_class_c_stop_all_sessions(stack);
}

uint8_t modem_dev_eui[8];
uint8_t modem_join_eui[8];
smtc_modem_region_t modem_read_region = SMTC_MODEM_REGION_EU_868;
bool fail_modem_read;

smtc_modem_return_code_t smtc_modem_get_region(uint8_t stack, smtc_modem_region_t *region)
{
	ARG_UNUSED(stack);
	*region = modem_read_region;
	return fail_modem_read ? SMTC_MODEM_RC_FAIL : SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_get_deveui(uint8_t stack, uint8_t eui[8])
{
	ARG_UNUSED(stack);
	memcpy(eui, modem_dev_eui, sizeof(modem_dev_eui));
	return fail_modem_read ? SMTC_MODEM_RC_FAIL : SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_get_joineui(uint8_t stack, uint8_t eui[8])
{
	ARG_UNUSED(stack);
	memcpy(eui, modem_join_eui, sizeof(modem_join_eui));
	return fail_modem_read ? SMTC_MODEM_RC_FAIL : SMTC_MODEM_RC_OK;
}

unsigned int deveui_calls;
unsigned int joineui_calls;
unsigned int nwkkey_calls;
uint8_t modem_nwkkey[16];

smtc_modem_return_code_t smtc_modem_set_deveui(uint8_t stack, const uint8_t eui[8])
{
	ARG_UNUSED(stack);
	deveui_calls++;
	memcpy(modem_dev_eui, eui, sizeof(modem_dev_eui));
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_set_joineui(uint8_t stack, const uint8_t eui[8])
{
	ARG_UNUSED(stack);
	joineui_calls++;
	memcpy(modem_join_eui, eui, sizeof(modem_join_eui));
	return SMTC_MODEM_RC_OK;
}

unsigned int appkey_calls;
uint8_t modem_appkey[16];
bool fail_next_nwkkey;

smtc_modem_return_code_t smtc_modem_set_appkey(uint8_t stack, const uint8_t key[16])
{
	ARG_UNUSED(stack);
	appkey_calls++;
	memcpy(modem_appkey, key, sizeof(modem_appkey));
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_set_nwkkey(uint8_t stack, const uint8_t key[16])
{
	nwkkey_calls++;
	if (fail_next_nwkkey) {
		fail_next_nwkkey = false;
		return SMTC_MODEM_RC_FAIL;
	}
	ARG_UNUSED(stack);
	memcpy(modem_nwkkey, key, sizeof(modem_nwkkey));
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_set_channel_mask(uint8_t stack, const uint8_t *mask,
						     uint8_t size)
{
	ARG_UNUSED(stack);
	ARG_UNUSED(mask);
	ARG_UNUSED(size);
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_debug_connect_with_abp(uint8_t stack, uint32_t addr,
							   uint8_t nwk[16], uint8_t app[16])
{
	ARG_UNUSED(stack);
	ARG_UNUSED(addr);
	ARG_UNUSED(nwk);
	ARG_UNUSED(app);
	return SMTC_MODEM_RC_OK;
}

unsigned int session_clears;

bool rzi_usp_lbm_clear_session(uint8_t stack)
{
	ARG_UNUSED(stack);
	session_clears++;
	return true;
}

void rzi_usp_lbm_select_otaa(uint8_t stack)
{
	ARG_UNUSED(stack);
}

smtc_modem_return_code_t smtc_modem_join_network(uint8_t stack)
{
	ARG_UNUSED(stack);
	return SMTC_MODEM_RC_OK;
}

unsigned int leave_calls;

smtc_modem_return_code_t smtc_modem_leave_network(uint8_t stack)
{
	ARG_UNUSED(stack);
	leave_calls++;
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t
smtc_modem_class_b_set_ping_slot_periodicity(uint8_t stack,
					     smtc_modem_class_b_ping_slot_periodicity_t periodicity)
{
	ARG_UNUSED(stack);
	ARG_UNUSED(periodicity);
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_class_b_get_ping_slot_periodicity(
	uint8_t stack, smtc_modem_class_b_ping_slot_periodicity_t *periodicity)
{
	ARG_UNUSED(stack);
	*periodicity = 0;
	return SMTC_MODEM_RC_OK;
}
