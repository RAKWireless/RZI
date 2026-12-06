/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>
#include <rzi/lora/lora.h>
#include <rzi/lorawan/lorawan.h>

LOG_MODULE_REGISTER(rzi_spectral_scan, LOG_LEVEL_INF);

#define RSSI_SETTLE_MS  110
#define RSSI_POLL_MS    10
#define RSSI_TIMEOUT_MS 1000
#define BAR_FLOOR_DBM   (-130)
#define BAR_CEILING_DBM (-30)
#define BAR_WIDTH       25

/* The USP raw LoRa backend runs on the LoRa Basics Modem test API, so the
 * modem must be initialized, but not joined, before rzi_lora_init().
 */
static int start_radio(void)
{
	int rc = rzi_lorawan_init(RZI_LORAWAN_REGION_EU_868);
	if (rc != 0) {
		LOG_ERR("LoRaWAN init failed: %s", rzi_err_str(rc));
		return rc;
	}
	rc = rzi_lora_init(RZI_LORA_MOD_LORA);
	if (rc != 0) {
		LOG_ERR("LoRa init failed: %s", rzi_err_str(rc));
	}
	return rc;
}

static int measure(uint32_t frequency_hz, int16_t *rssi_dbm)
{
	struct rzi_lora_config config;
	int64_t deadline;
	int rc = rzi_lora_get_config(&config);

	if (rc != 0) {
		return rc;
	}
	config.frequency_hz = frequency_hz;
	rc = rzi_lora_set_config(&config);
	if (rc != 0) {
		return rc;
	}
	rc = rzi_lora_test_rssi();
	if (rc != 0) {
		return rc;
	}
	k_sleep(K_MSEC(RSSI_SETTLE_MS));
	deadline = k_uptime_get() + RSSI_TIMEOUT_MS;
	for (;;) {
		rc = rzi_lora_test_get_rssi(rssi_dbm);
		if (rc != -RZI_ERR_BUSY || k_uptime_get() >= deadline) {
			return rc;
		}
		k_sleep(K_MSEC(RSSI_POLL_MS));
	}
}

static void fill_bar(char *bar, int avg_dbm)
{
	int level = CLAMP(avg_dbm, BAR_FLOOR_DBM, BAR_CEILING_DBM) - BAR_FLOOR_DBM;
	int fill = level * BAR_WIDTH / (BAR_CEILING_DBM - BAR_FLOOR_DBM);

	memset(bar, '#', fill);
	memset(bar + fill, '.', BAR_WIDTH - fill);
	bar[BAR_WIDTH] = '\0';
}

static int scan_channel(uint32_t frequency_hz)
{
	char bar[BAR_WIDTH + 1];
	int16_t min_dbm = INT16_MAX;
	int16_t max_dbm = INT16_MIN;
	int32_t sum_dbm = 0;
	int avg_dbm;

	for (int i = 0; i < CONFIG_APP_SCAN_SAMPLES; ++i) {
		int16_t rssi_dbm;
		int rc = measure(frequency_hz, &rssi_dbm);

		if (rc != 0) {
			LOG_ERR("%u Hz: measurement failed: %s", frequency_hz, rzi_err_str(rc));
			return rc;
		}
		min_dbm = MIN(min_dbm, rssi_dbm);
		max_dbm = MAX(max_dbm, rssi_dbm);
		sum_dbm += rssi_dbm;
	}
	avg_dbm = sum_dbm / CONFIG_APP_SCAN_SAMPLES;
	fill_bar(bar, avg_dbm);
	LOG_INF("%3u.%03u MHz  min %4d  avg %4d  max %4d dBm  |%s|", frequency_hz / 1000000U,
		(frequency_hz / 1000U) % 1000U, min_dbm, avg_dbm, max_dbm, bar);
	return 0;
}

int main(void)
{
	uint32_t sweep = 0;
	int rc;

	LOG_INF("RZI spectral scan: %d channels from %d Hz, %d Hz apart, %d samples each",
		CONFIG_APP_SCAN_CHANNELS, CONFIG_APP_SCAN_START_HZ, CONFIG_APP_SCAN_STEP_HZ,
		CONFIG_APP_SCAN_SAMPLES);
	rc = start_radio();
	if (rc != 0) {
		return rc;
	}
	for (;;) {
		LOG_INF("Sweep %u (bar from %d to %d dBm)", ++sweep, BAR_FLOOR_DBM,
			BAR_CEILING_DBM);
		for (int ch = 0; ch < CONFIG_APP_SCAN_CHANNELS; ++ch) {
			rc = scan_channel(CONFIG_APP_SCAN_START_HZ + ch * CONFIG_APP_SCAN_STEP_HZ);
			if (rc != 0) {
				return rc;
			}
		}
		if (CONFIG_APP_SCAN_INTERVAL_S == 0) {
			return 0;
		}
		k_sleep(K_SECONDS(CONFIG_APP_SCAN_INTERVAL_S));
	}
}
