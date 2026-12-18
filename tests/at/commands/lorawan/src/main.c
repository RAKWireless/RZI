/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/ztest.h>

#include <rzi/init.h>
#include <rzi/at/at.h>
#include <rzi/lorawan/lorawan.h>
#include <rzi/lorawan/multicast.h>
#if defined(CONFIG_RZI_STORAGE)
#include <rzi/storage/storage.h>
#endif

#include "backend/lorawan_backend.h"
#include "lorawan_service.h"
#include "../../../../../src/at/commands/lorawan/at_lorawan_priv.h"

#if defined(CONFIG_RZI_AT_DEBUG_LOG)
#include <zephyr/logging/log.h>
#include <zephyr/logging/log_backend.h>
#include "../../../../../src/at/at_priv.h"
#include <zephyr/logging/log_ctrl.h>
#include <rzi/version.h>

LOG_MODULE_REGISTER(at_log_test, LOG_LEVEL_INF);
static bool probe_tx;
static atomic_t inside_write;
static atomic_t overlapping_writes;
static K_SEM_DEFINE(log_writing, 0, 1);
#endif

#if defined(CONFIG_RZI_AT_NVM)
static bool fail_storage_write;
int __real_rzi_storage_write(const char *ns, const char *key, const void *value, size_t size);

int __wrap_rzi_storage_write(const char *ns, const char *key, const void *value, size_t size)
{
	return fail_storage_write ? -RZI_ERR_IO : __real_rzi_storage_write(ns, key, value, size);
}
#endif

K_SEM_DEFINE(output_ready, 0, 16);
K_MUTEX_DEFINE(output_lock);
K_SEM_DEFINE(failure_output_entered, 0, 1);
K_SEM_DEFINE(failure_output_release, 0, 1);
K_SEM_DEFINE(class_entered, 0, 1);
K_SEM_DEFINE(class_release, 0, 1);

static int init_error;
static unsigned int init_calls;
static atomic_t block_failure_output;
static atomic_t block_class;
static atomic_t class_error;
static atomic_t class_calls;
static atomic_t join_calls;

static char output[2048];
static size_t output_size;
static rzi_lorawan_event_sink_t fake_sink;
static atomic_t fake_joined;
static atomic_t defer_join_completion;
static atomic_t fake_join_attempt_failures;
static struct rzi_lorawan_join_config received_join_config;
static uint8_t received_port;
static uint8_t received_payload[8];
static size_t received_size;
static enum rzi_lorawan_message_type received_message_type;

static int io_write(const uint8_t *data, size_t size, void *user_data)
{
	static const char join_failed[] = "\r\n+EVT:JOIN_FAILED_RX_TIMEOUT\r\n";

	ARG_UNUSED(user_data);
#if defined(CONFIG_RZI_AT_DEBUG_LOG)
	if (probe_tx) {
		if (atomic_inc(&inside_write) != 0) {
			atomic_inc(&overlapping_writes);
		}
		if (size >= 7 && memcmp(data, "\r\n#LOG ", 7) == 0) {
			k_sem_give(&log_writing);
		}
		k_msleep(10);
		atomic_dec(&inside_write);
	}
#endif

	if (size == sizeof(join_failed) - 1 && memcmp(data, join_failed, size) == 0 &&
	    atomic_cas(&block_failure_output, 1, 0)) {
		k_sem_give(&failure_output_entered);
		zassert_ok(k_sem_take(&failure_output_release, K_SECONDS(2)));
	}
	k_mutex_lock(&output_lock, K_FOREVER);
	if (output_size + size >= sizeof(output)) {
		k_mutex_unlock(&output_lock);
		return -RZI_ERR_OVERFLOW;
	}
	memcpy(output + output_size, data, size);
	output_size += size;
	output[output_size] = '\0';
	k_mutex_unlock(&output_lock);
	k_sem_give(&output_ready);
	return 0;
}

static void send_command_until(const char *command, const char *expected);

static int fake_set_region(enum rzi_lorawan_region region)
{
	ARG_UNUSED(region);
	return 0;
}

static int fake_init(enum rzi_lorawan_region region, rzi_lorawan_event_sink_t event_sink)
{
	zassert_equal(region, RZI_LORAWAN_REGION_EU_868);
	init_calls++;
	if (init_error != 0) {
		/* The AT command arrives while the application is still in init(). */
		send_command_until("AT+JOIN\r", "\r\nAT_ERROR\r\n");
		return init_error;
	}
	fake_sink = event_sink;
	return 0;
}

static void complete_join(void)
{
	const struct rzi_lorawan_backend_event event = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_JOINED,
	};

	atomic_set(&fake_joined, 1);
	fake_sink(&event);
}

static struct rzi_lorawan_join_otaa applied_otaa;
static unsigned int otaa_calls;

static int fake_set_otaa(const struct rzi_lorawan_join_otaa *otaa, uint8_t fields)
{
	if (fields & RZI_OTAA_DEV_EUI) {
		memcpy(applied_otaa.dev_eui, otaa->dev_eui, sizeof(applied_otaa.dev_eui));
	}
	if (fields & RZI_OTAA_JOIN_EUI) {
		memcpy(applied_otaa.join_eui, otaa->join_eui, sizeof(applied_otaa.join_eui));
	}
	if (fields & RZI_OTAA_NETWORK_KEY) {
		memcpy(applied_otaa.network_key, otaa->network_key,
		       sizeof(applied_otaa.network_key));
	}
	if (fields & RZI_OTAA_APPLICATION_KEY) {
		memcpy(applied_otaa.application_key, otaa->application_key,
		       sizeof(applied_otaa.application_key));
	}
	otaa_calls++;
	return 0;
}

static bool override_eui_reads;

static int fake_get_dev_eui(uint8_t eui[8])
{
	memcpy(eui, applied_otaa.dev_eui, 8);
	if (override_eui_reads) {
		eui[0] = 0x99;
	}
	return 0;
}

static int fake_get_join_eui(uint8_t eui[8])
{
	memcpy(eui, applied_otaa.join_eui, 8);
	if (override_eui_reads) {
		eui[0] = 0x88;
	}
	return 0;
}

static bool fake_public_network;

static int fake_get_public_network(bool *value)
{
	*value = fake_public_network;
	return 0;
}

static int fake_set_public_network(bool value)
{
	fake_public_network = value;
	return 0;
}

static bool fake_lbt;

static int fake_get_lbt(bool *value)
{
	*value = fake_lbt;
	return 0;
}

static int fake_set_lbt(bool value)
{
	fake_lbt = value;
	return 0;
}

static int16_t fake_lbt_rssi;

static int fake_get_lbt_rssi(int16_t *value)
{
	*value = fake_lbt_rssi;
	return 0;
}

static int fake_set_lbt_rssi(int16_t value)
{
	fake_lbt_rssi = value;
	return 0;
}

static uint32_t fake_lbt_scan_time;

static int fake_get_lbt_scan_time(uint32_t *value)
{
	*value = fake_lbt_scan_time;
	return 0;
}

static int fake_set_lbt_scan_time(uint32_t value)
{
	fake_lbt_scan_time = value;
	return 0;
}

static int fake_get_tx_power(uint8_t *value)
{
	*value = (uint8_t)-2;
	return 0;
}

static int fake_get_rx_delay(bool join, bool second, uint32_t *delay_ms)
{
	*delay_ms = (join ? 5000 : 1000) + (second ? 1000 : 0);
	return 0;
}

static int fake_get_dr(enum rzi_lorawan_data_rate *data_rate)
{
	*data_rate = RZI_LORAWAN_DR_3;
	return 0;
}

static int fake_get_frequency(uint32_t *frequency_hz)
{
	*frequency_hz = 869525000;
	return 0;
}

static const struct rzi_lorawan_network_ops fake_network_ops = {
	.get_rx2_data_rate = fake_get_dr,
	.get_rx2_frequency = fake_get_frequency,
	.get_tx_power = fake_get_tx_power,
	.get_rx_delay = fake_get_rx_delay,
	.get_public_network = fake_get_public_network,
	.set_public_network = fake_set_public_network,
	.get_lbt = fake_get_lbt,
	.set_lbt = fake_set_lbt,
	.get_lbt_rssi = fake_get_lbt_rssi,
	.set_lbt_rssi = fake_set_lbt_rssi,
	.get_lbt_scan_time = fake_get_lbt_scan_time,
	.set_lbt_scan_time = fake_set_lbt_scan_time,
};

static int fake_clear_credentials(void)
{
	const struct rzi_lorawan_join_otaa empty = {0};

	return fake_set_otaa(&empty, RZI_OTAA_ALL);
}

static int fake_join(const struct rzi_lorawan_join_config *config)
{
	const struct rzi_lorawan_backend_event attempt_failed = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_JOINFAIL,
	};
	atomic_val_t failures = atomic_set(&fake_join_attempt_failures, 0);

	atomic_inc(&join_calls);
	received_join_config = *config;
	for (atomic_val_t i = 0; i < failures; i++) {
		fake_sink(&attempt_failed);
	}
	if (!atomic_cas(&defer_join_completion, 1, 0)) {
		complete_join();
	}
	return 0;
}

static atomic_t attempt_running;

static int fake_leave(void)
{
	if (atomic_get(&attempt_running)) {
		return -RZI_ERR_BUSY;
	}
	atomic_clear(&fake_joined);
	return 0;
}

static enum rzi_lorawan_event_txdone_status tx_status = RZI_LORAWAN_EVENT_TXDONE_CONFIRMED;

static int fake_send(uint8_t port, const uint8_t *data, size_t size,
		     enum rzi_lorawan_message_type type)
{
	const struct rzi_lorawan_backend_event event = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_TXDONE,
		.payload.notification.event.txdone.message_type = type,
		.payload.notification.event.txdone.status = tx_status,
	};

	received_port = port;
	received_size = size;
	received_message_type = type;
	memcpy(received_payload, data, size);
	fake_sink(&event);
	return 0;
}

static int fake_set_class(enum rzi_lorawan_class device_class)
{
	atomic_inc(&class_calls);
	if (!atomic_get(&fake_joined)) {
		return -RZI_ERR_NOT_JOINED;
	}
	if (device_class == RZI_LORAWAN_CLASS_C && atomic_cas(&block_class, 1, 0)) {
		k_sem_give(&class_entered);
		zassert_ok(k_sem_take(&class_release, K_SECONDS(2)));
	}
	return (int)atomic_get(&class_error);
}

static int fake_is_joined(bool *joined)
{
	*joined = atomic_get(&fake_joined) != 0;
	return 0;
}

static int fake_get_downlink(struct rzi_lorawan_downlink *frame, uint8_t *data, uint8_t *remaining)
{
	data[0] = 0xab;
	data[1] = 0xcd;
	*frame = (struct rzi_lorawan_downlink){
		.port = 3,
		.size = 2,
		.rssi_dbm = -70,
		.snr_db = 8,
		.data = data,
	};
	*remaining = 0;
	return 0;
}

static int fake_is_busy(bool *busy)
{
	*busy = false;
	return 0;
}

/* The test exercises class selection, not the Class B management commands. */
static int fake_get_beacon_time(uint32_t *gps_time)
{
	*gps_time = 1280;
	return 0;
}

static int fake_get_beacon_gateway(struct rzi_lorawan_beacon_gateway *gateway)
{
	*gateway = (struct rzi_lorawan_beacon_gateway){.net_id = 7, .gateway_id = 42};
	return 0;
}

static const struct rzi_lorawan_class_b_ops fake_class_b_ops = {
	.get_beacon_time = fake_get_beacon_time,
	.get_beacon_gateway = fake_get_beacon_gateway,
	.get_beacon_data_rate = fake_get_dr,
	.get_beacon_frequency = fake_get_frequency,
};

static unsigned int multicast_adds;
static uint32_t multicast_frequency;
static enum rzi_lorawan_data_rate multicast_dr;
static uint16_t multicast_periodicity;

static int fake_multicast_add(const struct rzi_lorawan_multicast_session *session)
{
	zassert_equal(session->dev_addr, 0x01020304U);
	zassert_equal(session->network_session_key[0], 0x00);
	zassert_equal(session->network_session_key[15], 0xff);
	zassert_equal(session->application_session_key[0], 0xff);
	zassert_equal(session->application_session_key[15], 0x00);
	multicast_adds++;
	multicast_frequency = session->frequency_hz;
	multicast_dr = session->data_rate;
	multicast_periodicity = session->periodicity;
	return 0;
}

static unsigned int multicast_lists;
static bool multicast_empty;
static int multicast_list_error;

static int fake_multicast_list(struct rzi_lorawan_multicast_info *sessions, size_t capacity,
			       size_t *count)
{
	multicast_lists++;
	if (multicast_list_error != 0) {
		return multicast_list_error;
	}
	zassert_equal(capacity, RZI_LORAWAN_MAX_MULTICAST_SESSIONS);
	*count = multicast_empty ? 0 : 2;
	for (size_t i = 0; i < *count; ++i) {
		sessions[i] = (struct rzi_lorawan_multicast_info){
			.group_id = i == 0 ? 1 : 3,
			.device_class = RZI_LORAWAN_CLASS_B,
			.dev_addr = i == 0 ? 0x01020304 : 0xABCDEF12,
			.frequency_hz = 869525000,
			.data_rate = RZI_LORAWAN_DR_3,
			.periodicity = i == 0 ? 7 : 0,
			.state = i == 0 ? RZI_LORAWAN_MULTICAST_WAITING_BEACON
					: RZI_LORAWAN_MULTICAST_RUNNING,
		};
	}
	return 0;
}

static const struct rzi_lorawan_multicast_ops fake_multicast_ops = {
	.add = fake_multicast_add,
	.list = fake_multicast_list,
};

static const struct rzi_lorawan_credentials_ops fake_credentials_ops = {
	.get_dev_eui = fake_get_dev_eui,
	.get_join_eui = fake_get_join_eui,
	.set_otaa_credentials = fake_set_otaa,
	.clear_credentials = fake_clear_credentials,
};

const struct rzi_lorawan_backend_api rzi_lorawan_backend = {
	.capabilities =
		RZI_LORAWAN_CAP_CLASS_B | RZI_LORAWAN_CAP_CLASS_C | RZI_LORAWAN_CAP_MULTICAST,
	.base.init = fake_init,
	.base.set_region = fake_set_region,
	.base.join = fake_join,
	.base.leave = fake_leave,
	.base.send = fake_send,
	.base.get_downlink = fake_get_downlink,
	.base.set_class = fake_set_class,
	.base.is_joined = fake_is_joined,
	.base.is_busy = fake_is_busy,
	.credentials = &fake_credentials_ops,
	.network = &fake_network_ops,
	.class_b = &fake_class_b_ops,
	.multicast = &fake_multicast_ops,
};

static void reset_output(void)
{
	k_mutex_lock(&output_lock, K_FOREVER);
	output_size = 0;
	output[0] = '\0';
	k_mutex_unlock(&output_lock);
	k_sem_reset(&output_ready);
}

static void wait_for_output(const char *expected)
{
	int64_t deadline = k_uptime_get() + 1000;
	for (;;) {
		bool found;
		int64_t remaining = deadline - k_uptime_get();

		zassert_true(remaining > 0);
		zassert_ok(k_sem_take(&output_ready, K_MSEC(remaining)), "expected %s, got %s",
			   expected, output);
		k_mutex_lock(&output_lock, K_FOREVER);
		found = strstr(output, expected) != NULL;
		k_mutex_unlock(&output_lock);
		if (found) {
			return;
		}
	}
}

static void send_command_until(const char *command, const char *expected)
{
	reset_output();
	zassert_ok(rzi_at_receive((const uint8_t *)command, strlen(command)));
	wait_for_output(expected);
}

static void check_join_during_service_setup(void)
{
	send_command_until("AT+JOIN\r", "\r\nAT_ERROR\r\n");
}

RZI_LORAWAN_SERVICE_DEFINE(join_setup_service) = {
	.on_initialized = check_join_during_service_setup,
};

static void *setup(void)
{
	static const struct rzi_at_io io = {
		.write = io_write,
	};

	zassert_ok(rzi_at_init(&io, NULL, 0));
	init_error = -RZI_ERR_TIMEOUT;
	zassert_equal(rzi_init(), -RZI_ERR_TIMEOUT);
	zassert_equal(init_calls, 1);
#if defined(CONFIG_RZI_STORAGE)
	/* This backend lacks CSMA. A firmware downgrade must leave both keys intact. */
	const uint8_t params[] = {3, 1, 5};
	uint8_t stored[3];
	uint8_t enabled = 1;

	zassert_ok(rzi_storage_write("lorawan", "csmap", params, sizeof(params)));
	zassert_ok(rzi_storage_write("lorawan", "csma", &enabled, sizeof(enabled)));
#endif
	init_error = 0;
	zassert_ok(rzi_init());
	zassert_equal(init_calls, 2);
#if defined(CONFIG_RZI_STORAGE)
	zassert_equal(rzi_lorawan_set_csma(false), -RZI_ERR_NOT_SUPPORTED);
	zassert_ok(rzi_storage_read("lorawan", "csmap", stored, sizeof(stored)));
	zassert_mem_equal(stored, params, sizeof(params));
	zassert_ok(rzi_storage_read("lorawan", "csma", &enabled, sizeof(enabled)));
	zassert_equal(enabled, 1);
#endif
	return NULL;
}

#if defined(CONFIG_RZI_AT_DEBUG_LOG)
ZTEST(rzi_at_lorawan_command, test_debug_filters_and_lock)
{
	const struct log_backend *backend = log_backend_get_by_name("at_debug_backend");
	int included_id = log_source_id_get("at_log_test");

	zassert_not_null(backend);
	zassert_true(included_id >= 0);
	send_command_until("AT+DEBUG=1\r", "\r\nOK\r\n");
	for (uint32_t i = 0; i < log_src_cnt_get(0); ++i) {
		zassert_equal(log_filter_get(backend, 0, i, true),
			      i == (uint32_t)included_id ? LOG_LEVEL_INF : LOG_LEVEL_NONE);
	}
	reset_output();
	log_backend_dropped(backend, 3);
	LOG_INF("after reported drops");
	log_flush();
	zassert_not_null(strstr(output, "3 messages dropped"));
	send_command_until("AT+PWORD=secret\r", "\r\nOK\r\n");
	send_command_until("AT+LOCK\r", "\r\nOK\r\n");
	send_command_until("AT+DEBUG=0\r", "\r\nAT_ERROR\r\n");
	send_command_until("AT+DEBUG=?\r", "\r\nAT_ERROR\r\n");
	send_command_until("AT+PWORD=secret\r", "\r\nOK\r\n");
	send_command_until("AT+DEBUG=?\r", "AT+DEBUG=1\r\nOK\r\n");
	send_command_until("AT+DEBUG=0\r", "\r\nOK\r\n");
}

ZTEST(rzi_at_lorawan_command, test_z_debug_factory_cleanup)
{
	uint8_t value;

	send_command_until("AT+DEBUG=1\r", "\r\nOK\r\n");
	zassert_ok(rzi_at_registry_factory_reset());
	zassert_equal(rzi_storage_read("rzi", "debug", &value, sizeof(value)), -RZI_ERR_NOT_FOUND);
}

ZTEST(rzi_at_lorawan_command, test_debug_persistent_boot)
{
	uint8_t stored = 0U;
	int rc = rzi_storage_read("rzi", "debug", &stored, sizeof(stored));
	bool was_on = rc == 0 && stored == 1U;

	zassert_true(rc == 0 || rc == -RZI_ERR_NOT_FOUND);
	send_command_until("AT+DEBUG=?\r",
			   was_on ? "AT+DEBUG=1\r\nOK\r\n" : "AT+DEBUG=0\r\nOK\r\n");
	TC_PRINT("DEBUG boot=%u stored=%d\n", was_on ? 1U : 0U, rc);
	send_command_until(was_on ? "AT+DEBUG=0\r" : "AT+DEBUG=1\r", "\r\nOK\r\n");
	zassert_ok(rzi_storage_read("rzi", "debug", &stored, sizeof(stored)));
	zassert_equal(stored, was_on ? 0U : 1U);
}

ZTEST(rzi_at_lorawan_command, test_debug_commands_and_io)
{
	char long_text[181];

	memset(long_text, '0', sizeof(long_text) - 1);
	long_text[sizeof(long_text) - 1] = '\0';
	send_command_until("AT+DEBUG\r", "\r\nOK\r\n");
	zassert_str_equal(output, "\r\nAT+DEBUG=RZI_" RZI_VERSION_STRING "_" CONFIG_BOARD
				  " locked=0 echo=0\r\nOK\r\n");
	send_command_until("AT+DEBUG?\r", "=0/1");
	send_command_until("AT+DEBUG=2\r", "AT_PARAM_ERROR");
	send_command_until("AT+DEBUG=00\r", "AT_PARAM_ERROR");
	send_command_until("AT+DEBUG=0\r", "\r\nOK\r\n");
	fail_storage_write = true;
	send_command_until("AT+DEBUG=0\r", "\r\nOK\r\n");
	send_command_until("AT+DEBUG=1\r", "\r\nAT_ERROR\r\n");
	fail_storage_write = false;
	send_command_until("AT+DEBUG=?\r", "AT+DEBUG=0\r\nOK\r\n");
	LOG_ERR("hidden off");
	log_flush();
	zassert_is_null(strstr(output, "#LOG"));

	send_command_until("AT+DEBUG=1\r", "\r\nOK\r\n");
	reset_output();
	LOG_INF("%s", long_text);
	LOG_HEXDUMP_INF(long_text, 32, "sample bytes");
	log_flush();
	zassert_not_null(strstr(output, "\r\n#LOG "));
	zassert_not_null(strstr(output, "...\r\n"));
	zassert_not_null(strstr(output, "sample bytes"));
	for (const char *p = output; *p != '\0';) {
		zassert_true(strncmp(p, "\r\n#LOG ", 7) == 0);
		p = strstr(p + 7, "\r\n");
		zassert_not_null(p);
		p += 2;
	}
	reset_output();
	probe_tx = true;
	LOG_INF("in flight");
	log_thread_trigger();
	zassert_ok(k_sem_take(&log_writing, K_SECONDS(1)));
	zassert_ok(rzi_at_receive((const uint8_t *)"AT+DEBUG=?\r", 11));
	zassert_ok(rzi_at_publish_event("JOINED"));
	while (strstr(output, "AT+DEBUG=1\r\nOK\r\n") == NULL) {
		zassert_ok(k_sem_take(&output_ready, K_SECONDS(1)));
	}
	probe_tx = false;
	zassert_equal(atomic_get(&overlapping_writes), 0);
	zassert_not_null(strstr(output, "in flight\r\n"));
	zassert_not_null(strstr(output, "\r\n+EVT:JOINED\r\n"));

	LOG_INF("queued before off");
	send_command_until("AT+DEBUG=0\r", "\r\nOK\r\n");
	send_command_until("AT+DEBUG=1\r", "\r\nOK\r\n");
	LOG_INF("freshly enabled");
	log_flush();
	zassert_not_null(strstr(output, "freshly enabled"));
	zassert_is_null(strstr(output, "queued before off"));
	send_command_until("AT+DEBUG=0\r", "\r\nOK\r\n");
	zassert_ok(rzi_at_publish_event("JOINED"));
	zassert_not_null(strstr(output, "\r\n+EVT:JOINED\r\n"));
}
#endif

ZTEST(rzi_at_lorawan_command, test_api_and_at_share_configuration)
{
	bool confirmed;
	uint8_t retries;
	uint32_t net_id;

	zassert_ok(rzi_lorawan_set_confirmed(true));
	send_command_until("AT+CFM=?\r", "AT+CFM=1");
	send_command_until("AT+CFM=0\r", "\r\nOK\r\n");
	zassert_ok(rzi_lorawan_get_confirmed(&confirmed));
	zassert_false(confirmed);
	zassert_ok(rzi_lorawan_set_retries(4));
	send_command_until("AT+RETY=?\r", "AT+RETY=4");
	send_command_until("AT+RETY=2\r", "\r\nOK\r\n");
	zassert_ok(rzi_lorawan_get_retries(&retries));
	zassert_equal(retries, 2);
	zassert_ok(rzi_lorawan_set_net_id(0x123456));
	send_command_until("AT+NETID=?\r", "AT+NETID=123456");
	send_command_until("AT+NETID=654321\r", "\r\nOK\r\n");
	zassert_ok(rzi_lorawan_get_net_id(&net_id));
	zassert_equal(net_id, 0x654321);
	send_command_until("AT+TXP=?\r", "AT+TXP=-2");
	send_command_until("AT+RX1DL=?\r", "AT+RX1DL=1");
	send_command_until("AT+RX2DL=?\r", "AT+RX2DL=2");
	send_command_until("AT+JN1DL=?\r", "AT+JN1DL=5");
	send_command_until("AT+JN2DL=?\r", "AT+JN2DL=6");
	send_command_until("AT+RX2DR=?\r", "AT+RX2DR=3");
	send_command_until("AT+RX2FQ=?\r", "AT+RX2FQ=869525000");
	send_command_until("AT+BFREQ=?\r", "BCON: 3, 869.525");
	send_command_until("AT+BTIME=?\r", "BTIME: 1280");
	send_command_until("AT+BGW=?\r", "BGW: 0, 7, 42, 0, 0");
	send_command_until("AT+TXP=3\r", "AT_ERROR");
	send_command_until("AT+RX2DL=3\r", "AT_ERROR");

	bool enabled;
	int16_t rssi;
	uint32_t scan;

	zassert_ok(rzi_lorawan_set_public_network(false));
	send_command_until("AT+PNM=?\r", "AT+PNM=0");
	send_command_until("AT+PNM=1\r", "\r\nOK\r\n");
	zassert_ok(rzi_lorawan_get_public_network(&enabled));
	zassert_true(enabled);
	send_command_until("AT+LBTRSSI=-95\r", "\r\nOK\r\n");
	send_command_until("AT+LBTSCANTIME=11\r", "\r\nOK\r\n");
	send_command_until("AT+LBT=1\r", "\r\nOK\r\n");
	send_command_until("AT+LBTRSSI=-32769\r", "AT_PARAM_ERROR");
	send_command_until("AT+LBTRSSI=32768\r", "AT_PARAM_ERROR");
	send_command_until("AT+LBTSCANTIME=0\r", "AT_PARAM_ERROR");
#if defined(CONFIG_RZI_AT_NVM)
	fail_storage_write = true;
	send_command_until("AT+LBTRSSI=-75\r", "AT_ERROR");
	send_command_until("AT+PNM=0\r", "AT_ERROR");
	fail_storage_write = false;
	send_command_until("AT+PNM=?\r", "AT+PNM=1");
#endif
	zassert_ok(rzi_lorawan_get_lbt(&enabled));
	zassert_true(enabled);
	zassert_ok(rzi_lorawan_get_lbt_rssi(&rssi));
	zassert_equal(rssi, -95);
	zassert_ok(rzi_lorawan_get_lbt_scan_time(&scan));
	zassert_equal(scan, 11);
	zassert_ok(rzi_lorawan_set_lbt(false));
	send_command_until("AT+LBT=?\r", "AT+LBT=0");
	send_command_until("AT+LBTRSSI=?\r", "AT+LBTRSSI=-95");
	send_command_until("AT+LBTSCANTIME=?\r", "AT+LBTSCANTIME=11");
	zassert_ok(rzi_lorawan_set_region(RZI_LORAWAN_REGION_US_915));
	send_command_until("AT+BAND=?\r", "AT+BAND=5");
	send_command_until("AT+BAND=4\r", "\r\nOK\r\n");
}

#if defined(CONFIG_RZI_AT_NVM)
ZTEST(rzi_at_lorawan_command, test_at_owned_settings_keep_old_value_on_save_error)
{
	send_command_until("AT+ALIAS=old_name\r", "\r\nOK\r\n");
	send_command_until("AT+PWORD=oldpass\r", "\r\nOK\r\n");
	fail_storage_write = true;
	send_command_until("AT+ALIAS=new_name\r", "AT_ERROR");
	send_command_until("AT+PWORD=newpass\r", "AT_ERROR");
	fail_storage_write = false;
	send_command_until("AT+ALIAS=?\r", "AT+ALIAS=old_name");
	send_command_until("AT+PWORD=?\r", "AT+PWORD=oldpass");
}
#endif

#define ADDMULC_ARGS(cls, freq, dr, period)                                                        \
	"AT+ADDMULC=" cls ":01020304:00112233445566778899AABBCCDDEEFF:"                            \
	"FFEEDDCCBBAA99887766554433221100:" freq ":" dr ":" period "\r"
#define ADDMULC(cls, period) ADDMULC_ARGS(cls, "869525000", "3", period)

ZTEST(rzi_at_lorawan_command, test_multicast_list_uses_one_snapshot)
{
	multicast_lists = 0;
	send_command_until("AT+LSTMULC=?\r", "\r\nMC1:B:01020304:869525000:3:7\r\n"
					     "MC2:B:ABCDEF12:869525000:3:0\r\nOK\r\n");
	zassert_equal(multicast_lists, 1);
	multicast_empty = true;
	send_command_until("AT+LSTMULC\r", "\r\n\r\nOK\r\n");
	multicast_empty = false;
	zassert_equal(multicast_lists, 2);
	multicast_list_error = -RZI_ERR_BUSY;
	send_command_until("AT+LSTMULC=?\r", "AT_BUSY_ERROR");
	multicast_list_error = 0;
	zassert_equal(multicast_lists, 3);
}

ZTEST(rzi_at_lorawan_command, test_multicast_field_boundaries)
{
	multicast_adds = 0;
	send_command_until(ADDMULC("BB", "7"), "AT_PARAM_ERROR");
	send_command_until("AT+ADDMULC=B:01020304:\r", "AT_PARAM_ERROR");
	send_command_until("AT+ADDMULC=B:01020304:00112233445566778899AABBCCDDEEF:"
			   "FFEEDDCCBBAA99887766554433221100:869525000:3:7\r",
			   "AT_PARAM_ERROR");
	send_command_until("AT+ADDMULC=C:01020304:00112233445566778899AABBCCDDEEFF:"
			   "FFEEDDCCBBAA99887766554433221100F:869525000:3:0\r",
			   "AT_PARAM_ERROR");
	send_command_until(ADDMULC_ARGS("B", "00869525000", "3", "7"), "AT_PARAM_ERROR");
	send_command_until(ADDMULC_ARGS("B", "869525000", "00000000003", "7"), "AT_PARAM_ERROR");
	send_command_until(ADDMULC("C", ""), "AT_PARAM_ERROR");
	send_command_until(ADDMULC("C", "00000000000"), "AT_PARAM_ERROR");
	zassert_equal(multicast_adds, 0);
}

ZTEST(rzi_at_lorawan_command, test_multicast_invalid_frequency_and_dr)
{
	multicast_adds = 0;
	/* Truncating to 32 bits would turn these fields into 869525000 and DR3. */
	send_command_until(ADDMULC_ARGS("B", "5164492296", "3", "7"), "AT_PARAM_ERROR");
	send_command_until(ADDMULC_ARGS("C", "869525000", "4294967299", "0"), "AT_PARAM_ERROR");
	send_command_until(ADDMULC_ARGS("C", "4294967296", "3", "0"), "AT_PARAM_ERROR");
	send_command_until(ADDMULC_ARGS("B", "18446744073709551616", "3", "7"), "AT_PARAM_ERROR");
	send_command_until(ADDMULC_ARGS("B", "0", "3", "7"), "AT_PARAM_ERROR");
	send_command_until(ADDMULC_ARGS("B", "-1", "3", "7"), "AT_PARAM_ERROR");
	send_command_until(ADDMULC_ARGS("B", "+869525000", "3", "7"), "AT_PARAM_ERROR");
	send_command_until(ADDMULC_ARGS("B", "869525000", "16", "7"), "AT_PARAM_ERROR");
	send_command_until(ADDMULC_ARGS("B", "869525000", "-1", "7"), "AT_PARAM_ERROR");
	send_command_until(ADDMULC_ARGS("B", "869525000", " 3", "7"), "AT_PARAM_ERROR");
	send_command_until(ADDMULC_ARGS("B", "869525000", "", "7"), "AT_PARAM_ERROR");
	send_command_until(ADDMULC_ARGS("B", "869525000", "3x", "7"), "AT_PARAM_ERROR");
	zassert_equal(multicast_adds, 0);
}

ZTEST(rzi_at_lorawan_command, test_multicast_numeric_boundaries)
{
	/* The native backend has no band strap. Exercise the AT field limits only. */
	multicast_adds = 0;
	send_command_until(ADDMULC_ARGS("B", "4294967295", "15", "7"), "\r\nOK\r\n");
	zassert_equal(multicast_frequency, UINT32_MAX);
	zassert_equal(multicast_dr, RZI_LORAWAN_DR_15);
	zassert_equal(multicast_periodicity, 7);
	send_command_until(ADDMULC_ARGS("C", "869525000", "0", "9999999999"), "\r\nOK\r\n");
	zassert_equal(multicast_frequency, 869525000U);
	zassert_equal(multicast_dr, RZI_LORAWAN_DR_0);
	zassert_equal(multicast_periodicity, 0);
	zassert_equal(multicast_adds, 2);
}

ZTEST(rzi_at_lorawan_command, test_multicast_periodicity)
{
	multicast_adds = 0;
	send_command_until(ADDMULC("B", "8"), "AT_PARAM_ERROR");
	send_command_until(ADDMULC("B", "65535"), "AT_PARAM_ERROR");
	send_command_until(ADDMULC("B", "65536"), "AT_PARAM_ERROR");
	send_command_until(ADDMULC("B", "4294967296"), "AT_PARAM_ERROR");
	send_command_until(ADDMULC("B", "-1"), "AT_PARAM_ERROR");
	send_command_until(ADDMULC("B", "7x"), "AT_PARAM_ERROR");
	send_command_until(ADDMULC("C", "7x"), "AT_PARAM_ERROR");
	send_command_until(ADDMULC("C", "7:0"), "AT_PARAM_ERROR");
	zassert_equal(multicast_adds, 0);
	send_command_until(ADDMULC("B", "7"), "\r\nOK\r\n");
	zassert_equal(multicast_periodicity, 7);
	send_command_until(ADDMULC("B", "0"), "\r\nOK\r\n");
	zassert_equal(multicast_periodicity, 0);
	send_command_until(ADDMULC("C", "65535"), "\r\nOK\r\n");
	zassert_equal(multicast_adds, 3);
}

ZTEST(rzi_at_lorawan_command, test_channel_commands)
{
	const uint16_t block2[RZI_LORAWAN_CHANNEL_MASK_WORDS] = {0xff00, 0, 0, 0, 0x0002};
	const uint16_t wide[RZI_LORAWAN_CHANNEL_MASK_WORDS] = {0, 0, 0, 0, 0x00ff};
	uint16_t mask[RZI_LORAWAN_CHANNEL_MASK_WORDS];

	send_command_until("AT+MASK=?\r", "AT_ERROR");
	send_command_until("AT+CHE=2\r", "AT_ERROR");
	send_command_until("AT+BAND=5\r", "\r\nOK\r\n");
	send_command_until("AT+MASK=?\r", "AT+MASK=01FF");
	send_command_until("AT+CHE=?\r", "AT+CHE=0\r");

	/* Both spellings must include channel 65, which the group readback cannot prove. */
	send_command_until("AT+CHE=2\r", "\r\nOK\r\n");
	zassert_ok(rzi_lorawan_get_channel_mask(mask, ARRAY_SIZE(mask)));
	zassert_mem_equal(mask, block2, sizeof(mask));
	send_command_until("AT+MASK=?\r", "AT+MASK=0002");
	send_command_until("AT+CHE=0\r", "\r\nOK\r\n");
	send_command_until("AT+MASK=0002\r", "\r\nOK\r\n");
	zassert_ok(rzi_lorawan_get_channel_mask(mask, ARRAY_SIZE(mask)));
	zassert_mem_equal(mask, block2, sizeof(mask));
	send_command_until("AT+CHE=?\r", "AT+CHE=2\r");
	send_command_until("AT+MASK=0200\r", "AT_PARAM_ERROR");
	send_command_until("AT+MASK=12\r", "AT_PARAM_ERROR");
	send_command_until("AT+CHE=9\r", "AT_PARAM_ERROR");
	send_command_until("AT+CHE=1:9\r", "AT_PARAM_ERROR");
	send_command_until("AT+CHE=10\r", "AT_PARAM_ERROR");
	send_command_until("AT+CHE=1:\r", "AT_PARAM_ERROR");
	send_command_until("AT+CHE=0:2\r", "AT_PARAM_ERROR");
#if defined(CONFIG_RZI_AT_NVM)
	fail_storage_write = true;
	send_command_until("AT+CHE=3\r", "AT_ERROR");
	fail_storage_write = false;
#endif
	zassert_ok(rzi_lorawan_get_channel_mask(mask, ARRAY_SIZE(mask)));
	zassert_mem_equal(mask, block2, sizeof(mask));

	/* MASK bit 8 remains independent of the eight CHE block numbers. */
	send_command_until("AT+MASK=0100\r", "\r\nOK\r\n");
	zassert_ok(rzi_lorawan_get_channel_mask(mask, ARRAY_SIZE(mask)));
	zassert_mem_equal(mask, wide, sizeof(mask));
	send_command_until("AT+CHE=?\r", "\r\nAT_ERROR\r\n");
	send_command_until("AT+MASK=?\r", "AT+MASK=0100");
	send_command_until("AT+MASK=0101\r", "\r\nOK\r\n");
	send_command_until("AT+CHE=?\r", "AT+CHE=1\r");
	send_command_until("AT+MASK=?\r", "AT+MASK=0101");
	send_command_until("AT+CHE=0\r", "\r\nOK\r\n");
	send_command_until("AT+MASK=?\r", "AT+MASK=01FF");
	send_command_until("AT+BAND=4\r", "\r\nOK\r\n");
}

ZTEST(rzi_at_lorawan_command, test_au915_channel_blocks)
{
	const uint16_t blocks[RZI_LORAWAN_CHANNEL_MASK_WORDS] = {0xffff, 0, 0, 0xff00, 0x0083};
	uint16_t mask[RZI_LORAWAN_CHANNEL_MASK_WORDS];

	send_command_until("AT+BAND=6\r", "\r\nOK\r\n");
	send_command_until("AT+CHE=1:2:8\r", "\r\nOK\r\n");
	zassert_ok(rzi_lorawan_get_channel_mask(mask, ARRAY_SIZE(mask)));
	zassert_mem_equal(mask, blocks, sizeof(mask));
	send_command_until("AT+MASK=?\r", "AT+MASK=0083");
	send_command_until("AT+MASK=0000\r", "\r\nOK\r\n");
	send_command_until("AT+MASK=0083\r", "\r\nOK\r\n");
	zassert_ok(rzi_lorawan_get_channel_mask(mask, ARRAY_SIZE(mask)));
	zassert_mem_equal(mask, blocks, sizeof(mask));
	send_command_until("AT+CHE=?\r", "AT+CHE=1:2:8\r");
	send_command_until("AT+CHE=1:2:3:4:5:6:7:8\r", "\r\nOK\r\n");
	send_command_until("AT+MASK=?\r", "AT+MASK=01FF");
	send_command_until("AT+CHE=?\r", "AT+CHE=0\r");
	send_command_until("AT+BAND=4\r", "\r\nOK\r\n");
}

ZTEST(rzi_at_lorawan_command, test_chs_unsupported_preserves_mask)
{
	const uint16_t expected[RZI_LORAWAN_CHANNEL_MASK_WORDS] = {0xff00, 0, 0, 0, 0x0002};
	uint16_t mask[RZI_LORAWAN_CHANNEL_MASK_WORDS];

	send_command_until("AT+CHS?\r", "AT+CHS: single channel mode (unsupported)");
	send_command_until("AT+BAND=5\r", "\r\nOK\r\n");
	send_command_until("AT+MASK=0002\r", "\r\nOK\r\n");
	zassert_equal(rzi_at_dispatch("CHS", RZI_AT_OP_READ, NULL), -RZI_ERR_NOT_SUPPORTED);
	zassert_equal(rzi_at_dispatch("CHS", RZI_AT_OP_WRITE, "904300000"), -RZI_ERR_NOT_SUPPORTED);
	send_command_until("AT+CHS=?\r", "\r\nAT_ERROR\r\n");
	send_command_until("AT+CHS=904300000\r", "\r\nAT_ERROR\r\n");
	send_command_until("AT+CHS=0\r", "\r\nAT_ERROR\r\n");
	zassert_ok(rzi_lorawan_get_channel_mask(mask, ARRAY_SIZE(mask)));
	zassert_mem_equal(mask, expected, sizeof(expected));
	send_command_until("AT+MASK=0000\r", "\r\nOK\r\n");
	send_command_until("AT+BAND=4\r", "\r\nOK\r\n");
}

ZTEST(rzi_at_lorawan_command, test_rui3_compatible_otaa_workflow)
{
	static const uint8_t expected_dev_eui[] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
	static const uint8_t expected_join_eui[] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};
	static const uint8_t expected_app_key[] = {
		0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
		0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff,
	};
	const char *failed;
	uint8_t gen_key[16];
	int gen_rc = rzi_lorawan_get_gen_app_key(gen_key, sizeof(gen_key));

	zassert_true(gen_rc == 0 || gen_rc == -RZI_ERR_NO_DATA);
	send_command_until("AT+NWM=?\r", "AT+NWM=1");
	send_command_until("AT+NWM=0\r", "AT_ERROR");
	send_command_until("AT+DEVEUI?\r", "AT+DEVEUI: get or set the device EUI (8 bytes in hex)");
	send_command_until("AT+DEVEUI\r", "AT_ERROR");
	send_command_until("AT+NJS\r", "AT_ERROR");
	send_command_until("AT+SEND=?\r", "AT_ERROR");
	send_command_until("AT+DEVEUI=1122334455667788\r", "\r\nOK\r\n");
	send_command_until("AT+DEVEUI=11223344556677GG\r", "AT_PARAM_ERROR");
	send_command_until("AT+DEVEUI=?\r", "AT+DEVEUI=1122334455667788");
	send_command_until("AT+APPEUI=0102030405060708\r", "\r\nOK\r\n");
	override_eui_reads = true;
	send_command_until("AT+DEVEUI=?\r", "AT+DEVEUI=9922334455667788");
	send_command_until("AT+APPEUI=?\r", "AT+APPEUI=8802030405060708");
	override_eui_reads = false;
	send_command_until("AT+APPKEY=00112233445566778899AABBCCDDEEFF\r", "\r\nOK\r\n");
	zassert_mem_equal(applied_otaa.network_key, expected_app_key, sizeof(expected_app_key));
	zassert_mem_equal(applied_otaa.application_key, gen_rc == 0 ? gen_key : expected_app_key,
			  sizeof(expected_app_key));
	send_command_until("AT+NWKKEY=?\r", "\r\nAT_ERROR\r\n");
	send_command_until("AT+NWKKEY=FFEEDDCCBBAA99887766554433221100\r", "\r\nAT_ERROR\r\n");
	send_command_until("AT+APPKEY=?\r", "AT+APPKEY=00112233445566778899AABBCCDDEEFF");
	zassert_mem_equal(applied_otaa.network_key, expected_app_key, sizeof(expected_app_key));
	send_command_until("AT+GENAPPKEY=00112233445566778899AABBCCDDEEAA\r", "\r\nOK\r\n");
	unsigned int before_join = otaa_calls;
	send_command_until("AT+JOIN=1:0:6:1\r", "AT_PARAM_ERROR");
	send_command_until("AT+JOIN=0:1:7:2\r", "\r\nOK\r\n");
	send_command_until("AT+JOIN=?\r", "AT+JOIN=1:0:8:0");
	send_command_until("AT+CLASS=C\r", "\r\nOK\r\n");
	send_command_until("AT+CLASS=?\r", "AT+CLASS=C");

	zassert_ok(rzi_init());
	zassert_equal(atomic_get(&join_calls), 0);
	send_command_until("AT+CLASS=?\r", "AT+CLASS=C");
	atomic_set(&defer_join_completion, 1);
	send_command_until("AT+JOIN\r", "\r\nOK\r\n");
	send_command_until("AT+JOIN\r", "\r\nAT_BUSY_ERROR\r\n");
	zassert_equal(atomic_get(&join_calls), 1);
	send_command_until("AT+CLASS=B\r", "\r\nOK\r\n");
	send_command_until("AT+CLASS=?\r", "AT+CLASS=B");
	zassert_equal(atomic_get(&class_calls), 0);
	reset_output();

	/* Keep the dispatcher busy while the modem completes activation. */
	const struct rzi_lorawan_backend_event failed_attempt = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_JOINFAIL,
	};

	atomic_set(&block_failure_output, 1);
	fake_sink(&failed_attempt);
	zassert_ok(k_sem_take(&failure_output_entered, K_SECONDS(1)));
	complete_join();
	zassert_false(rzi_at_lorawan_is_joined());
	zassert_equal(rzi_at_lorawan_join_start(), -RZI_ERR_BUSY);
	zassert_equal(atomic_get(&join_calls), 1);
	k_sem_give(&failure_output_release);
	wait_for_output("+EVT:JOINED");
	zassert_equal(atomic_get(&class_calls), 1);
	send_command_until("AT+CLASS=?\r", "AT+CLASS=B");
	send_command_until("AT+CLASS=C\r", "\r\nOK\r\n");
	zassert_equal(atomic_get(&class_calls), 2);
	send_command_until("AT+CLASS=?\r", "AT+CLASS=C");

	zassert_equal(otaa_calls, before_join);
	send_command_until("AT+DEVEUI=1122334455667788\r", "AT_BUSY_ERROR");
	zassert_equal(received_join_config.activation, RZI_LORAWAN_ACTIVATION_OTAA);
	zassert_false(received_join_config.channel_mask_set);
	zassert_mem_equal(applied_otaa.dev_eui, expected_dev_eui, sizeof(expected_dev_eui));
	zassert_mem_equal(applied_otaa.join_eui, expected_join_eui, sizeof(expected_join_eui));
	zassert_mem_equal(applied_otaa.application_key, expected_app_key,
			  sizeof(expected_app_key) - 1);
	zassert_equal(applied_otaa.application_key[15], 0xaa);
	zassert_mem_equal(applied_otaa.network_key, expected_app_key, sizeof(expected_app_key));

	send_command_until("AT+NJS=?\r", "AT+NJS=1");
	send_command_until("AT+CFM=1\r", "\r\nOK\r\n");
	send_command_until("AT+SEND=12:1234\r", "+EVT:SEND_CONFIRMED_OK");
	send_command_until("AT+CFS=?\r", "AT+CFS=1");
	tx_status = RZI_LORAWAN_EVENT_TXDONE_SENT;
	send_command_until("AT+SEND=12:1234\r", "+EVT:SEND_CONFIRMED_FAILED");
	send_command_until("AT+CFS=?\r", "AT+CFS=0");
	tx_status = RZI_LORAWAN_EVENT_TXDONE_CONFIRMED;
	send_command_until("AT+JOIN=0:1:255:7\r", "\r\nOK\r\n");
	send_command_until("AT+SEND=12:1234\r", "AT_NO_NETWORK_JOINED");
	atomic_set(&fake_join_attempt_failures, 2);
	send_command_until("AT+JOIN=1:1:255:0\r", "+EVT:JOINED");
	k_mutex_lock(&output_lock, K_FOREVER);
	failed = strstr(output, "+EVT:JOIN_FAILED_RX_TIMEOUT\r\n");

	zassert_not_null(failed);
	zassert_not_null(strstr(failed + 1, "+EVT:JOIN_FAILED_RX_TIMEOUT\r\n"));
	k_mutex_unlock(&output_lock);
	send_command_until("AT+JOIN=?\r", "AT+JOIN=1:0:8:0");
	zassert_equal(received_port, 12);
	zassert_equal(received_size, 2);
	zassert_equal(received_message_type, RZI_LORAWAN_MSG_CONFIRMED);
	zassert_equal(received_payload[0], 0x12);
	zassert_equal(received_payload[1], 0x34);

	{
		const struct rzi_lorawan_backend_event downlink = {
			.kind = RZI_LORAWAN_BACKEND_PUBLIC,
			.payload.notification.event.type = RZI_LORAWAN_EVENT_DOWNDATA,
		};

		reset_output();
		fake_sink(&downlink);
		zassert_ok(k_sem_take(&output_ready, K_SECONDS(1)));
		k_mutex_lock(&output_lock, K_FOREVER);
		zassert_not_null(strstr(output, "+EVT:RX_1:-70:8:UNICAST:3:ABCD"));
		k_mutex_unlock(&output_lock);
	}
	send_command_until("AT+SNR=?\r", "AT+SNR=8");
	send_command_until("AT+RECV=?\r", "AT+RECV=3:ABCD");
	send_command_until("AT+RECV=?\r", "AT+RECV=");

	/* A backend rejection of the deferred class is not a join failure. */
	zassert_ok(rzi_lorawan_leave());
	send_command_until("AT+CLASS=C\r", "\r\nOK\r\n");
	atomic_set(&class_error, -RZI_ERR_BUSY);
	send_command_until("AT+JOIN\r", "+EVT:CLASS_SET_FAILED");
	atomic_clear(&class_error);
	k_mutex_lock(&output_lock, K_FOREVER);
	zassert_not_null(strstr(output, "+EVT:JOINED\r\n"));
	zassert_is_null(strstr(output, "+EVT:JOIN_FAILED_RX_TIMEOUT\r\n"));
	k_mutex_unlock(&output_lock);
	send_command_until("AT+NJS=?\r", "AT+NJS=1");
	send_command_until("AT+CLASS=?\r", "AT+CLASS=A");

	/* On the next cold join, stop waits for the post-join class application. */
	zassert_ok(rzi_lorawan_leave());
	send_command_until("AT+CLASS=?\r", "AT+CLASS=C");
	atomic_set(&block_class, 1);
	send_command_until("AT+JOIN\r", "\r\nOK\r\n");
	zassert_ok(k_sem_take(&class_entered, K_SECONDS(1)));
	zassert_equal(atomic_get(&join_calls), 4);
	zassert_false(rzi_at_lorawan_is_joined());
	reset_output();
	zassert_ok(rzi_at_receive((const uint8_t *)"AT+JOIN=0\r", sizeof("AT+JOIN=0\r") - 1));
	zassert_equal(k_sem_take(&output_ready, K_MSEC(10)), -EAGAIN);
	k_sem_give(&class_release);
	wait_for_output("\r\nOK\r\n");
	send_command_until("AT+NJS=?\r", "AT+NJS=0");

	/* Reject cancellation during the attempt. Accept it in the waiting interval. */
	atomic_set(&defer_join_completion, 1);
	send_command_until("AT+JOIN\r", "\r\nOK\r\n");
	atomic_set(&attempt_running, 1);
	send_command_until("AT+JOIN=0\r", "AT_BUSY_ERROR");
	send_command_until("AT+JOIN\r", "AT_BUSY_ERROR");
	atomic_clear(&attempt_running);
	send_command_until("AT+JOIN=0\r", "\r\nOK\r\n");
	send_command_until("AT+JOIN=0\r", "\r\nOK\r\n");
	send_command_until("AT+JOIN\r", "+EVT:JOINED");
	send_command_until("AT+NJS=?\r", "AT+NJS=1");
	send_command_until("AT+JOIN=0\r", "\r\nOK\r\n");
}

ZTEST_SUITE(rzi_at_lorawan_command, NULL, setup, NULL, NULL, NULL);
