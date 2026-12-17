/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief USP MAC readback and radio configuration.
 */

#include <zephyr/sys/byteorder.h>

#include "lorawan_backend_usp_priv.h"
#include "lorawan_backend_usp_lbm.h"

#define STACK_ID RZI_LORAWAN_USP_STACK_ID

int usp_get_active_channel_mask(uint16_t *mask)
{
	uint8_t enabled[RZI_LORAWAN_FIXED_PLAN_CHANNELS / 8U];
	smtc_modem_region_t region;
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_get_region(STACK_ID, &region));
	if (rc != 0) {
		return rzi_lorawan_usp_unlock(rc);
	}
	if (region != SMTC_MODEM_REGION_US_915 && region != SMTC_MODEM_REGION_AU_915) {
		return rzi_lorawan_usp_unlock(-RZI_ERR_NOT_SUPPORTED);
	}
	if (!rzi_usp_lbm_active_channels(STACK_ID, enabled, sizeof(enabled))) {
		return rzi_lorawan_usp_unlock(-RZI_ERR_IO);
	}
	for (size_t i = 0; i < sizeof(enabled) / 2U; ++i) {
		mask[i] = sys_get_le16(&enabled[i * 2U]);
	}
	mask[RZI_LORAWAN_FIXED_PLAN_WORDS - 1U] = enabled[sizeof(enabled) - 1U];
	return rzi_lorawan_usp_unlock(0);
}

int usp_get_tx_power(uint8_t *tx_power)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	*tx_power = lorawan_api_next_power_get(STACK_ID);
	return rzi_lorawan_usp_unlock(0);
}

int usp_get_dev_nonce(uint16_t *dev_nonce)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	*dev_nonce = lorawan_api_devnonce_get(STACK_ID);
	return rzi_lorawan_usp_unlock(0);
}

int usp_get_rx_delay(bool join, bool second, uint32_t *delay_ms)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	uint32_t seconds = rzi_usp_lbm_delay_s(STACK_ID, join);

	*delay_ms = (seconds + (second ? 1U : 0U)) * 1000U;
	return rzi_lorawan_usp_unlock(0);
}

int usp_get_rx2_data_rate(enum rzi_lorawan_data_rate *data_rate)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	uint8_t dr = rzi_usp_lbm_rx2_dr(STACK_ID);

	if (dr > RZI_LORAWAN_DR_15) {
		return rzi_lorawan_usp_unlock(-RZI_ERR_INVALID);
	}
	*data_rate = (enum rzi_lorawan_data_rate)dr;
	return rzi_lorawan_usp_unlock(0);
}

int usp_get_rx2_frequency(uint32_t *frequency_hz)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	*frequency_hz = rzi_usp_lbm_rx2_frequency(STACK_ID);
	return rzi_lorawan_usp_unlock(0);
}

int usp_get_join_backoff_bypass(bool *enabled)
{
	bool bypass;
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_get_join_duty_cycle_backoff_bypass(STACK_ID, &bypass));
	if (rc == 0) {
		*enabled = bypass;
	}
	return rzi_lorawan_usp_unlock(rc);
}

int usp_set_join_backoff_bypass(bool enabled)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_set_join_duty_cycle_backoff_bypass(STACK_ID, enabled));
	return rzi_lorawan_usp_unlock(rc);
}

int usp_get_public_network(bool *enabled)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	return rzi_lorawan_usp_unlock(
		rzi_usp_result(smtc_modem_get_network_type(STACK_ID, enabled)));
}

int usp_set_public_network(bool enabled)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	return rzi_lorawan_usp_unlock(
		rzi_usp_result(smtc_modem_set_network_type(STACK_ID, enabled)));
}

/* --- Listen before talk --------------------------------------------------- */

int usp_get_lbt(bool *enabled)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	return rzi_lorawan_usp_unlock(rzi_usp_result(smtc_modem_lbt_get_state(STACK_ID, enabled)));
}

int usp_set_lbt(bool enabled)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	return rzi_lorawan_usp_unlock(rzi_usp_result(smtc_modem_lbt_set_state(STACK_ID, enabled)));
}

int usp_get_lbt_rssi(int16_t *rssi_dbm)
{
	uint32_t duration_ms;
	uint32_t bw_hz;
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	return rzi_lorawan_usp_unlock(rzi_usp_result(
		smtc_modem_lbt_get_parameters(STACK_ID, &duration_ms, rssi_dbm, &bw_hz)));
}

int usp_set_lbt_rssi(int16_t rssi_dbm)
{
	uint32_t duration_ms;
	int16_t current;
	uint32_t bw_hz;
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(
		smtc_modem_lbt_get_parameters(STACK_ID, &duration_ms, &current, &bw_hz));
	if (rc != 0) {
		return rzi_lorawan_usp_unlock(rc);
	}
	return rzi_lorawan_usp_unlock(rzi_usp_result(
		smtc_modem_lbt_set_parameters(STACK_ID, duration_ms, rssi_dbm, bw_hz)));
}

int usp_get_lbt_scan_time(uint32_t *time_ms)
{
	int16_t threshold;
	uint32_t bw_hz;
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	return rzi_lorawan_usp_unlock(rzi_usp_result(
		smtc_modem_lbt_get_parameters(STACK_ID, time_ms, &threshold, &bw_hz)));
}

int usp_set_lbt_scan_time(uint32_t time_ms)
{
	int16_t threshold;
	uint32_t duration_ms;
	uint32_t bw_hz;
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(
		smtc_modem_lbt_get_parameters(STACK_ID, &duration_ms, &threshold, &bw_hz));
	if (rc != 0) {
		return rzi_lorawan_usp_unlock(rc);
	}
	return rzi_lorawan_usp_unlock(
		rzi_usp_result(smtc_modem_lbt_set_parameters(STACK_ID, time_ms, threshold, bw_hz)));
}
