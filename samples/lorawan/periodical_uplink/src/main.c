/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

/**
 * @file
 * @brief Send a four-byte counter in periodic, unconfirmed LoRaWAN uplinks.
 *
 * main() requests activation and returns. JOINED schedules the first uplink.
 * Each TXDONE starts the delay before the next one.
 */

#include <string.h>
#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <rzi/err.h>
#include <rzi/init.h>
#include <rzi/lorawan/lorawan.h>

LOG_MODULE_REGISTER(rzi_periodical_uplink, LOG_LEVEL_INF);

/* --- Network and uplink configuration ------------------------------------- */

/* The overlay can select Class A, B or C. Class A is the default. */
#define USER_NODE      DT_PATH(zephyr_user)
#define LORAWAN_REGION RZI_LORAWAN_REGION_EU_868
#define LORAWAN_CLASS  DT_PROP_OR(USER_NODE, user_lorawan_class, RZI_LORAWAN_CLASS_A)

/* Use ADR unless the overlay specifies a fixed uplink data rate. */
#define LORAWAN_ADR       (!DT_NODE_HAS_PROP(USER_NODE, user_lorawan_data_rate))
#define LORAWAN_DATA_RATE DT_PROP_OR(USER_NODE, user_lorawan_data_rate, RZI_LORAWAN_DR_5)

#define UPLINK_PORT        101
#define UPLINK_INTERVAL_MS DT_PROP_OR(USER_NODE, user_lorawan_interval_ms, 5000)
#define RETRY_DELAY_MS     5000

/* --- Uplink state and delayed work ---------------------------------------- */

static uint32_t uplink_counter;

static void uplink_work_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(uplink_work, uplink_work_handler);

/* --- LoRaWAN events ------------------------------------------------------- */

static void on_event(const struct rzi_lorawan_event *event, void *user_data)
{
	uint32_t backoff_s;
	int rc;

	ARG_UNUSED(user_data);

	switch (event->type) {
	/* Modem startup and network activation */
	case RZI_LORAWAN_EVENT_RESET:
		LOG_INF("RESET: count %u", (unsigned int)event->reset.count);
		break;

	case RZI_LORAWAN_EVENT_JOINED:
		LOG_INF("Joined");

		/* LINK_CHECK reports the answer later. The first uplink can proceed now. */
		rc = rzi_lorawan_request_link_check(RZI_LORAWAN_LINK_CHECK_ONCE);
		if (rc == 0) {
			LOG_INF("LinkCheck request accepted");
		} else {
			LOG_WRN("LinkCheck request rejected: %s", rzi_err_str(rc));
		}

		k_work_reschedule(&uplink_work, K_NO_WAIT);
		break;

	case RZI_LORAWAN_EVENT_JOINFAIL:
		if (event->error == 0) {
			LOG_WRN("JOINFAIL");
		} else {
			LOG_WRN("JOINFAIL: %s", rzi_err_str(event->error));
		}

		/* The modem handles join retries. Only report the remaining backoff here. */
		rc = rzi_lorawan_get_join_backoff(&backoff_s);
		if (rc == 0 && backoff_s > 0U) {
			LOG_INF("Join backoff remaining: %u s", backoff_s);
		} else if (rc != 0 && rc != -RZI_ERR_NOT_SUPPORTED) {
			LOG_WRN("Join backoff query failed: %s", rzi_err_str(rc));
		}
		break;

	/* Uplink completion and downlink delivery */
	case RZI_LORAWAN_EVENT_TXDONE: {
		const char *status = "UNKNOWN";

		switch (event->txdone.status) {
		case RZI_LORAWAN_EVENT_TXDONE_SENT:
			status = "SENT";
			break;
		case RZI_LORAWAN_EVENT_TXDONE_CONFIRMED:
			status = "CONFIRMED";
			break;
		case RZI_LORAWAN_EVENT_TXDONE_NOT_SENT:
			status = "NOT_SENT";
			break;
		default:
			break;
		}

		if (event->txdone.error == 0) {
			LOG_INF("TXDONE: %s", status);
		} else {
			LOG_WRN("TXDONE: %s (%s)", status, rzi_err_str(event->txdone.error));
		}

		/* Measure the interval from TXDONE, even if the frame was not sent. */
		k_work_reschedule(&uplink_work, K_MSEC(UPLINK_INTERVAL_MS));
		break;
	}

	case RZI_LORAWAN_EVENT_DOWNDATA:
		LOG_INF("DOWNDATA: port %u, %u bytes, RSSI %d dBm, SNR %d dB", event->downlink.port,
			(unsigned int)event->downlink.size, event->downlink.rssi_dbm,
			event->downlink.snr_db);
		LOG_INF("Receive window %u", (unsigned int)event->downlink.window);

		/* The payload is valid only during this callback. */
		if (event->downlink.size > 0) {
			LOG_HEXDUMP_INF(event->downlink.data, event->downlink.size,
					"Downlink payload");
		}
		break;

	/* MAC responses and Class B status */
	case RZI_LORAWAN_EVENT_LINK_CHECK:
		if (event->link_check.status == RZI_LORAWAN_EVENT_MAC_REQUEST_ANSWERED) {
			LOG_INF("LINK_CHECK: margin %u dB, %u gateways",
				event->link_check.demod_margin, event->link_check.gateway_count);
		} else {
			LOG_INF("LINK_CHECK: no answer");
		}
		break;

	case RZI_LORAWAN_EVENT_CLASS_B_PING_SLOT_INFO: {
		const bool answered = event->class_b_ping_slot_info.status ==
				      RZI_LORAWAN_EVENT_MAC_REQUEST_ANSWERED;

		LOG_INF("PING_SLOT_INFO: %s", answered ? "answered" : "no answer");
		break;
	}

	case RZI_LORAWAN_EVENT_LORAWAN_MAC_TIME:
		if (event->lorawan_mac_time.status != RZI_LORAWAN_EVENT_MAC_REQUEST_ANSWERED) {
			LOG_WRN("LORAWAN_MAC_TIME: no answer");
		} else {
			LOG_INF("LORAWAN_MAC_TIME");
		}
		break;

	case RZI_LORAWAN_EVENT_CLASS_B_STATUS:
		switch (event->class_b_status.status) {
		case RZI_LORAWAN_CLASS_B_IDLE:
			LOG_INF("CLASS_B: NOT_READY");
			break;
		case RZI_LORAWAN_CLASS_B_ACTIVE:
			LOG_INF("CLASS_B: READY");
			break;
		default:
			break;
		}
		break;

	/* Network limits and error reports */
	case RZI_LORAWAN_EVENT_REGIONAL_DUTY_CYCLE: {
		const bool limited = event->regional_duty_cycle.status;
		int32_t time_ms;

		/* The budget can change between the notification and this query. */
		rc = rzi_lorawan_get_duty_cycle_status(&time_ms);
		if (rc == 0 && limited && time_ms < 0) {
			LOG_INF("REGIONAL_DUTY_CYCLE: limited, wait %u ms",
				(unsigned int)(-(int64_t)time_ms));
		} else if (rc == 0 && !limited && time_ms > 0) {
			LOG_INF("REGIONAL_DUTY_CYCLE: clear, %u ms airtime available",
				(unsigned int)time_ms);
		} else {
			LOG_INF("REGIONAL_DUTY_CYCLE: %s", limited ? "limited" : "clear");
		}
		break;
	}

	case RZI_LORAWAN_EVENT_NO_DOWNLINK_THRESHOLD:
		if ((event->no_downlink.status &
		     RZI_LORAWAN_EVENT_NO_RX_THRESHOLD_ADR_BACKOFF_END) != 0U) {
			LOG_WRN("NO_DOWNLINK_THRESHOLD: ADR backoff ended");
		}
		if ((event->no_downlink.status &
		     RZI_LORAWAN_EVENT_NO_RX_THRESHOLD_USER_THRESHOLD) != 0U) {
			LOG_WRN("NO_DOWNLINK_THRESHOLD: user threshold reached");
		}
		break;

	case RZI_LORAWAN_EVENT_ERROR:
		if (event->error != -RZI_ERR_OVERFLOW) {
			LOG_ERR("LoRaWAN error: %s", rzi_err_str(event->error));
		}
		break;

	default:
		break;
	}
}

static const struct rzi_lorawan_callbacks callbacks = {
	.on_event = on_event,
};

/* --- Counter payload and uplink submission -------------------------------- */

static void uplink_work_handler(struct k_work *work)
{
	enum rzi_lorawan_state state;
	uint8_t payload[sizeof(uplink_counter)];
	int rc;

	ARG_UNUSED(work);

	/* The session may have ended while the work was pending. */
	if (rzi_lorawan_get_state(&state) != 0 || state != RZI_LORAWAN_STATE_JOINED) {
		return;
	}

	/* The server sees 00000000, 00000001, ... in network byte order. */
	payload[0] = (uint8_t)(uplink_counter >> 24);
	payload[1] = (uint8_t)(uplink_counter >> 16);
	payload[2] = (uint8_t)(uplink_counter >> 8);
	payload[3] = (uint8_t)uplink_counter;

	/* Advance on acceptance. A busy retry reuses the same counter value. */
	rc = rzi_lorawan_send(UPLINK_PORT, payload, sizeof(payload), RZI_LORAWAN_MSG_UNCONFIRMED);
	if (rc == 0) {
		LOG_INF("Uplink %u accepted on port %d", uplink_counter, UPLINK_PORT);
		uplink_counter++;
	} else if (rc == -RZI_ERR_BUSY) {
		LOG_WRN("Uplink request busy; retry scheduled");
		k_work_schedule(&uplink_work, K_MSEC(RETRY_DELAY_MS));
	} else if (rc != -RZI_ERR_NOT_READY && rc != -RZI_ERR_NOT_JOINED) {
		LOG_ERR("Uplink request rejected: %s", rzi_err_str(rc));
	}
}

/* --- Startup and network activation --------------------------------------- */

int main(void)
{
	int rc;

	LOG_INF("RZI LoRaWAN periodical uplink (%u ms) sample", (unsigned int)UPLINK_INTERVAL_MS);

	rc = rzi_init();
	if (rc != 0) {
		LOG_ERR("rzi_init failed: %s", rzi_err_str(rc));
		return rc;
	}

	/* Register before requesting any network operation. */
	rc = rzi_lorawan_register_callbacks(&callbacks);
	if (rc != 0) {
		LOG_ERR("rzi_lorawan_register_callbacks failed: %s", rzi_err_str(rc));
		return rc;
	}

#ifdef CONFIG_SAMPLE_LORAWAN_ABP
	/* ABP uses the device address and session keys from the overlay. */
	static const uint8_t nwk_skey[] = DT_PROP(USER_NODE, user_lorawan_nwk_skey);
	static const uint8_t app_skey[] = DT_PROP(USER_NODE, user_lorawan_app_skey);

	rc = rzi_lorawan_set_dev_addr(DT_PROP(USER_NODE, user_lorawan_dev_addr));
	if (rc != 0) {
		LOG_ERR("rzi_lorawan_set_dev_addr failed: %s", rzi_err_str(rc));
		return rc;
	}

	rc = rzi_lorawan_set_nwk_skey(nwk_skey, sizeof(nwk_skey));
	if (rc != 0) {
		LOG_ERR("rzi_lorawan_set_nwk_skey failed: %s", rzi_err_str(rc));
		return rc;
	}

	rc = rzi_lorawan_set_app_skey(app_skey, sizeof(app_skey));
	if (rc != 0) {
		LOG_ERR("rzi_lorawan_set_app_skey failed: %s", rzi_err_str(rc));
		return rc;
	}

	rc = rzi_lorawan_set_activation(RZI_LORAWAN_ACTIVATION_ABP);
#else
	/* OTAA uses the device and join EUIs with the root keys. */
	static const uint8_t dev_eui[] = DT_PROP(USER_NODE, user_lorawan_device_eui);
	static const uint8_t join_eui[] = DT_PROP(USER_NODE, user_lorawan_join_eui);
	static const uint8_t app_key[] = DT_PROP(USER_NODE, user_lorawan_app_key);
	static const uint8_t gen_app_key[] = DT_PROP(USER_NODE, user_lorawan_gen_app_key);

	rc = rzi_lorawan_set_dev_eui(dev_eui, sizeof(dev_eui));
	if (rc != 0) {
		LOG_ERR("rzi_lorawan_set_dev_eui failed: %s", rzi_err_str(rc));
		return rc;
	}

	rc = rzi_lorawan_set_app_eui(join_eui, sizeof(join_eui));
	if (rc != 0) {
		LOG_ERR("rzi_lorawan_set_app_eui failed: %s", rzi_err_str(rc));
		return rc;
	}

	rc = rzi_lorawan_set_app_key(app_key, sizeof(app_key));
	if (rc != 0) {
		LOG_ERR("rzi_lorawan_set_app_key failed: %s", rzi_err_str(rc));
		return rc;
	}

	rc = rzi_lorawan_set_gen_app_key(gen_app_key, sizeof(gen_app_key));
	if (rc != 0) {
		LOG_ERR("rzi_lorawan_set_gen_app_key failed: %s", rzi_err_str(rc));
		return rc;
	}

	rc = rzi_lorawan_set_activation(RZI_LORAWAN_ACTIVATION_OTAA);
#endif
	if (rc != 0) {
		LOG_ERR("rzi_lorawan_set_activation failed: %s", rzi_err_str(rc));
		return rc;
	}

	rc = rzi_lorawan_set_region(LORAWAN_REGION);
	if (rc != 0) {
		LOG_ERR("rzi_lorawan_set_region failed: %s", rzi_err_str(rc));
		return rc;
	}

	/* Stage the rate policy, repetitions and class for the new session. */
	if (LORAWAN_ADR) {
		rc = rzi_lorawan_set_adr(true);
		if (rc != 0) {
			LOG_ERR("rzi_lorawan_set_adr failed: %s", rzi_err_str(rc));
			return rc;
		}
	} else {
		rc = rzi_lorawan_set_data_rate(LORAWAN_DATA_RATE);
		if (rc != 0) {
			LOG_ERR("rzi_lorawan_set_data_rate failed: %s", rzi_err_str(rc));
			return rc;
		}
	}

#if DT_NODE_HAS_PROP(USER_NODE, user_lorawan_nb_trans)
	rc = rzi_lorawan_set_nb_trans(DT_PROP(USER_NODE, user_lorawan_nb_trans));
	if (rc != 0) {
		LOG_ERR("rzi_lorawan_set_nb_trans failed: %s", rzi_err_str(rc));
		return rc;
	}
#endif

#if DT_NODE_HAS_PROP(USER_NODE, user_lorawan_ping_slot)
	/* Configure the ping slot before requesting Class B. */
	rc = rzi_lorawan_set_ping_slot_periodicity(DT_PROP(USER_NODE, user_lorawan_ping_slot));
	if (rc != 0) {
		LOG_ERR("rzi_lorawan_set_ping_slot_periodicity failed: %s", rzi_err_str(rc));
		return rc;
	}
#endif

	rc = rzi_lorawan_set_class(LORAWAN_CLASS);
	if (rc != 0) {
		LOG_ERR("rzi_lorawan_set_class failed: %s", rzi_err_str(rc));
		return rc;
	}

#ifdef CONFIG_SAMPLE_LORAWAN_RF_TEST
	/* Only use this override for shielded or conducted RF tests. */
	if (LORAWAN_REGION == RZI_LORAWAN_REGION_EU_868 ||
	    LORAWAN_REGION == RZI_LORAWAN_REGION_RU_864) {
		rc = rzi_lorawan_set_duty_cycle(false);
		if (rc != 0) {
			LOG_ERR("rzi_lorawan_set_duty_cycle failed: %s", rzi_err_str(rc));
			return rc;
		}
		LOG_WRN("RF test: regional duty-cycle limiting disabled");
	}
#endif

#if DT_NODE_HAS_PROP(USER_NODE, user_lorawan_join_dr) && !defined(CONFIG_SAMPLE_LORAWAN_ABP)
	/* Join-Request data rates are independent of the session uplink rate. */
	uint8_t rates[RZI_LORAWAN_DR_DISTRIBUTION_LENGTH];

	memset(rates, DT_PROP(USER_NODE, user_lorawan_join_dr), sizeof(rates));
	rc = rzi_lorawan_set_join_data_rates(rates);
	if (rc != 0) {
		LOG_ERR("rzi_lorawan_set_join_data_rates failed: %s", rzi_err_str(rc));
		return rc;
	}
	LOG_INF("Join-Request configured for DR%u", rates[0]);
#endif

	/* A successful return means the request was accepted. JOINED starts the work. */
	rc = rzi_lorawan_join();
	if (rc != 0) {
		LOG_ERR("Join request rejected: %s", rzi_err_str(rc));
		return rc;
	}

	LOG_INF("Join request accepted");
	return 0;
}
