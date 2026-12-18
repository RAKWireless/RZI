/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <rzi/init.h>
#include <rzi/lora/lora.h>

LOG_MODULE_REGISTER(rzi_ping_pong, LOG_LEVEL_INF);

#define TX_TIMEOUT_MS       2000
#define IDLE_LOG_MS         30000
#define RX_CONTINUOUS       65535U
#define PREAMBLE_LENGTH     12
#define LORA_BW_125_KHZ     0U
#define LORA_CR_4_5         0U
#define HEADER_SIZE         4
#define FRAME_SIZE          (HEADER_SIZE + 2)
#define FRAME_COUNTER_INDEX (HEADER_SIZE + 1)

struct rx_packet {
	uint8_t frame[FRAME_SIZE];
	int16_t rssi_dbm;
	int8_t snr_db;
};

K_MSGQ_DEFINE(rx_packets, sizeof(struct rx_packet), 1, 4);
static K_SEM_DEFINE(tx_done, 0, 1);
static int tx_error;

static void on_tx_done(int error, void *user_data)
{
	ARG_UNUSED(user_data);
	tx_error = error;
	k_sem_give(&tx_done);
}

static void on_rx_done(const uint8_t *data, size_t size, int16_t rssi_dbm, int8_t snr_db,
		       void *user_data)
{
	struct rx_packet packet = {.rssi_dbm = rssi_dbm, .snr_db = snr_db};

	ARG_UNUSED(user_data);
	if (size != FRAME_SIZE || data[HEADER_SIZE] != 0U) {
		return;
	}
	memcpy(packet.frame, data, size);
	(void)k_msgq_put(&rx_packets, &packet, K_NO_WAIT);
}

static const struct rzi_lora_callbacks lora_callbacks = {
	.tx_done = on_tx_done,
	.rx_done = on_rx_done,
};

static int configure_radio(void)
{
	struct rzi_lora_config config;
	int rc = rzi_lora_get_config(&config);

	if (rc != 0) {
		return rc;
	}
	config.frequency_hz = CONFIG_APP_PING_PONG_FREQUENCY_HZ;
	config.spreading_factor = CONFIG_APP_PING_PONG_SPREADING_FACTOR;
	config.bandwidth = LORA_BW_125_KHZ;
	config.coding_rate = LORA_CR_4_5;
	config.preamble_length = PREAMBLE_LENGTH;
	config.tx_power_dbm = CONFIG_APP_PING_PONG_TX_POWER_DBM;
	return rzi_lora_set_config(&config);
}

static int start_radio(void)
{
	int rc = rzi_lora_register_callbacks(&lora_callbacks);

	if (rc != 0) {
		LOG_ERR("LoRa callback registration failed: %s", rzi_err_str(rc));
		return rc;
	}
	rc = configure_radio();
	if (rc != 0) {
		LOG_ERR("LoRa config failed: %s", rzi_err_str(rc));
		return rc;
	}
	rc = rzi_lora_set_modulation(RZI_LORA_MOD_LORA);
	if (rc != 0) {
		LOG_ERR("Modulation selection failed: %s", rzi_err_str(rc));
		return rc;
	}
	return 0;
}

static int send_frame(const char *header, uint8_t counter)
{
	static bool awaiting_late_tx;
	uint8_t frame[FRAME_SIZE];
	int rc;

	/* A timeout does not cancel TX. Drain its result before starting another. */
	if (awaiting_late_tx) {
		if (k_sem_take(&tx_done, K_NO_WAIT) != 0) {
			return -RZI_ERR_BUSY;
		}
		awaiting_late_tx = false;
	}
	memcpy(frame, header, HEADER_SIZE);
	frame[HEADER_SIZE] = 0U;
	frame[FRAME_COUNTER_INDEX] = counter;
	rc = rzi_lora_receive(0);
	if (rc != 0) {
		LOG_WRN("%s %u rejected: %s", header, counter, rzi_err_str(rc));
		return rc;
	}
	rc = rzi_lora_send(frame, sizeof(frame));
	if (rc != 0) {
		LOG_WRN("%s %u rejected: %s", header, counter, rzi_err_str(rc));
		return rc;
	}
	if (k_sem_take(&tx_done, K_MSEC(TX_TIMEOUT_MS)) != 0) {
		awaiting_late_tx = true;
		LOG_WRN("%s %u completion timed out", header, counter);
		return -RZI_ERR_TIMEOUT;
	}
	return tx_error;
}

static int start_receive(void)
{
	int rc;

	if (rzi_lora_receive_active()) {
		return 0;
	}
	k_msgq_purge(&rx_packets);
	rc = rzi_lora_receive(RX_CONTINUOUS);
	if (rc != 0) {
		LOG_WRN("Receive rejected: %s", rzi_err_str(rc));
	}
	return rc;
}

static void run_manager(void)
{
	struct rx_packet packet;
	uint32_t received = 0;
	uint32_t lost = 0;
	uint8_t counter = 0;

	LOG_INF("Manager: sending PING every %d ms", CONFIG_APP_PING_PONG_DELAY_MS);
	for (;;) {
		if (send_frame("PING", counter) == 0 && start_receive() == 0 &&
		    k_msgq_get(&rx_packets, &packet, K_MSEC(CONFIG_APP_PING_PONG_RX_TIMEOUT_MS)) ==
			    0 &&
		    memcmp(packet.frame, "PONG", HEADER_SIZE) == 0 &&
		    packet.frame[FRAME_COUNTER_INDEX] == counter) {
			++received;
			LOG_INF("PONG %u: RSSI %d dBm, SNR %d dB (%u received, %u lost)", counter,
				packet.rssi_dbm, packet.snr_db, received, lost);
		} else {
			++lost;
			LOG_WRN("No PONG for PING %u (%u received, %u lost)", counter, received,
				lost);
		}
		++counter;
		k_sleep(K_MSEC(CONFIG_APP_PING_PONG_DELAY_MS));
	}
}

static void run_subordinate(void)
{
	struct rx_packet packet;
	uint8_t counter;

	LOG_INF("Subordinate: waiting for PING");
	for (;;) {
		if (start_receive() != 0) {
			k_sleep(K_SECONDS(1));
			continue;
		}
		if (k_msgq_get(&rx_packets, &packet, K_MSEC(IDLE_LOG_MS)) != 0) {
			LOG_INF("No PING for %d s", IDLE_LOG_MS / MSEC_PER_SEC);
			continue;
		}
		if (memcmp(packet.frame, "PING", HEADER_SIZE) != 0) {
			continue;
		}
		counter = packet.frame[FRAME_COUNTER_INDEX];
		LOG_INF("PING %u: RSSI %d dBm, SNR %d dB", counter, packet.rssi_dbm, packet.snr_db);
		k_sleep(K_MSEC(CONFIG_APP_PING_PONG_REPLY_DELAY_MS));
		if (send_frame("PONG", counter) != 0) {
			LOG_WRN("PONG %u failed", counter);
		}
	}
}

int main(void)
{
	int rc;

	rc = rzi_init();
	if (rc != 0) {
		LOG_ERR("rzi_init failed: %s", rzi_err_str(rc));
		return rc;
	}

	LOG_INF("RZI LoRa ping-pong: %d Hz, SF%d, %d dBm", CONFIG_APP_PING_PONG_FREQUENCY_HZ,
		CONFIG_APP_PING_PONG_SPREADING_FACTOR, CONFIG_APP_PING_PONG_TX_POWER_DBM);
	rc = start_radio();
	if (rc != 0) {
		return rc;
	}
	if (IS_ENABLED(CONFIG_APP_PING_PONG_MANAGER)) {
		run_manager();
	} else {
		run_subordinate();
	}
	return 0;
}
