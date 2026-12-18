/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Access LBM structures and enums with the modem target's private configuration.
 */

#include <string.h>
#include <zephyr/sys/util.h>

#include "smtc_modem_hal.h"
#include "lorawan_api.h"
#include "modem_supervisor_light.h"
#include "smtc_real.h"
#include "smtc_duty_cycle.h"

#include "lorawan_backend_usp_lbm.h"

bool rzi_usp_lbm_otaa_net_id(uint8_t stack_id, uint32_t *net_id)
{
	const lr1_stack_mac_t *mac = lorawan_api_stack_mac_get(stack_id);

	/* The saved JoinNonce survives leave and ABP. Only use it for a live OTAA join. */
	if (mac->activation_mode != ACTIVATION_MODE_OTAA || mac->join_status != JOINED) {
		return false;
	}
	const uint8_t *id = &mac->join_nonce[3];

	*net_id = id[0] | ((uint32_t)id[1] << 8) | ((uint32_t)id[2] << 16);
	return true;
}

bool rzi_usp_lbm_active_channels(uint8_t stack_id, uint8_t *mask, uint8_t bytes)
{
	const smtc_real_t *real = lorawan_api_stack_mac_get(stack_id)->real;
	const uint8_t *enabled = real->real_ctx.channel_index_enabled_ctx;

	/* This is the committed MAC bitmap, independent of the user mask and TX rotation. */
	if (enabled == NULL || real->real_const.const_number_of_channel_bank != bytes) {
		return false;
	}
	memcpy(mask, enabled, bytes);
	return true;
}

uint8_t rzi_usp_lbm_delay_s(uint8_t stack_id, bool join)
{
	lr1_stack_mac_t *mac = lorawan_api_stack_mac_get(stack_id);

	return join ? smtc_real_get_rx1_join_delay(mac->real) : mac->rx1_delay_s;
}

uint8_t rzi_usp_lbm_rx2_dr(uint8_t stack_id)
{
	return lorawan_api_stack_mac_get(stack_id)->rx2_data_rate;
}

uint32_t rzi_usp_lbm_rx2_frequency(uint8_t stack_id)
{
	return lorawan_api_stack_mac_get(stack_id)->rx2_frequency;
}

#if defined(ADD_CLASS_B)
/* smtc_beacon_sniff_init registers this context in the stack's dedicated hook.
 * Read it under the USP lock without draining LBM's shared downlink FIFO.
 */
static const smtc_lr1_beacon_t *beacon_context(lr1_stack_mac_t *mac, uint8_t stack_id)
{
	const uint8_t id = RP_HOOK_ID_CLASS_B_BEACON + stack_id;
	const smtc_lr1_beacon_t *beacon = mac->rp->hooks[id];

	if (beacon == NULL || beacon->lr1_mac != mac || beacon->beacon_sniff_id_rp != id) {
		return NULL;
	}
	return beacon;
}

uint8_t rzi_usp_lbm_beacon_dr(uint8_t stack_id)
{
	return smtc_real_get_beacon_dr(lorawan_api_stack_mac_get(stack_id)->real);
}

uint32_t rzi_usp_lbm_beacon_frequency(uint8_t stack_id)
{
	lr1_stack_mac_t *mac = lorawan_api_stack_mac_get(stack_id);
	uint32_t epoch = 0;

	if (mac->beacon_freq_hz != 0) {
		return mac->beacon_freq_hz;
	}
	if (smtc_real_is_beacon_hopping(mac->real)) {
		const smtc_lr1_beacon_t *beacon = beacon_context(mac, stack_id);
		uint32_t fraction;

		if (beacon != NULL && beacon->started) {
			epoch = beacon->beacon_epoch_time;
		} else if (lorawan_api_convert_rtc_to_gps_epoch_time(
				   smtc_modem_hal_get_time_in_ms(), &epoch, &fraction, stack_id)) {
			epoch += BEACON_PERIOD_S - epoch % BEACON_PERIOD_S;
		} else {
			return 0;
		}
	}
	return smtc_real_get_beacon_frequency(mac->real, epoch);
}

uint32_t rzi_usp_lbm_beacon_count(uint8_t stack_id)
{
	smtc_beacon_statistics_t stats;

	lorawan_api_beacon_get_statistics(&stats, stack_id);
	return stats.nb_beacon_received;
}

bool rzi_usp_lbm_beacon_frame(uint8_t stack_id, struct rzi_usp_beacon_frame *frame)
{
	lr1_stack_mac_t *mac = lorawan_api_stack_mac_get(stack_id);
	const smtc_lr1_beacon_t *beacon = beacon_context(mac, stack_id);
	lr1mac_bandwidth_t bw;

	if (beacon == NULL || beacon->beacon_buffer_length == 0 ||
	    beacon->beacon_buffer_length > sizeof(frame->data)) {
		return false;
	}
	smtc_real_lora_dr_to_sf_bw(mac->real, smtc_real_get_beacon_dr(mac->real), &frame->sf, &bw);
	frame->size = beacon->beacon_buffer_length;
	memcpy(frame->data, beacon->beacon_buffer, frame->size);
	return true;
}
#endif

bool rzi_usp_lbm_clear_session(uint8_t stack_id)
{
	static const smtc_se_key_identifier_t keys[] = {
		SMTC_SE_NWK_S_ENC_KEY,   SMTC_SE_APP_S_KEY,   SMTC_SE_F_NWK_S_INT_KEY,
		SMTC_SE_S_NWK_S_INT_KEY, SMTC_SE_J_S_INT_KEY, SMTC_SE_J_S_ENC_KEY,
	};
	static const uint8_t zero[SMTC_SE_KEY_SIZE];

	for (size_t i = 0; i < ARRAY_SIZE(keys); ++i) {
		if (smtc_secure_element_set_key(keys[i], zero, stack_id) != SMTC_SE_RC_SUCCESS) {
			return false;
		}
	}
	/* The DevAddr setter only accepts ABP. Do not change activation mode. */
	lorawan_api_stack_mac_get(stack_id)->dev_addr = 0;
	return true;
}

void rzi_usp_lbm_select_otaa(uint8_t stack_id)
{
	lorawan_api_set_activation_mode(ACTIVATION_MODE_OTAA, stack_id);
}

bool rzi_usp_lbm_join_running(uint8_t stack_id)
{
	const stask_manager *supervisor = modem_supervisor_get_task();

	/*
	 * Under the engine lock, next_task_id identifies the launched task through
	 * its update (including RX1/RX2). A future retry leaves it idle or owned
	 * by another task, even though the modem still reports JOINING.
	 */
	return supervisor->next_task_id == JOIN_TASK + stack_id * NUMBER_OF_TASKS;
}

bool rzi_usp_lbm_duty_cycle_enabled(void)
{
	return smtc_duty_cycle_enable_get() == SMTC_DTC_ENABLED;
}

uint16_t rzi_usp_region_rate_mask(uint8_t stack_id)
{
	lr1_stack_mac_t *mac = lorawan_api_stack_mac_get(stack_id);
	uint16_t mask = 0;

	for (uint8_t dr = 0; dr < 16; ++dr) {
		if (smtc_real_is_tx_dr_valid(mac->real, dr) == OKLORAWAN) {
			mask |= (uint16_t)(1U << dr);
		}
	}
	return mask;
}
