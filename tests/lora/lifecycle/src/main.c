/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/sys/atomic.h>
#include <zephyr/ztest.h>

#include <rzi/init.h>
#include <rzi/lora/lora.h>

static atomic_t tx_callbacks;
static K_SEM_DEFINE(tx_done, 0, 1);
static K_SEM_DEFINE(rx_done, 0, 1);
static k_tid_t caller;
static int rx_rc;
static uint8_t received;

static void on_tx_done(int error, void *user_data)
{
	ARG_UNUSED(user_data);
	zassert_ok(error);
	zassert_not_equal(k_current_get(), caller);
	if (atomic_inc(&tx_callbacks) == 0) {
		/* A callback can submit the next operation without blocking. */
		rx_rc = rzi_lora_receive(65535);
	}
	k_sem_give(&tx_done);
}

static void on_rx_done(const uint8_t *data, size_t size, int16_t rssi, int8_t snr, void *user_data)
{
	ARG_UNUSED(rssi);
	ARG_UNUSED(snr);
	ARG_UNUSED(user_data);
	zassert_not_equal(k_current_get(), caller);
	zassert_equal(size, 1);
	received = data[0];
	k_sem_give(&rx_done);
}

ZTEST(rzi_lora_lifecycle, test_modulation_switch_preserves_callbacks)
{
	const struct rzi_lora_callbacks callbacks = {
		.tx_done = on_tx_done,
		.rx_done = on_rx_done,
	};
	const uint8_t payload = 0x5a;

	caller = k_current_get();
	zassert_ok(rzi_lora_register_callbacks(&callbacks));
	zassert_equal(rzi_lora_send(&payload, sizeof(payload)), -RZI_ERR_NOT_READY);
	zassert_equal(rzi_lora_receive(65535), -RZI_ERR_NOT_READY);
	zassert_false(rzi_lora_receive_active());
	zassert_equal(rzi_lora_set_modulation(RZI_LORA_MOD_LORA), -RZI_ERR_NOT_READY);
	zassert_ok(rzi_init());
	zassert_false(rzi_lora_receive_active());
	zassert_equal(rzi_lora_get_rx_drops(), 0U);
	zassert_ok(rzi_lora_send(&payload, sizeof(payload)));
	zassert_ok(k_sem_take(&tx_done, K_SECONDS(1)));
	zassert_equal(atomic_get(&tx_callbacks), 1);
	zassert_ok(rx_rc);
	zassert_ok(k_sem_take(&rx_done, K_SECONDS(1)));
	zassert_equal(received, payload);
	zassert_ok(rzi_lora_set_modulation(RZI_LORA_MOD_LORA));
	zassert_true(rzi_lora_receive_active());
	zassert_ok(rzi_lora_set_modulation(RZI_LORA_MOD_FSK));
	zassert_false(rzi_lora_receive_active());
	zassert_ok(rzi_init());
	zassert_ok(rzi_lora_send(&payload, sizeof(payload)));
	zassert_ok(k_sem_take(&tx_done, K_SECONDS(1)));
	zassert_equal(atomic_get(&tx_callbacks), 2);
	zassert_ok(rzi_lora_set_modulation(RZI_LORA_MOD_LORA));
	zassert_ok(rzi_lora_send(&payload, sizeof(payload)));
	zassert_ok(k_sem_take(&tx_done, K_SECONDS(1)));
	zassert_equal(atomic_get(&tx_callbacks), 3);
}

ZTEST_SUITE(rzi_lora_lifecycle, NULL, NULL, NULL, NULL, NULL);
