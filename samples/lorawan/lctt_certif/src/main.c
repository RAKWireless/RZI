/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <rzi/init.h>
#include <rzi/lorawan/certification.h>
#include <rzi/lorawan/lorawan.h>

LOG_MODULE_REGISTER(rzi_lctt, LOG_LEVEL_INF);

#define USER_NODE      DT_PATH(zephyr_user)
#define LORAWAN_REGION RZI_LORAWAN_REGION_EU_868

static const char *tx_status_str(enum rzi_lorawan_event_txdone_status status)
{
	switch (status) {
	case RZI_LORAWAN_EVENT_TXDONE_SENT:
		return "TXDONE_SENT";
	case RZI_LORAWAN_EVENT_TXDONE_CONFIRMED:
		return "TXDONE_CONFIRMED";
	case RZI_LORAWAN_EVENT_TXDONE_NOT_SENT:
		return "TXDONE_NOT_SENT";
	default:
		return "TXDONE_UNKNOWN";
	}
}

static void log_uplink_done(const struct rzi_lorawan_tx_result *tx)
{
	if (tx->error != 0) {
		LOG_WRN("%s: %s", tx_status_str(tx->status), rzi_err_str(tx->error));
		return;
	}
	LOG_INF("%s", tx_status_str(tx->status));
}

static const char *class_b_str(enum rzi_lorawan_class_b_state state)
{
	switch (state) {
	case RZI_LORAWAN_CLASS_B_IDLE:
		return "IDLE";
	case RZI_LORAWAN_CLASS_B_ACQUIRING_BEACON:
		return "ACQUIRING_BEACON";
	case RZI_LORAWAN_CLASS_B_ACQUIRING_PING_SLOT:
		return "ACQUIRING_PING_SLOT";
	case RZI_LORAWAN_CLASS_B_SWITCHING:
		return "SWITCHING";
	case RZI_LORAWAN_CLASS_B_ACTIVE:
		return "ACTIVE";
	default:
		return "CLASS_B_UNKNOWN";
	}
}

static void on_event(const struct rzi_lorawan_event *event, void *user_data)
{
	ARG_UNUSED(user_data);
	switch (event->type) {
	case RZI_LORAWAN_EVENT_JOINED:
		LOG_INF("Joined");
		break;
	case RZI_LORAWAN_EVENT_JOINFAIL:
		if (event->error == 0) {
			LOG_WRN("Join attempt failed");
		} else {
			LOG_WRN("Join attempt failed: %s", rzi_err_str(event->error));
		}
		break;
	case RZI_LORAWAN_EVENT_TXDONE:
		log_uplink_done(&event->txdone);
		break;
	case RZI_LORAWAN_EVENT_DOWNDATA:
		LOG_INF("Downlink: port %u, %u bytes, RSSI %d dBm, SNR %d dB", event->downlink.port,
			(unsigned int)event->downlink.size, event->downlink.rssi_dbm,
			event->downlink.snr_db);
		break;
	case RZI_LORAWAN_EVENT_CLASS_B_STATUS:
		LOG_INF("CLASS_B_STATUS: %s", class_b_str(event->class_b_status.status));
		break;
	case RZI_LORAWAN_EVENT_ERROR:
		LOG_ERR("Error: %s", rzi_err_str(event->error));
		break;
	default:
		break;
	}
}

static const struct rzi_lorawan_callbacks callbacks = {
	.on_event = on_event,
};

int main(void)
{
	static const uint8_t dev_eui[] = DT_PROP(USER_NODE, user_lorawan_device_eui);
	static const uint8_t join_eui[] = DT_PROP(USER_NODE, user_lorawan_join_eui);
	static const uint8_t app_key[] = DT_PROP(USER_NODE, user_lorawan_app_key);
	static const uint8_t gen_app_key[] = DT_PROP(USER_NODE, user_lorawan_gen_app_key);
	const bool wanted = IS_ENABLED(CONFIG_APP_LCTT_CERTIFICATION);
	bool enabled = false;
	int rc;

	rc = rzi_init();
	if (rc != 0) {
		LOG_ERR("rzi_init failed: %s", rzi_err_str(rc));
		return rc;
	}

	LOG_INF("RZI LoRaWAN certification (LCTT) sample");
	rc = rzi_lorawan_register_callbacks(&callbacks);
	if (rc != 0) {
		LOG_ERR("Callback registration failed: %s", rzi_err_str(rc));
		return rc;
	}
	rc = rzi_lorawan_set_dev_eui(dev_eui, sizeof(dev_eui));
	if (rc != 0) {
		LOG_ERR("Credentials failed: %s", rzi_err_str(rc));
		return rc;
	}
	rc = rzi_lorawan_set_app_eui(join_eui, sizeof(join_eui));
	if (rc != 0) {
		LOG_ERR("Credentials failed: %s", rzi_err_str(rc));
		return rc;
	}
	rc = rzi_lorawan_set_app_key(app_key, sizeof(app_key));
	if (rc != 0) {
		LOG_ERR("Credentials failed: %s", rzi_err_str(rc));
		return rc;
	}
	rc = rzi_lorawan_set_gen_app_key(gen_app_key, sizeof(gen_app_key));
	if (rc != 0) {
		LOG_ERR("Credentials failed: %s", rzi_err_str(rc));
		return rc;
	}
	rc = rzi_lorawan_set_activation(RZI_LORAWAN_ACTIVATION_OTAA);
	if (rc != 0) {
		LOG_ERR("Credentials failed: %s", rzi_err_str(rc));
		return rc;
	}
	rc = rzi_lorawan_set_region(LORAWAN_REGION);
	if (rc != 0) {
		LOG_ERR("Region selection failed: %s", rzi_err_str(rc));
		return rc;
	}

	rc = rzi_lorawan_get_certification_mode(&enabled);
	if (rc != 0) {
		LOG_ERR("Certification mode failed: %s", rzi_err_str(rc));
		return rc;
	}
	if (enabled != wanted) {
		rc = rzi_lorawan_set_certification_mode(wanted);
		if (rc != 0) {
			LOG_ERR("Certification mode failed: %s", rzi_err_str(rc));
			return rc;
		}
	}
	if (wanted) {
		LOG_INF("Certification mode on; the stack joins and the LCTT takes over");
	} else {
		LOG_INF("Certification mode off; flash another sample now");
	}
	return 0;
}
