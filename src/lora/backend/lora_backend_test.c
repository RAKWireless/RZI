/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Software raw LoRa backend for host tests.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>

#include "lora_backend.h"
#include "../../common/radio_services.h"

struct loopback_event {
	uint8_t size; /* Zero marks TX completion. */
	uint8_t data[RZI_LORA_MAX_PAYLOAD];
};

K_MSGQ_DEFINE(loopback_events, sizeof(struct loopback_event), 2, 4);
static K_MUTEX_DEFINE(loopback_lock);
static struct loopback_event last;

static int test_init(enum rzi_lora_modulation modulation)
{
	ARG_UNUSED(modulation);
	k_mutex_lock(&loopback_lock, K_FOREVER);
	last.size = 0U;
	k_mutex_unlock(&loopback_lock);
	return 0;
}

static int test_apply(const struct rzi_lora_config *config)
{
	ARG_UNUSED(config);
	return 0;
}

static int test_send(const uint8_t *data, size_t size)
{
	const struct loopback_event done = {0};

	k_mutex_lock(&loopback_lock, K_FOREVER);
	if (k_msgq_put(&loopback_events, &done, K_NO_WAIT) != 0) {
		k_mutex_unlock(&loopback_lock);
		return -RZI_ERR_BUSY;
	}
	memcpy(last.data, data, size);
	last.size = size;
	k_mutex_unlock(&loopback_lock);
	rzi_radio_dispatch_wake();
	return 0;
}

static int test_receive(uint32_t timeout_ms)
{
	if (timeout_ms == 0U) {
		return 0;
	}
	k_mutex_lock(&loopback_lock, K_FOREVER);
	if (last.size == 0U) {
		k_mutex_unlock(&loopback_lock);
		return 0;
	}
	if (k_msgq_put(&loopback_events, &last, K_NO_WAIT) != 0) {
		k_mutex_unlock(&loopback_lock);
		return -RZI_ERR_BUSY;
	}
	k_mutex_unlock(&loopback_lock);
	rzi_radio_dispatch_wake();
	return 0;
}

bool rzi_lora_dispatch_one(void)
{
	struct loopback_event event;

	if (k_msgq_get(&loopback_events, &event, K_NO_WAIT) != 0) {
		return false;
	}
	if (event.size == 0U) {
		rzi_lora_publish_tx_done(0);
	} else {
		rzi_lora_publish_rx(event.data, event.size, -80, -7);
	}
	return true;
}

static int test_ok(void)
{
	return 0;
}

static int test_get_rssi(int16_t *rssi_dbm)
{
	*rssi_dbm = -80;
	return 0;
}

static int test_count(uint32_t packet_count)
{
	ARG_UNUSED(packet_count);
	return 0;
}

static int test_cw(uint32_t frequency_hz, int8_t power_dbm, uint32_t duration_ms)
{
	ARG_UNUSED(frequency_hz);
	ARG_UNUSED(power_dbm);
	ARG_UNUSED(duration_ms);
	return 0;
}

const struct rzi_lora_backend_api rzi_lora_backend = {
	.init = test_init,
	.set_modulation = test_init,
	.apply_config = test_apply,
	.send = test_send,
	.receive = test_receive,
	.test_rssi = test_ok,
	.test_get_rssi = test_get_rssi,
	.test_tone = test_ok,
	.test_tx = test_count,
	.test_rx = test_count,
	.test_cw = test_cw,
	.test_stop = test_ok,
};
