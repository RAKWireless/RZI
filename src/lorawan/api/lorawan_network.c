/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief LoRaWAN network-parameter and link-control public implementation.
 */

#include <errno.h>
#include <string.h>
#include <zephyr/kernel.h>

#include <zephyr/sys/util.h>

#include <rzi/lorawan/lorawan.h>

#include "../backend/lorawan_backend.h"
#include "../lorawan_priv.h"
#include "../lorawan_settings.h"

/* Resolves to NULL when the backend has no network table. */
#define NETWORK_OP(member)                                                                         \
	(rzi_lorawan_backend.network != NULL ? rzi_lorawan_backend.network->member : NULL)

/* Readiness-check, then call the op or report it unsupported. */
#define CALL_NETWORK_OP(member, ...)                                                               \
	do {                                                                                       \
		int rc_ = rzi_lorawan_check_ready();                                               \
                                                                                                   \
		if (rc_ != 0) {                                                                    \
			return rc_;                                                                \
		}                                                                                  \
		if (NETWORK_OP(member) == NULL) {                                                  \
			return -RZI_ERR_NOT_SUPPORTED;                                             \
		}                                                                                  \
		return NETWORK_OP(member)(__VA_ARGS__);                                            \
	} while (false)

/* RUI3 parameters no current backend implements; see lorawan.h. */
static int unsupported(void)
{
	int rc = rzi_lorawan_check_ready();

	return rc != 0 ? rc : -RZI_ERR_NOT_SUPPORTED;
}

static int check_uplink_data_rate(enum rzi_lorawan_data_rate data_rate)
{
	uint16_t mask = 0;
	int rc;

	if ((unsigned int)data_rate > RZI_LORAWAN_DR_15) {
		return -RZI_ERR_INVALID;
	}
	if (NETWORK_OP(get_enabled_data_rates) == NULL) {
		return 0;
	}
	rc = NETWORK_OP(get_enabled_data_rates)(&mask);
	if (rc != 0) {
		return rc;
	}
	return (mask & (1U << data_rate)) != 0U ? 0 : -RZI_ERR_INVALID;
}

static bool distribution_valid(const uint8_t *distribution)
{
	if (distribution == NULL) {
		return false;
	}
	for (size_t i = 0; i < RZI_LORAWAN_DR_DISTRIBUTION_LENGTH; ++i) {
		if (distribution[i] > 15U) {
			return false;
		}
	}
	return true;
}

int rzi_lorawan_get_adr(bool *enabled)
{
	if (enabled == NULL) {
		return -RZI_ERR_INVALID;
	}
	CALL_NETWORK_OP(get_adr, enabled);
}

int rzi_lorawan_set_adr(bool enabled)
{
	if (rzi_lorawan_backend.prejoin && NETWORK_OP(set_adr)) {
		return rzi_lorawan_prejoin_set(RZI_LORAWAN_PREJOIN_ADR, enabled, NULL);
	}
	CALL_NETWORK_OP(set_adr, enabled);
}

int rzi_lorawan_get_data_rate(enum rzi_lorawan_data_rate *data_rate)
{
	if (data_rate == NULL) {
		return -RZI_ERR_INVALID;
	}
	CALL_NETWORK_OP(get_data_rate, data_rate);
}

int rzi_lorawan_set_data_rate(enum rzi_lorawan_data_rate data_rate)
{
	int rc = rzi_lorawan_check_ready();

	if (rc != 0) {
		return rc;
	}
	if (NETWORK_OP(set_data_rate) == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	if (rzi_lorawan_backend.prejoin) {
		if ((unsigned int)data_rate > RZI_LORAWAN_DR_15) {
			return -RZI_ERR_INVALID;
		}
		return rzi_lorawan_prejoin_set(RZI_LORAWAN_PREJOIN_DATA_RATE, data_rate, NULL);
	}
	rc = check_uplink_data_rate(data_rate);
	if (rc != 0) {
		return rc;
	}
	return NETWORK_OP(set_data_rate)(data_rate);
}

int rzi_lorawan_get_tx_power(uint8_t *tx_power)
{
	if (tx_power == NULL) {
		return -RZI_ERR_INVALID;
	}
	CALL_NETWORK_OP(get_tx_power, tx_power);
}

int rzi_lorawan_set_tx_power(uint8_t tx_power)
{
	ARG_UNUSED(tx_power);
	return unsupported();
}

int rzi_lorawan_get_duty_cycle(bool *enabled)
{
	if (enabled == NULL) {
		return -RZI_ERR_INVALID;
	}
	CALL_NETWORK_OP(get_duty_cycle, enabled);
}

int rzi_lorawan_set_duty_cycle(bool enabled)
{
	CALL_NETWORK_OP(set_duty_cycle, enabled);
}

int rzi_lorawan_get_rx1_delay(uint32_t *delay_ms)
{
	if (delay_ms == NULL) {
		return -RZI_ERR_INVALID;
	}
	CALL_NETWORK_OP(get_rx_delay, false, false, delay_ms);
}

int rzi_lorawan_set_rx1_delay(uint32_t delay_ms)
{
	ARG_UNUSED(delay_ms);
	return unsupported();
}

int rzi_lorawan_get_rx2_delay(uint32_t *delay_ms)
{
	if (delay_ms == NULL) {
		return -RZI_ERR_INVALID;
	}
	CALL_NETWORK_OP(get_rx_delay, false, true, delay_ms);
}

int rzi_lorawan_set_rx2_delay(uint32_t delay_ms)
{
	ARG_UNUSED(delay_ms);
	return unsupported();
}

int rzi_lorawan_get_rx2_data_rate(enum rzi_lorawan_data_rate *data_rate)
{
	if (data_rate == NULL) {
		return -RZI_ERR_INVALID;
	}
	CALL_NETWORK_OP(get_rx2_data_rate, data_rate);
}

int rzi_lorawan_set_rx2_data_rate(enum rzi_lorawan_data_rate data_rate)
{
	ARG_UNUSED(data_rate);
	return unsupported();
}

int rzi_lorawan_get_rx2_frequency(uint32_t *frequency_hz)
{
	if (frequency_hz == NULL) {
		return -RZI_ERR_INVALID;
	}
	CALL_NETWORK_OP(get_rx2_frequency, frequency_hz);
}

int rzi_lorawan_set_rx2_frequency(uint32_t frequency_hz)
{
	ARG_UNUSED(frequency_hz);
	return unsupported();
}

int rzi_lorawan_get_join_accept_delay1(uint32_t *delay_ms)
{
	if (delay_ms == NULL) {
		return -RZI_ERR_INVALID;
	}
	CALL_NETWORK_OP(get_rx_delay, true, false, delay_ms);
}

int rzi_lorawan_set_join_accept_delay1(uint32_t delay_ms)
{
	ARG_UNUSED(delay_ms);
	return unsupported();
}

int rzi_lorawan_get_join_accept_delay2(uint32_t *delay_ms)
{
	if (delay_ms == NULL) {
		return -RZI_ERR_INVALID;
	}
	CALL_NETWORK_OP(get_rx_delay, true, true, delay_ms);
}

int rzi_lorawan_set_join_accept_delay2(uint32_t delay_ms)
{
	ARG_UNUSED(delay_ms);
	return unsupported();
}

/* Apply only explicit overrides, with LBT and CSMA parameters in place before enabling it. */
enum network_setting {
	PUBLIC_NETWORK,
	LBT_RSSI,
	LBT_SCAN_TIME,
	LBT_ENABLED,
	CSMA_PARAMS,
	CSMA_ENABLED,
};

union network_value {
	bool enabled;
	int16_t rssi;
	uint32_t time_ms;
	struct rzi_lorawan_csma_params csma;
};

BUILD_ASSERT(sizeof(bool) == 1);
/* Settings wire order: channel changes, backoff flag, backoff count. */
BUILD_ASSERT(sizeof(struct rzi_lorawan_csma_params) == 3);
BUILD_ASSERT(offsetof(struct rzi_lorawan_csma_params, backoff_enabled) == 1);
BUILD_ASSERT(offsetof(struct rzi_lorawan_csma_params, max_backoffs) == 2);

static const struct {
	const char *key;
	size_t size;
} network_settings[] = {
	[PUBLIC_NETWORK] = {"pnm", sizeof(bool)},
	[LBT_RSSI] = {"lbtrssi", sizeof(int16_t)},
	[LBT_SCAN_TIME] = {"lbtscan", sizeof(uint32_t)},
	[LBT_ENABLED] = {"lbt", sizeof(bool)},
	[CSMA_PARAMS] = {"csmap", sizeof(struct rzi_lorawan_csma_params)},
	[CSMA_ENABLED] = {"csma", sizeof(bool)},
};

/* Guarded by lorawan_session_lock. Only a successful retry repairs the affected field. */
static uint32_t failed_rollbacks;

bool rzi_lorawan_network_settings_valid(void)
{
	return failed_rollbacks == 0;
}

static int read_network(enum network_setting id, union network_value *value)
{
	switch (id) {
	case PUBLIC_NETWORK:
		CALL_NETWORK_OP(get_public_network, &value->enabled);
	case LBT_RSSI:
		CALL_NETWORK_OP(get_lbt_rssi, &value->rssi);
	case LBT_SCAN_TIME:
		CALL_NETWORK_OP(get_lbt_scan_time, &value->time_ms);
	case LBT_ENABLED:
		CALL_NETWORK_OP(get_lbt, &value->enabled);
	case CSMA_PARAMS:
		CALL_NETWORK_OP(get_csma_params, &value->csma);
	case CSMA_ENABLED:
		CALL_NETWORK_OP(get_csma, &value->enabled);
	}
	return -RZI_ERR_INVALID;
}

/* Startup also uses this path, before the public readiness gate opens. */
static int apply_network(enum network_setting id, union network_value value)
{
	const struct rzi_lorawan_network_ops *ops = rzi_lorawan_backend.network;

	if (ops == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	switch (id) {
	case PUBLIC_NETWORK:
		return ops->set_public_network ? ops->set_public_network(value.enabled)
					       : -RZI_ERR_NOT_SUPPORTED;
	case LBT_RSSI:
		return ops->set_lbt_rssi ? ops->set_lbt_rssi(value.rssi) : -RZI_ERR_NOT_SUPPORTED;
	case LBT_SCAN_TIME:
		return ops->set_lbt_scan_time ? ops->set_lbt_scan_time(value.time_ms)
					      : -RZI_ERR_NOT_SUPPORTED;
	case LBT_ENABLED:
		return ops->set_lbt ? ops->set_lbt(value.enabled) : -RZI_ERR_NOT_SUPPORTED;
	case CSMA_PARAMS:
		if (ops->set_csma_params == NULL) {
			return -RZI_ERR_NOT_SUPPORTED;
		}
		if (!rzi_lorawan_csma_limits_valid(value.csma.max_channel_changes,
						   value.csma.max_backoffs)) {
			return -RZI_ERR_INVALID;
		}
		return ops->set_csma_params(&value.csma);
	case CSMA_ENABLED:
		return ops->set_csma ? ops->set_csma(value.enabled) : -RZI_ERR_NOT_SUPPORTED;
	}
	return -RZI_ERR_INVALID;
}

static int restore_network(enum network_setting id)
{
	union network_value value = {0};
	bool found;
	int rc;

	/* Preserve optional settings across firmware builds without CSMA. */
	if ((id == CSMA_PARAMS && NETWORK_OP(set_csma_params) == NULL) ||
	    (id == CSMA_ENABLED && NETWORK_OP(set_csma) == NULL)) {
		return 0;
	}
	rc = rzi_lorawan_setting_read(network_settings[id].key, &value, network_settings[id].size,
				      &found);

	return rc == 0 && found ? apply_network(id, value) : rc;
}

int rzi_lorawan_restore_public_network(void)
{
	return restore_network(PUBLIC_NETWORK);
}

int rzi_lorawan_restore_network_settings(void)
{
	for (size_t i = 0; i < ARRAY_SIZE(network_settings); i++) {
		int rc = restore_network(i);

		if (rc != 0) {
			return rc;
		}
	}
	failed_rollbacks = 0;
	return 0;
}

static int get_network(enum network_setting id, void *out)
{
	union network_value value;
	int rc = rzi_lorawan_check_thread();

	if (rc != 0 || out == NULL) {
		return rc != 0 ? rc : -RZI_ERR_INVALID;
	}
	k_mutex_lock(&lorawan_session_lock, K_FOREVER);
	rc = read_network(id, &value);
	if (rc == 0) {
		memcpy(out, &value, network_settings[id].size);
	}
	k_mutex_unlock(&lorawan_session_lock);
	return rc;
}

static int set_network(enum network_setting id, union network_value value)
{
	union network_value old = {0};
	size_t size = network_settings[id].size;
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	k_mutex_lock(&lorawan_session_lock, K_FOREVER);
	rc = read_network(id, &old);
	if (rc == 0) {
		rc = apply_network(id, value);
	}
	if (rc == 0) {
		rc = rzi_lorawan_setting_write(network_settings[id].key, &value, size);
		if (rc == 0) {
			failed_rollbacks &= ~BIT(id);
		} else if (memcmp(&old, &value, size) != 0 && apply_network(id, old) != 0) {
			failed_rollbacks |= BIT(id);
			rc = -RZI_ERR_IO;
		}
	}
	k_mutex_unlock(&lorawan_session_lock);
	return rc;
}

int rzi_lorawan_get_public_network(bool *enabled)
{
	return get_network(PUBLIC_NETWORK, enabled);
}

int rzi_lorawan_set_public_network(bool enabled)
{
	return set_network(PUBLIC_NETWORK, (union network_value){.enabled = enabled});
}

int rzi_lorawan_get_lbt(bool *enabled)
{
	return get_network(LBT_ENABLED, enabled);
}

int rzi_lorawan_set_lbt(bool enabled)
{
	return set_network(LBT_ENABLED, (union network_value){.enabled = enabled});
}

int rzi_lorawan_get_lbt_rssi(int16_t *rssi_dbm)
{
	return get_network(LBT_RSSI, rssi_dbm);
}

int rzi_lorawan_set_lbt_rssi(int16_t rssi_dbm)
{
	return set_network(LBT_RSSI, (union network_value){.rssi = rssi_dbm});
}

int rzi_lorawan_get_lbt_scan_time(uint32_t *time_ms)
{
	return get_network(LBT_SCAN_TIME, time_ms);
}

int rzi_lorawan_set_lbt_scan_time(uint32_t time_ms)
{
	if (time_ms == 0U) {
		return -RZI_ERR_INVALID;
	}
	return set_network(LBT_SCAN_TIME, (union network_value){.time_ms = time_ms});
}

int rzi_lorawan_get_adr_profile(enum rzi_lorawan_adr_profile *profile)
{
	if (profile == NULL) {
		return -RZI_ERR_INVALID;
	}
	CALL_NETWORK_OP(get_adr_profile, profile);
}

int rzi_lorawan_set_adr_profile(enum rzi_lorawan_adr_profile profile, const uint8_t *distribution)
{
	if ((unsigned int)profile > RZI_LORAWAN_ADR_CUSTOM ||
	    (profile == RZI_LORAWAN_ADR_CUSTOM && !distribution_valid(distribution))) {
		return -RZI_ERR_INVALID;
	}
	if (rzi_lorawan_backend.prejoin && NETWORK_OP(set_adr_profile)) {
		return rzi_lorawan_prejoin_set(RZI_LORAWAN_PREJOIN_ADR_PROFILE, profile,
					       distribution);
	}
	CALL_NETWORK_OP(set_adr_profile, profile, distribution);
}

int rzi_lorawan_get_nb_trans(uint8_t *nb_trans)
{
	if (nb_trans == NULL) {
		return -RZI_ERR_INVALID;
	}
	CALL_NETWORK_OP(get_nb_trans, nb_trans);
}

int rzi_lorawan_set_nb_trans(uint8_t nb_trans)
{
	if (nb_trans == 0U || nb_trans > 15U) {
		return -RZI_ERR_INVALID;
	}
	if (rzi_lorawan_backend.prejoin && NETWORK_OP(set_nb_trans)) {
		return rzi_lorawan_prejoin_set(RZI_LORAWAN_PREJOIN_NB_TRANS, nb_trans, NULL);
	}
	CALL_NETWORK_OP(set_nb_trans, nb_trans);
}

int rzi_lorawan_get_adr_ack(uint8_t *limit, uint8_t *delay)
{
	if (limit == NULL || delay == NULL) {
		return -RZI_ERR_INVALID;
	}
	CALL_NETWORK_OP(get_adr_ack, limit, delay);
}

int rzi_lorawan_set_adr_ack(uint8_t limit, uint8_t delay)
{
	if (limit < 2U || limit > 127U || delay < 2U || delay > 127U) {
		return -RZI_ERR_INVALID;
	}
	CALL_NETWORK_OP(set_adr_ack, limit, delay);
}

int rzi_lorawan_set_join_data_rates(const uint8_t *distribution)
{
	if (!distribution_valid(distribution)) {
		return -RZI_ERR_INVALID;
	}
	CALL_NETWORK_OP(set_join_data_rates, distribution);
}

int rzi_lorawan_get_join_backoff(uint32_t *remaining_s)
{
	if (remaining_s == NULL) {
		return -RZI_ERR_INVALID;
	}
	CALL_NETWORK_OP(get_join_backoff, remaining_s);
}

int rzi_lorawan_get_join_backoff_bypass(bool *enabled)
{
	if (enabled == NULL) {
		return -RZI_ERR_INVALID;
	}
	CALL_NETWORK_OP(get_join_backoff_bypass, enabled);
}

int rzi_lorawan_set_join_backoff_bypass(bool enabled)
{
	CALL_NETWORK_OP(set_join_backoff_bypass, enabled);
}

int rzi_lorawan_get_duty_cycle_status(int32_t *time_ms)
{
	if (time_ms == NULL) {
		return -RZI_ERR_INVALID;
	}
	CALL_NETWORK_OP(get_duty_cycle_status, time_ms);
}

int rzi_lorawan_get_csma(bool *enabled)
{
	return get_network(CSMA_ENABLED, enabled);
}

int rzi_lorawan_set_csma(bool enabled)
{
	return set_network(CSMA_ENABLED, (union network_value){.enabled = enabled});
}

int rzi_lorawan_get_csma_params(struct rzi_lorawan_csma_params *params)
{
	return get_network(CSMA_PARAMS, params);
}

int rzi_lorawan_set_csma_params(const struct rzi_lorawan_csma_params *params)
{
	if (params == NULL) {
		return -RZI_ERR_INVALID;
	}
	return set_network(CSMA_PARAMS, (union network_value){.csma = *params});
}

int rzi_lorawan_get_lost_connection_count(uint16_t *count)
{
	if (count == NULL) {
		return -RZI_ERR_INVALID;
	}
	CALL_NETWORK_OP(get_lost_connection_count, count);
}

int rzi_lorawan_get_no_downlink_threshold(uint16_t *uplinks)
{
	if (uplinks == NULL) {
		return -RZI_ERR_INVALID;
	}
	CALL_NETWORK_OP(get_no_downlink_threshold, uplinks);
}

int rzi_lorawan_set_no_downlink_threshold(uint16_t uplinks)
{
	CALL_NETWORK_OP(set_no_downlink_threshold, uplinks);
}

int rzi_lorawan_get_crystal_error(uint32_t *ppm)
{
	if (ppm == NULL) {
		return -RZI_ERR_INVALID;
	}
	CALL_NETWORK_OP(get_crystal_error, ppm);
}

int rzi_lorawan_set_crystal_error(uint32_t ppm)
{
	CALL_NETWORK_OP(set_crystal_error, ppm);
}

int rzi_lorawan_query_tx_possible(size_t size)
{
	CALL_NETWORK_OP(query_tx_possible, size);
}
