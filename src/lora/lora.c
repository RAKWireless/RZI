/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Raw LoRa and FSK service implementation.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/spinlock.h>
#include <zephyr/sys/atomic.h>

#include <rzi/lora/lora.h>

#include "backend/lora_backend.h"

static K_MUTEX_DEFINE(lock);
static struct k_spinlock wake_lock;
static void (*poll_wakeup)(void);
static atomic_t active;
static enum rzi_lora_modulation modulation = RZI_LORA_MOD_LORA;
static struct rzi_lora_config config = {
	.frequency_hz = 868000000U,
	.spreading_factor = 7U,
	.bandwidth = 0U,
	.coding_rate = 0U,
	.preamble_length = 8U,
	.tx_power_dbm = 14,
	.sync_word = 0x3444U,
	.fsk_bitrate = 49152U,
	.fsk_deviation = 5000U,
};
static struct rzi_lora_callbacks callbacks;
static atomic_t rx_active;

static int check_thread(void)
{
	return k_is_in_isr() ? -RZI_ERR_ISR : 0;
}

static void apply_cipher(uint8_t *data, size_t size, const struct rzi_lora_config *settings)
{
	if (!settings->encrypt) {
		return;
	}
	for (size_t i = 0; i < size; ++i) {
		data[i] ^= settings->key[i % 16U] ^ settings->iv[i % 16U];
	}
}

void rzi_lora_publish_tx_done(int error)
{
	struct rzi_lora_callbacks snapshot;

	k_mutex_lock(&lock, K_FOREVER);
	snapshot = callbacks;
	k_mutex_unlock(&lock);
	if (snapshot.tx_done != NULL) {
		snapshot.tx_done(error, snapshot.user_data);
	}
}

void rzi_lora_publish_rx(const uint8_t *data, size_t size, int16_t rssi_dbm, int8_t snr_db)
{
	struct rzi_lora_callbacks snapshot;
	uint8_t payload[RZI_LORA_MAX_PAYLOAD];
	size_t copy = size > sizeof(payload) ? sizeof(payload) : size;

	if (data == NULL || copy == 0U) {
		return;
	}
	memcpy(payload, data, copy);
	k_mutex_lock(&lock, K_FOREVER);
	snapshot = callbacks;
	apply_cipher(payload, copy, &config);
	k_mutex_unlock(&lock);
	if (snapshot.rx_done != NULL) {
		snapshot.rx_done(payload, copy, rssi_dbm, snr_db, snapshot.user_data);
	}
}

int rzi_lora_register_callbacks(const struct rzi_lora_callbacks *table)
{
	int rc = check_thread();

	if (rc != 0) {
		return rc;
	}
	if (table == NULL) {
		return -RZI_ERR_INVALID;
	}
	k_mutex_lock(&lock, K_FOREVER);
	callbacks = *table;
	k_mutex_unlock(&lock);
	return 0;
}

int rzi_lora_init(enum rzi_lora_modulation value)
{
	int rc = check_thread();

	if (rc != 0) {
		return rc;
	}
	if (value != RZI_LORA_MOD_LORA && value != RZI_LORA_MOD_FSK) {
		return -RZI_ERR_INVALID;
	}
	if (rzi_lora_backend.init == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	k_mutex_lock(&lock, K_FOREVER);
	if (atomic_get(&active)) {
		k_mutex_unlock(&lock);
		return -RZI_ERR_ALREADY;
	}
	rc = rzi_lora_backend.init(value);
	if (rc != 0) {
		k_mutex_unlock(&lock);
		return rc;
	}
	if (rzi_lora_backend.apply_config != NULL) {
		rc = rzi_lora_backend.apply_config(&config);
	}
	if (rc != 0) {
		if (rzi_lora_backend.stop != NULL) {
			(void)rzi_lora_backend.stop();
		}
		k_mutex_unlock(&lock);
		return rc;
	}
	modulation = value;
	atomic_set(&active, 1);
	k_mutex_unlock(&lock);
	return 0;
}

static int stop_radio(int (*stop)(void))
{
	int rc = check_thread();

	if (rc != 0) {
		return rc;
	}
	k_mutex_lock(&lock, K_FOREVER);
	if (!atomic_get(&active)) {
		atomic_clear(&rx_active);
		k_mutex_unlock(&lock);
		return 0;
	}
	if (stop == NULL) {
		k_mutex_unlock(&lock);
		return -RZI_ERR_NOT_SUPPORTED;
	}
	rc = stop();
	if (rc == 0) {
		atomic_clear(&active);
		atomic_clear(&rx_active);
	}
	k_mutex_unlock(&lock);
	return rc;
}

int rzi_lora_stop(void)
{
	return stop_radio(rzi_lora_backend.stop);
}

int rzi_lora_stop_for_switch(void)
{
	return stop_radio(rzi_lora_backend.stop_for_switch != NULL
				  ? rzi_lora_backend.stop_for_switch
				  : rzi_lora_backend.stop);
}

bool rzi_lora_is_active(void)
{
	return atomic_get(&active) != 0;
}

int rzi_lora_deinit(void)
{
	int rc = rzi_lora_stop();

	if (rc != 0) {
		return rc;
	}
	k_mutex_lock(&lock, K_FOREVER);
	if (rzi_lora_backend.deinit != NULL) {
		rc = rzi_lora_backend.deinit();
	}
	if (rc == 0) {
		memset(&callbacks, 0, sizeof(callbacks));
	}
	k_mutex_unlock(&lock);
	return rc;
}

int rzi_lora_get_config(struct rzi_lora_config *out)
{
	int rc = check_thread();

	if (rc != 0) {
		return rc;
	}
	if (out == NULL) {
		return -RZI_ERR_INVALID;
	}
	k_mutex_lock(&lock, K_FOREVER);
	*out = config;
	k_mutex_unlock(&lock);
	return 0;
}

int rzi_lora_set_config(const struct rzi_lora_config *in)
{
	int rc = check_thread();

	if (rc != 0) {
		return rc;
	}
	if (in == NULL || in->spreading_factor < 5U || in->spreading_factor > 12U ||
	    in->tx_power_dbm < 5 || in->tx_power_dbm > 22 || in->preamble_length < 5U ||
	    in->coding_rate > 3U) {
		return -RZI_ERR_INVALID;
	}
	k_mutex_lock(&lock, K_FOREVER);
	config = *in;
	if (atomic_get(&active) && rzi_lora_backend.apply_config != NULL) {
		rc = rzi_lora_backend.apply_config(&config);
	}
	k_mutex_unlock(&lock);
	return rc;
}

int rzi_lora_send(const uint8_t *data, size_t size)
{
	uint8_t framed[RZI_LORA_MAX_PAYLOAD];
	int rc = check_thread();

	if (rc != 0) {
		return rc;
	}
	if (data == NULL || size == 0U) {
		return -RZI_ERR_INVALID;
	}
	if (size > RZI_LORA_MAX_PAYLOAD) {
		return -RZI_ERR_TOO_LARGE;
	}
	if (!atomic_get(&active) || rzi_lora_backend.send == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	memcpy(framed, data, size);
	k_mutex_lock(&lock, K_FOREVER);
	apply_cipher(framed, size, &config);
	k_mutex_unlock(&lock);
	return rzi_lora_backend.send(framed, size);
}

int rzi_lora_receive(uint32_t timeout_ms)
{
	int rc = check_thread();

	if (rc != 0) {
		return rc;
	}
	if (!atomic_get(&active) || rzi_lora_backend.receive == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	rc = rzi_lora_backend.receive(timeout_ms);
	if (rc == 0) {
		if (timeout_ms == 0U) {
			atomic_clear(&rx_active);
		} else {
			atomic_set(&rx_active, 1);
		}
	}
	return rc;
}

bool rzi_lora_receive_active(void)
{
	if (rzi_lora_backend.receive_active != NULL) {
		return rzi_lora_backend.receive_active();
	}
	return atomic_get(&rx_active) != 0;
}

void rzi_lora_set_poll_wakeup(void (*wakeup)(void))
{
	k_spinlock_key_t key = k_spin_lock(&wake_lock);

	poll_wakeup = wakeup;
	k_spin_unlock(&wake_lock, key);
}

void rzi_lora_notify_poll(void)
{
	void (*wakeup)(void);
	k_spinlock_key_t key = k_spin_lock(&wake_lock);

	wakeup = poll_wakeup;
	k_spin_unlock(&wake_lock, key);
	if (wakeup != NULL) {
		wakeup();
	}
}

uint32_t rzi_lora_get_rx_drops(void)
{
	return rzi_lora_backend.rx_drops != NULL ? rzi_lora_backend.rx_drops() : 0U;
}

void rzi_lora_poll(void)
{
	if (rzi_lora_backend.poll != NULL) {
		rzi_lora_backend.poll();
	}
}

static int call_test(int (*fn)(void))
{
	int rc = check_thread();

	if (rc != 0) {
		return rc;
	}
	if (fn == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	return fn();
}

int rzi_lora_test_rssi(void)
{
	return call_test(rzi_lora_backend.test_rssi);
}

int rzi_lora_test_get_rssi(int16_t *rssi_dbm)
{
	int rc = check_thread();

	if (rc != 0) {
		return rc;
	}
	if (rssi_dbm == NULL) {
		return -RZI_ERR_INVALID;
	}
	if (rzi_lora_backend.test_get_rssi == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	return rzi_lora_backend.test_get_rssi(rssi_dbm);
}

int rzi_lora_test_tone(void)
{
	return call_test(rzi_lora_backend.test_tone);
}

int rzi_lora_test_tx(uint32_t packet_count)
{
	int rc = check_thread();

	if (rc != 0) {
		return rc;
	}
	if (rzi_lora_backend.test_tx == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	return rzi_lora_backend.test_tx(packet_count);
}

int rzi_lora_test_rx(uint32_t packet_count)
{
	int rc = check_thread();

	if (rc != 0) {
		return rc;
	}
	if (rzi_lora_backend.test_rx == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	return rzi_lora_backend.test_rx(packet_count);
}

int rzi_lora_test_cw(uint32_t frequency_hz, int8_t power_dbm, uint32_t duration_ms)
{
	int rc = check_thread();

	if (rc != 0) {
		return rc;
	}
	if (rzi_lora_backend.test_cw == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	return rzi_lora_backend.test_cw(frequency_hz, power_dbm, duration_ms);
}

int rzi_lora_test_stop(void)
{
	return call_test(rzi_lora_backend.test_stop);
}
