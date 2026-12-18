/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

/**
 * @file
 * @brief Exchange raw LoRa PING/PONG frames and report the results over Class A.
 *
 * main() starts both services and returns. Each P2P transmission schedules
 * the next PING. JOINED starts the first report and TXDONE paces later ones.
 */

#include <string.h>
#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <rzi/err.h>
#include <rzi/init.h>
#include <rzi/lora/lora.h>
#include <rzi/lorawan/lorawan.h>

LOG_MODULE_REGISTER(rzi_multiprotocol, LOG_LEVEL_INF);

/* --- Network and P2P configuration ---------------------------------------- */

#define USER_NODE          DT_PATH(zephyr_user)
#define LORAWAN_REGION     RZI_LORAWAN_REGION_EU_868
#define LORAWAN_CLASS      RZI_LORAWAN_CLASS_A
#define UPLINK_PORT        101
#define UPLINK_INTERVAL_MS DT_PROP(USER_NODE, user_lorawan_interval_ms)
#define UPLINK_RETRY_MS    5000

#define P2P_FREQUENCY_HZ    DT_PROP(USER_NODE, user_p2p_frequency_hz)
#define FIRST_PING_DELAY_MS 5000
#define PING_INTERVAL_MS    DT_PROP(USER_NODE, user_p2p_interval_ms)
#define PONG_TIMEOUT_MS     2000
#define P2P_RETRY_MS        1000
#define RX_CONTINUOUS       65535U

BUILD_ASSERT(UPLINK_INTERVAL_MS > 0);
BUILD_ASSERT(PING_INTERVAL_MS > PONG_TIMEOUT_MS);

/* Match the ping_pong subordinate's four-letter header, zero byte and sequence. */
#define FRAME_COUNTER_INDEX 5
#define FRAME_SIZE          (FRAME_COUNTER_INDEX + 1)

/* --- Exchange state and delayed work -------------------------------------- */

/* The radio callbacks update the counts. The uplink takes one snapshot of both. */
static K_MUTEX_DEFINE(state_lock);
static uint32_t ping_count;
static uint32_t pong_count;
static int64_t pong_deadline_ms; /* Zero when no reply is expected. */

/* Only the two handlers on the system workqueue access this flag. */
static bool ping_waiting_for_rx;

static void uplink_work_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(uplink_work, uplink_work_handler);

static void receive_work_handler(struct k_work *work);
static void ping_work_handler(struct k_work *work);
static void pong_timeout_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(receive_work, receive_work_handler);
static K_WORK_DELAYABLE_DEFINE(ping_work, ping_work_handler);
static K_WORK_DELAYABLE_DEFINE(pong_timeout_work, pong_timeout_handler);

/* --- LoRaWAN events ------------------------------------------------------- */

static void on_event(const struct rzi_lorawan_event *event, void *user_data)
{
	ARG_UNUSED(user_data);

	switch (event->type) {
	case RZI_LORAWAN_EVENT_JOINED:
		LOG_INF("LoRaWAN joined");
		k_work_reschedule(&uplink_work, K_NO_WAIT);
		break;

	case RZI_LORAWAN_EVENT_JOINFAIL:
		LOG_WRN("LoRaWAN join failed, modem handles retries");
		break;

	case RZI_LORAWAN_EVENT_TXDONE:
		if (event->txdone.error != 0 ||
		    event->txdone.status == RZI_LORAWAN_EVENT_TXDONE_NOT_SENT) {
			LOG_WRN("LoRaWAN TXDONE failed (%d)", event->txdone.error);
		} else {
			LOG_INF("LoRaWAN TXDONE");
		}

		/* Measure the interval from completion, even if the frame was not sent. */
		k_work_reschedule(&uplink_work, K_MSEC(UPLINK_INTERVAL_MS));
		k_work_schedule(&receive_work, K_NO_WAIT);
		break;

	case RZI_LORAWAN_EVENT_DOWNDATA:
		LOG_INF("LoRaWAN downlink on port %u", event->downlink.port);
		LOG_HEXDUMP_INF(event->downlink.data, event->downlink.size, "Downlink");
		break;

	default:
		break;
	}
}

static const struct rzi_lorawan_callbacks lorawan_callbacks = {
	.on_event = on_event,
};

/* --- PING and PONG counts in one LoRaWAN uplink --------------------------- */

static void uplink_work_handler(struct k_work *work)
{
	uint8_t payload[8];
	uint32_t sent;
	uint32_t matched;
	int rc;

	ARG_UNUSED(work);

	k_mutex_lock(&state_lock, K_FOREVER);
	sent = ping_count;
	matched = pong_count;
	k_mutex_unlock(&state_lock);

	/* Two big-endian counters. Three PINGs and two PONGs give 0000000300000002. */
	payload[0] = (uint8_t)(sent >> 24);
	payload[1] = (uint8_t)(sent >> 16);
	payload[2] = (uint8_t)(sent >> 8);
	payload[3] = (uint8_t)sent;
	payload[4] = (uint8_t)(matched >> 24);
	payload[5] = (uint8_t)(matched >> 16);
	payload[6] = (uint8_t)(matched >> 8);
	payload[7] = (uint8_t)matched;

	rc = rzi_lorawan_send(UPLINK_PORT, payload, sizeof(payload), RZI_LORAWAN_MSG_UNCONFIRMED);
	if (rc == 0) {
		LOG_INF("LoRaWAN report accepted: %u PING, %u PONG", sent, matched);
		return;
	}

	/* Rejected requests have no TXDONE to schedule the next report. */
	LOG_WRN("LoRaWAN report rejected: %s", rzi_err_str(rc));
	if (rc == -RZI_ERR_BUSY) {
		k_work_schedule(&uplink_work, K_MSEC(UPLINK_RETRY_MS));
	} else {
		k_work_schedule(&uplink_work, K_MSEC(UPLINK_INTERVAL_MS));
	}
}

/* --- P2P transmit and receive callbacks ----------------------------------- */

static void on_p2p_tx(int error, void *user_data)
{
	ARG_UNUSED(user_data);

	if (error != 0) {
		LOG_WRN("P2P TX failed: %s", rzi_err_str(error));
	} else {
		/* Only a completed transmission opens a reply window. */
		k_mutex_lock(&state_lock, K_FOREVER);
		LOG_INF("PING %u sent", (uint8_t)ping_count);
		ping_count++;
		pong_deadline_ms = k_uptime_get() + PONG_TIMEOUT_MS;
		k_mutex_unlock(&state_lock);

		k_work_reschedule(&pong_timeout_work, K_MSEC(PONG_TIMEOUT_MS));
	}

	k_work_schedule(&receive_work, K_NO_WAIT);
	k_work_reschedule(&ping_work, K_MSEC(PING_INTERVAL_MS));
}

static void on_p2p_rx(const uint8_t *data, size_t size, int16_t rssi, int8_t snr, void *user_data)
{
	ARG_UNUSED(user_data);

	if (size != FRAME_SIZE || memcmp(data, "PONG", FRAME_COUNTER_INDEX) != 0) {
		return;
	}

	/* Accept the first matching reply only, even if the timeout work runs late. */
	uint8_t sequence = data[FRAME_COUNTER_INDEX];

	k_mutex_lock(&state_lock, K_FOREVER);
	if (k_uptime_get() < pong_deadline_ms && sequence == (uint8_t)(ping_count - 1U)) {
		pong_deadline_ms = 0;
		pong_count++;
		LOG_INF("PONG %u matched: RSSI %d dBm, SNR %d dB", sequence, rssi, snr);
	}
	k_mutex_unlock(&state_lock);
}

static const struct rzi_lora_callbacks p2p_callbacks = {
	.tx_done = on_p2p_tx,
	.rx_done = on_p2p_rx,
};

/* --- Continuous P2P receive, periodic PING and reply timeout -------------- */

static void receive_work_handler(struct k_work *work)
{
	int rc;

	ARG_UNUSED(work);

	if (!rzi_lora_receive_active()) {
		rc = rzi_lora_receive(RX_CONTINUOUS);
		if (rc != 0) {
			LOG_WRN("P2P RX rejected: %s", rzi_err_str(rc));
			k_work_schedule(&receive_work, K_MSEC(P2P_RETRY_MS));
			return;
		}
	}

	/* Resume a due PING as soon as receive recovers. */
	if (ping_waiting_for_rx) {
		ping_waiting_for_rx = false;
		k_work_schedule(&ping_work, K_NO_WAIT);
	}
}

static void ping_work_handler(struct k_work *work)
{
	uint8_t frame[FRAME_SIZE] = "PING";
	int rc;

	ARG_UNUSED(work);

	/* Be ready for the reply before sending. */
	if (!rzi_lora_receive_active()) {
		ping_waiting_for_rx = true;
		k_work_schedule(&receive_work, K_NO_WAIT);
		return;
	}

	k_mutex_lock(&state_lock, K_FOREVER);
	frame[FRAME_COUNTER_INDEX] = (uint8_t)ping_count;
	k_mutex_unlock(&state_lock);

	/* On acceptance, on_p2p_tx() schedules the next PING. */
	rc = rzi_lora_send(frame, sizeof(frame));
	if (rc != 0) {
		LOG_WRN("P2P send rejected: %s", rzi_err_str(rc));
		if (rc == -RZI_ERR_BUSY) {
			k_work_schedule(&ping_work, K_MSEC(P2P_RETRY_MS));
		} else {
			k_work_schedule(&ping_work, K_MSEC(PING_INTERVAL_MS));
		}
	}
}

static void pong_timeout_handler(struct k_work *work)
{
	ARG_UNUSED(work);

	k_mutex_lock(&state_lock, K_FOREVER);
	if (pong_deadline_ms != 0 && k_uptime_get() >= pong_deadline_ms) {
		LOG_WRN("No PONG for PING %u", (uint8_t)(ping_count - 1U));
		pong_deadline_ms = 0;
	}
	k_mutex_unlock(&state_lock);
}

/* --- Radio setup and network activation ----------------------------------- */

static int configure_p2p(void)
{
	struct rzi_lora_config config;
	int rc;

	rc = rzi_lora_register_callbacks(&p2p_callbacks);
	if (rc != 0) {
		return rc;
	}

	rc = rzi_lora_get_config(&config);
	if (rc != 0) {
		return rc;
	}

	/* Match samples/lora/ping_pong. rzi_init() already selected raw LoRa. */
	config.frequency_hz = P2P_FREQUENCY_HZ;
	config.spreading_factor = 9;
	config.bandwidth = 0;   /* 125 kHz */
	config.coding_rate = 0; /* 4/5 */
	config.preamble_length = 12;
	config.tx_power_dbm = 14;
	return rzi_lora_set_config(&config);
}

static int start_lorawan(void)
{
	static const uint8_t dev_eui[] = DT_PROP(USER_NODE, user_lorawan_device_eui);
	static const uint8_t join_eui[] = DT_PROP(USER_NODE, user_lorawan_join_eui);
	static const uint8_t app_key[] = DT_PROP(USER_NODE, user_lorawan_app_key);
	static const uint8_t zeros[16];
	int rc;

	BUILD_ASSERT(sizeof(dev_eui) == 8 && sizeof(join_eui) == 8 && sizeof(app_key) == 16);

	if (memcmp(dev_eui, zeros, sizeof(dev_eui)) == 0 &&
	    memcmp(join_eui, zeros, sizeof(join_eui)) == 0 &&
	    memcmp(app_key, zeros, sizeof(app_key)) == 0) {
		LOG_WRN("OTAA placeholders unchanged, running P2P only");
		return 0;
	}

	rc = rzi_lorawan_register_callbacks(&lorawan_callbacks);
	if (rc != 0) {
		return rc;
	}

	rc = rzi_lorawan_set_region(LORAWAN_REGION);
	if (rc != 0) {
		return rc;
	}

	rc = rzi_lorawan_set_dev_eui(dev_eui, sizeof(dev_eui));
	if (rc != 0) {
		return rc;
	}

	rc = rzi_lorawan_set_app_eui(join_eui, sizeof(join_eui));
	if (rc != 0) {
		return rc;
	}

	rc = rzi_lorawan_set_app_key(app_key, sizeof(app_key));
	if (rc != 0) {
		return rc;
	}

	rc = rzi_lorawan_set_activation(RZI_LORAWAN_ACTIVATION_OTAA);
	if (rc != 0) {
		return rc;
	}

	rc = rzi_lorawan_set_class(LORAWAN_CLASS);
	if (rc != 0) {
		return rc;
	}

	return rzi_lorawan_join();
}

/* --- Startup -------------------------------------------------------------- */

int main(void)
{
	int rc;

	rc = rzi_init();
	if (rc != 0) {
		LOG_ERR("rzi_init failed: %s", rzi_err_str(rc));
		return rc;
	}

	rc = configure_p2p();
	if (rc != 0) {
		LOG_ERR("P2P setup failed: %s", rzi_err_str(rc));
		return rc;
	}
	LOG_INF("P2P manager on %u Hz", (unsigned int)P2P_FREQUENCY_HZ);

	/* P2P runs independently of the join request and any modem retries. */
	rc = start_lorawan();
	if (rc != 0) {
		LOG_ERR("LoRaWAN startup failed: %s, continuing P2P", rzi_err_str(rc));
	}

	k_work_schedule(&receive_work, K_NO_WAIT);
	k_work_schedule(&ping_work, K_MSEC(FIRST_PING_DELAY_MS));
	return 0;
}
