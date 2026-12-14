/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <rzi/init.h>
#include <rzi/lora/lora.h>

LOG_MODULE_REGISTER(rzi_tx_cw, LOG_LEVEL_INF);

int main(void)
{
	const uint32_t duration_ms = CONFIG_APP_TX_CW_DURATION_S * MSEC_PER_SEC;
	int rc;

	rc = rzi_init();
	if (rc != 0) {
		LOG_ERR("rzi_init failed: %s", rzi_err_str(rc));
		return rc;
	}

	LOG_INF("RZI continuous-wave test: %d Hz, %d dBm", CONFIG_APP_TX_CW_FREQUENCY_HZ,
		CONFIG_APP_TX_CW_POWER_DBM);
	rc = rzi_lora_set_modulation(RZI_LORA_MOD_LORA);
	if (rc != 0) {
		LOG_ERR("Modulation selection failed: %s", rzi_err_str(rc));
		return rc;
	}
	rc = rzi_lora_test_cw(CONFIG_APP_TX_CW_FREQUENCY_HZ, CONFIG_APP_TX_CW_POWER_DBM,
			      duration_ms);
	if (rc != 0) {
		LOG_ERR("Carrier start failed: %s", rzi_err_str(rc));
		return rc;
	}
	if (duration_ms == 0U) {
		LOG_INF("Carrier on until reset");
		return 0;
	}
	LOG_INF("Carrier on for %d s", CONFIG_APP_TX_CW_DURATION_S);
	k_sleep(K_MSEC(duration_ms));
	rc = rzi_lora_test_stop();
	if (rc != 0) {
		LOG_ERR("Carrier stop failed: %s", rzi_err_str(rc));
		return rc;
	}
	LOG_INF("Carrier off");
	return 0;
}
