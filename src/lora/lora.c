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

#include "../common/radio_band.h"
#include "../common/radio_services.h"
#include "backend/lora_backend.h"

#define DEFAULT_HIGH_BAND_HZ 868000000U
#define DEFAULT_LOW_BAND_HZ  470000000U

/* Serialize configuration changes and callback snapshots. */
static K_MUTEX_DEFINE(p2p_service_lock);

/* The radio completion path only needs the poll wakeup hook. */
static struct k_spinlock p2p_poll_wakeup_lock;
static void (*poll_wakeup)(void);

/* The backend can be attached before LoRaWAN finishes shared startup. */
static bool p2p_backend_prepared;
static enum rzi_lora_modulation modulation = RZI_LORA_MOD_LORA;
static struct rzi_lora_config config = {
	.frequency_hz = RZI_HAS_BAND_STRAP ? 0U : DEFAULT_HIGH_BAND_HZ,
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

/* Used only when the backend cannot report RX activity. */
static atomic_t fallback_rx_active;

static int check_thread(void)
{
	return k_is_in_isr() ? -RZI_ERR_ISR : 0;
}

/* Called under p2p_service_lock so an explicit configuration always wins over the default. */
static int prepare_frequency(void)
{
	enum rzi_radio_band band = rzi_radio_band_get();

	if (band == RZI_BAND_UNKNOWN) {
		return -RZI_ERR_NOT_READY;
	}
	if (RZI_HAS_BAND_STRAP && config.frequency_hz == 0U) {
		config.frequency_hz =
			band == RZI_BAND_LOW ? DEFAULT_LOW_BAND_HZ : DEFAULT_HIGH_BAND_HZ;
	}
	return 0;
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

	k_mutex_lock(&p2p_service_lock, K_FOREVER);
	snapshot = callbacks;
	k_mutex_unlock(&p2p_service_lock);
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
	k_mutex_lock(&p2p_service_lock, K_FOREVER);
	snapshot = callbacks;
	apply_cipher(payload, copy, &config);
	k_mutex_unlock(&p2p_service_lock);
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
	k_mutex_lock(&p2p_service_lock, K_FOREVER);
	callbacks = *table;
	k_mutex_unlock(&p2p_service_lock);
	return 0;
}

/* Called only from rzi_init(). A retry reuses both RAC reservations. */
int rzi_lora_prepare(void)
{
	int rc;

	k_mutex_lock(&p2p_service_lock, K_FOREVER);
	if (p2p_backend_prepared) {
		k_mutex_unlock(&p2p_service_lock);
		return 0;
	}
	rc = prepare_frequency();
	if (rc == 0) {
		rc = rzi_lora_backend.init(modulation);
	}
	if (rc == 0 && rzi_lora_backend.apply_config != NULL) {
		rc = rzi_lora_backend.apply_config(&config);
	}
	p2p_backend_prepared = rc == 0;
	k_mutex_unlock(&p2p_service_lock);
	return rc;
}

bool rzi_lora_is_active(void)
{
	return rzi_radio_services_ready();
}

int rzi_lora_switch_modulation(enum rzi_lora_modulation value, bool force)
{
	int rc = check_thread();

	if (rc != 0) {
		return rc;
	}
	if (value != RZI_LORA_MOD_LORA && value != RZI_LORA_MOD_FSK) {
		return -RZI_ERR_INVALID;
	}
	if (!rzi_lora_is_active()) {
		return -RZI_ERR_NOT_READY;
	}

	k_mutex_lock(&p2p_service_lock, K_FOREVER);
	if (force || modulation != value) {
		rc = rzi_lora_backend.set_modulation(value);
		if (rc == 0) {
			modulation = value;
			atomic_clear(&fallback_rx_active);
		}
	}
	k_mutex_unlock(&p2p_service_lock);
	return rc;
}

int rzi_lora_set_modulation(enum rzi_lora_modulation value)
{
	return rzi_lora_switch_modulation(value, false);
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
	k_mutex_lock(&p2p_service_lock, K_FOREVER);
	rc = prepare_frequency();
	if (rc == 0) {
		*out = config;
	}
	k_mutex_unlock(&p2p_service_lock);
	return rc;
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
	rc = rzi_radio_check_frequency(in->frequency_hz);
	if (rc != 0) {
		return rc;
	}
	k_mutex_lock(&p2p_service_lock, K_FOREVER);
	if (p2p_backend_prepared && rzi_lora_backend.apply_config != NULL) {
		rc = rzi_lora_backend.apply_config(in);
	}
	if (rc == 0) {
		config = *in;
	}
	k_mutex_unlock(&p2p_service_lock);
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
	if (!rzi_lora_is_active()) {
		return -RZI_ERR_NOT_READY;
	}
	if (rzi_lora_backend.send == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	memcpy(framed, data, size);
	k_mutex_lock(&p2p_service_lock, K_FOREVER);
	apply_cipher(framed, size, &config);
	k_mutex_unlock(&p2p_service_lock);
	return rzi_lora_backend.send(framed, size);
}

int rzi_lora_receive(uint32_t timeout_ms)
{
	int rc = check_thread();

	if (rc != 0) {
		return rc;
	}
	if (!rzi_lora_is_active()) {
		return -RZI_ERR_NOT_READY;
	}
	if (rzi_lora_backend.receive == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	rc = rzi_lora_backend.receive(timeout_ms);
	if (rc == 0) {
		if (timeout_ms == 0U) {
			atomic_clear(&fallback_rx_active);
		} else {
			atomic_set(&fallback_rx_active, 1);
		}
	}
	return rc;
}

bool rzi_lora_receive_active(void)
{
	if (!rzi_lora_is_active()) {
		return false;
	}
	if (rzi_lora_backend.receive_active != NULL) {
		return rzi_lora_backend.receive_active();
	}
	return atomic_get(&fallback_rx_active) != 0;
}

void rzi_lora_set_poll_wakeup(void (*wakeup)(void))
{
	k_spinlock_key_t key = k_spin_lock(&p2p_poll_wakeup_lock);

	poll_wakeup = wakeup;
	k_spin_unlock(&p2p_poll_wakeup_lock, key);
}

void rzi_lora_notify_poll(void)
{
	void (*wakeup)(void);
	k_spinlock_key_t key = k_spin_lock(&p2p_poll_wakeup_lock);

	wakeup = poll_wakeup;
	k_spin_unlock(&p2p_poll_wakeup_lock, key);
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
	if (rzi_lora_is_active() && rzi_lora_backend.poll != NULL) {
		rzi_lora_backend.poll();
	}
}

static int call_test(int (*fn)(void))
{
	int rc = check_thread();

	if (rc != 0 || !rzi_lora_is_active()) {
		return rc != 0 ? rc : -RZI_ERR_NOT_READY;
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

	if (rc != 0 || !rzi_lora_is_active()) {
		return rc != 0 ? rc : -RZI_ERR_NOT_READY;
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

	if (rc != 0 || !rzi_lora_is_active()) {
		return rc != 0 ? rc : -RZI_ERR_NOT_READY;
	}
	if (rzi_lora_backend.test_tx == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	return rzi_lora_backend.test_tx(packet_count);
}

int rzi_lora_test_rx(uint32_t packet_count)
{
	int rc = check_thread();

	if (rc != 0 || !rzi_lora_is_active()) {
		return rc != 0 ? rc : -RZI_ERR_NOT_READY;
	}
	if (rzi_lora_backend.test_rx == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	return rzi_lora_backend.test_rx(packet_count);
}

int rzi_lora_test_cw(uint32_t frequency_hz, int8_t power_dbm, uint32_t duration_ms)
{
	int rc = check_thread();

	if (rc != 0 || !rzi_lora_is_active()) {
		return rc != 0 ? rc : -RZI_ERR_NOT_READY;
	}
	if (rzi_lora_backend.test_cw == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	rc = rzi_radio_check_frequency(frequency_hz);
	if (rc != 0) {
		return rc;
	}
	return rzi_lora_backend.test_cw(frequency_hz, power_dbm, duration_ms);
}

int rzi_lora_test_stop(void)
{
	return call_test(rzi_lora_backend.test_stop);
}
