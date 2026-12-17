/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/ztest.h>

#include <rzi/init.h>
#include <rzi/at/at.h>
#include <rzi/lora/lora.h>

static atomic_t switch_error;
static enum rzi_lora_modulation active_modulation;

int __real_rzi_lora_switch_modulation(enum rzi_lora_modulation modulation, bool force);

int __wrap_rzi_lora_switch_modulation(enum rzi_lora_modulation modulation, bool force)
{
	int rc = (int)atomic_set(&switch_error, 0);

	if (rc == 0) {
		rc = __real_rzi_lora_switch_modulation(modulation, force);
	}
	if (rc == 0) {
		active_modulation = modulation;
	}
	return rc;
}

#if defined(CONFIG_RZI_AT_NVM)
#include <rzi/storage/storage.h>

#include "at_priv.h"

/* Pin the on-flash format used by devices programmed before AT owned this record. */
static void seed_mode(uint16_t version, uint8_t mode)
{
	zassert_ok(rzi_storage_write_record("rzi", "network_mode", version, &mode, sizeof(mode)));
}

static void assert_saved_mode(uint8_t expected)
{
	uint8_t stored;
	uint16_t version;
	size_t size;

	zassert_ok(rzi_storage_read_record("rzi", "network_mode", &version, &stored, sizeof(stored),
					   &size));
	zassert_equal(version, 1U);
	zassert_equal(size, sizeof(stored));
	zassert_equal(stored, expected);
}

static atomic_t write_error;
int __real_rzi_storage_write_record(const char *ns, const char *key, uint16_t version,
				    const void *value, size_t size);

int __wrap_rzi_storage_write_record(const char *ns, const char *key, uint16_t version,
				    const void *value, size_t size)
{
	if (strcmp(ns, "rzi") == 0 && strcmp(key, "network_mode") == 0) {
		int rc = (int)atomic_set(&write_error, 0);

		if (rc != 0) {
			return rc;
		}
	}
	return __real_rzi_storage_write_record(ns, key, version, value, size);
}
#endif

#if defined(CONFIG_RZI_LORAWAN)
#include "backend/lorawan_backend.h"

static rzi_lorawan_event_sink_t wan_sink;
static atomic_t joined;
static atomic_t join_calls;

static int fake_init(enum rzi_lorawan_region region, rzi_lorawan_event_sink_t sink)
{
	ARG_UNUSED(region);
	wan_sink = sink;
	return 0;
}

static int fake_set_otaa(const struct rzi_lorawan_join_otaa *otaa, uint8_t fields)
{
	ARG_UNUSED(otaa);
	ARG_UNUSED(fields);
	return atomic_get(&joined) ? -RZI_ERR_BUSY : 0;
}

static int fake_clear_credentials(void)
{
	const struct rzi_lorawan_join_otaa empty = {0};

	return fake_set_otaa(&empty, RZI_OTAA_ALL);
}

static int fake_join(const struct rzi_lorawan_join_config *config)
{
	const struct rzi_lorawan_backend_event event = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_JOINED,
	};

	ARG_UNUSED(config);
	atomic_inc(&join_calls);
	atomic_set(&joined, 1);
	wan_sink(&event);
	return 0;
}

static int fake_leave(void)
{
	atomic_clear(&joined);
	return 0;
}

static int fake_send(uint8_t port, const uint8_t *data, size_t size,
		     enum rzi_lorawan_message_type type)
{
	ARG_UNUSED(port);
	ARG_UNUSED(data);
	ARG_UNUSED(size);
	const struct rzi_lorawan_backend_event event = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_TXDONE,
		.payload.notification.event.txdone.status = RZI_LORAWAN_EVENT_TXDONE_SENT,
	};

	ARG_UNUSED(type);
	wan_sink(&event);
	return 0;
}

static int fake_set_class(enum rzi_lorawan_class device_class)
{
	ARG_UNUSED(device_class);
	return 0;
}

static int fake_is_joined(bool *value)
{
	*value = atomic_get(&joined) != 0;
	return 0;
}

static int fake_false(bool *value)
{
	*value = false;
	return 0;
}

static const struct rzi_lorawan_credentials_ops fake_credentials_ops = {
	.set_otaa_credentials = fake_set_otaa,
	.clear_credentials = fake_clear_credentials,
};

const struct rzi_lorawan_backend_api rzi_lorawan_backend = {
	.base.init = fake_init,
	.base.join = fake_join,
	.base.leave = fake_leave,
	.base.send = fake_send,
	.base.set_class = fake_set_class,
	.base.is_joined = fake_is_joined,
	.base.is_busy = fake_false,
	.credentials = &fake_credentials_ops,
};
#endif

K_SEM_DEFINE(output_ready, 0, 16);
K_MUTEX_DEFINE(output_lock);
static char output[256];
static size_t output_size;

static int io_write(const uint8_t *data, size_t size, void *user_data)
{
	ARG_UNUSED(user_data);
	k_mutex_lock(&output_lock, K_FOREVER);
	zassert_true(output_size + size < sizeof(output));
	memcpy(output + output_size, data, size);
	output_size += size;
	output[output_size] = '\0';
	k_mutex_unlock(&output_lock);
	k_sem_give(&output_ready);
	return 0;
}

static void send_command(const char *command, const char *expected)
{
	int64_t deadline = k_uptime_get() + 1000;

	k_mutex_lock(&output_lock, K_FOREVER);
	output_size = 0;
	output[0] = '\0';
	k_sem_reset(&output_ready);
	k_mutex_unlock(&output_lock);
	zassert_ok(rzi_at_receive((const uint8_t *)command, strlen(command)));
	for (;;) {
		bool found;
		int64_t remaining = deadline - k_uptime_get();

		zassert_true(remaining > 0);
		zassert_ok(k_sem_take(&output_ready, K_MSEC(remaining)));
		k_mutex_lock(&output_lock, K_FOREVER);
		found = strstr(output, expected) != NULL;
		k_mutex_unlock(&output_lock);
		if (found) {
			return;
		}
	}
}

static void *setup(void)
{
	const struct rzi_at_io io = {.write = io_write};

	zassert_ok(rzi_init());
#if defined(CONFIG_RZI_AT_NVM)
	seed_mode(1U, 2U);
#endif
	zassert_ok(rzi_at_init(&io, NULL, 0));
#if defined(CONFIG_RZI_AT_NVM)
	send_command("AT+NWM=?\r", "AT+NWM=2\r\nOK\r\n");
#endif
	return NULL;
}

static void prepare_lora(void *fixture)
{
	int64_t deadline = k_uptime_get() + 1000;

	ARG_UNUSED(fixture);
	atomic_clear(&switch_error);
	send_command("AT+NWM=0\r", "\r\nOK\r\n");
	while (!rzi_lora_is_active() && k_uptime_get() < deadline) {
		k_sleep(K_MSEC(1));
	}
	zassert_true(rzi_lora_is_active());
	zassert_equal(active_modulation, RZI_LORA_MOD_LORA);
}

static void assert_lora_restored(void)
{
	send_command("AT+NWM=?\r", "AT+NWM=0\r\nOK\r\n");
	zassert_true(rzi_lora_is_active());
	zassert_equal(active_modulation, RZI_LORA_MOD_LORA);
}

ZTEST(rzi_at_lora_command, test_switches_both_modulations)
{
	send_command("AT+NWM=2\r", "\r\nOK\r\n");
	zassert_true(rzi_lora_is_active());
	zassert_equal(active_modulation, RZI_LORA_MOD_FSK);
	send_command("AT+NWM=?\r", "AT+NWM=2\r\nOK\r\n");
	send_command("AT+NWM=0\r", "\r\nOK\r\n");
	assert_lora_restored();
}

ZTEST(rzi_at_lora_command, test_invalid_mode_preserves_receiver)
{
	send_command("AT+PRECV=65535\r", "\r\nOK\r\n");
	send_command("AT+NWM=3\r", "AT_PARAM_ERROR");
	assert_lora_restored();
	send_command("AT+PRECV=?\r", "AT+PRECV=65535");
	send_command("AT+PRECV=0\r", "\r\nOK\r\n");
}

ZTEST(rzi_at_lora_command, test_same_mode_does_not_restart_radio)
{
	send_command("AT+PRECV=65535\r", "\r\nOK\r\n");
	send_command("AT+NWM=0\r", "\r\nOK\r\n");
	zassert_true(rzi_lora_receive_active());
	send_command("AT+PRECV=0\r", "\r\nOK\r\n");
	assert_lora_restored();
}

ZTEST(rzi_at_lora_command, test_switch_failure_keeps_previous_mode)
{
	atomic_set(&switch_error, -RZI_ERR_IO);
	send_command("AT+NWM=2\r", "\r\nAT_ERROR\r\n");
	assert_lora_restored();
}

ZTEST(rzi_at_lora_command, test_busy_preserves_previous_mode)
{
	atomic_set(&switch_error, -RZI_ERR_BUSY);
	send_command("AT+NWM=2\r", "\r\nAT_BUSY_ERROR\r\n");
	assert_lora_restored();
}

#if defined(CONFIG_RZI_AT_COMMAND_LORAWAN)
static void set_join_credentials(void)
{
	send_command("AT+DEVEUI=1122334455667788\r", "\r\nOK\r\n");
	send_command("AT+APPEUI=0102030405060708\r", "\r\nOK\r\n");
	send_command("AT+APPKEY=00112233445566778899AABBCCDDEEFF\r", "\r\nOK\r\n");
}

ZTEST(rzi_at_lora_command, test_direct_join_after_toff)
{
	atomic_val_t before = atomic_get(&join_calls);

	set_join_credentials();
	send_command("AT+TTONE\r", "\r\nOK\r\n");
	send_command("AT+TOFF\r", "\r\nOK\r\n");
	zassert_equal(atomic_get(&join_calls), before);
	send_command("AT+JOIN\r", "+EVT:JOINED");
	zassert_equal(atomic_get(&join_calls), before + 1);
	send_command("AT+JOIN=0\r", "\r\nOK\r\n");
}

ZTEST(rzi_at_lora_command, test_p2p_between_uplinks_preserves_join)
{
	atomic_val_t before = atomic_get(&join_calls);

	send_command("AT+NWM=1\r", "\r\nOK\r\n");
	send_command("AT+PSEND=CC\r", "TXP2P DONE");
	zassert_equal(atomic_get(&join_calls), before);
	set_join_credentials();
	send_command("AT+JOIN\r", "+EVT:JOINED");
	send_command("AT+SEND=10:AA\r", "+EVT:TX_DONE");
	send_command("AT+PSEND=BEEF\r", "+EVT:TXP2P DONE");
	send_command("AT+PRECV=500\r", "RXP2P:-80:-7:BEEF");
	send_command("AT+NJS=?\r", "AT+NJS=1");
	send_command("AT+SEND=10:BB\r", "+EVT:TX_DONE");
	zassert_equal(atomic_get(&join_calls), before + 1);
	send_command("AT+JOIN=0\r", "\r\nOK\r\n");
}

ZTEST(rzi_at_lora_command, test_default_mode_stops_old_rx_and_allows_p2p)
{
	send_command("AT+PRECV=65535\r", "\r\nOK\r\n");
	send_command("AT+NWM=1\r", "\r\nOK\r\n");
	send_command("AT+PRECV=?\r", "AT+PRECV=0\r\nOK");
	send_command("AT+PSEND=AABB\r", "TXP2P DONE");
	zassert_equal(active_modulation, RZI_LORA_MOD_LORA);
	send_command("AT+PRECV=65535\r", "RXP2P:-80:-7:AABB");
	send_command("AT+NWM=1\r", "\r\nOK\r\n");
	/* Read back the preference before sampling RX. A prior event can precede OK. */
	send_command("AT+NWM=?\r", "AT+NWM=1\r\nOK\r\n");
	zassert_true(rzi_lora_receive_active());
	send_command("AT+NWM=0\r", "\r\nOK\r\n");
	assert_lora_restored();
	zassert_false(rzi_lora_receive_active());
}
#endif

#if defined(CONFIG_RZI_AT_NVM)
ZTEST(rzi_at_lora_command, test_nwm_record_round_trip)
{
	assert_saved_mode(0U);
	send_command("AT+NWM=2\r", "\r\nOK\r\n");
	assert_saved_mode(2U);
	send_command("AT+NWM=1\r", "\r\nOK\r\n");
	assert_saved_mode(1U);
}

ZTEST(rzi_at_lora_command, test_nwm_rejects_invalid_record)
{
	seed_mode(1U, 3U);
	zassert_equal(rzi_at_network_mode_extension.init(), -RZI_ERR_INVALID);
	seed_mode(2U, 2U);
	zassert_equal(rzi_at_network_mode_extension.init(), -RZI_ERR_INVALID);
	assert_lora_restored();
	seed_mode(1U, 0U);
}

ZTEST(rzi_at_lora_command, test_factory_reset_sets_default_network_mode)
{
	zassert_ok(rzi_at_registry_factory_reset());
	assert_saved_mode(1U);
	/* The production reset flow reboots; restore the fixture for later tests. */
	seed_mode(1U, 0U);
}

ZTEST(rzi_at_lora_command, test_factory_reset_reports_mode_write_failure)
{
	atomic_set(&write_error, -RZI_ERR_IO);
	zassert_equal(rzi_at_registry_factory_reset(), -RZI_ERR_IO);
	assert_saved_mode(0U);
	assert_lora_restored();
}

ZTEST(rzi_at_lora_command, test_write_failure_restores_radio_and_saved_mode)
{
	atomic_set(&write_error, -RZI_ERR_IO);
	send_command("AT+NWM=2\r", "\r\nAT_ERROR\r\n");
	assert_lora_restored();
	assert_saved_mode(0U);
}
#endif

ZTEST_SUITE(rzi_at_lora_command, NULL, setup, prepare_lora, NULL, NULL);
