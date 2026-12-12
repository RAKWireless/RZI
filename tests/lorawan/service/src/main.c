/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/irq_offload.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/ztest.h>

#include <rzi/lorawan/certification.h>
#include <rzi/lorawan/lorawan.h>
#include <rzi/lorawan/multicast.h>
#include <rzi/version.h>

#include "backend/lorawan_backend.h"
#include "lorawan_settings.h"
#if defined(CONFIG_RZI_POWER)
#include <rzi/power/power.h>
#include "lorawan_priv.h"
#endif

K_SEM_DEFINE(callback_sem, 0, 8);

BUILD_ASSERT(RZI_LORAWAN_EVENT_TXDONE_NOT_SENT == 0);
BUILD_ASSERT(RZI_LORAWAN_EVENT_TXDONE_SENT == 1);
BUILD_ASSERT(RZI_LORAWAN_EVENT_TXDONE_CONFIRMED == 2);

extern rzi_lorawan_event_sink_t fake_sink;
extern int fake_set_class_error;
extern int fake_joined_query_error;
extern int fake_period_error;
extern bool fake_reset_on_period;
extern int fake_stop_error;
extern uint8_t fake_frames_read;
extern uint8_t fake_frames_available;
extern int fake_downlink_error;
extern unsigned int fake_period_calls;
extern unsigned int fake_setting_order[RZI_LORAWAN_PREJOIN_SETTING_COUNT];
extern unsigned int fake_setting_calls[RZI_LORAWAN_PREJOIN_SETTING_COUNT];
extern uint16_t fake_session_rates;
extern uint32_t fake_join_backoff_s;
extern int fake_join_backoff_error;
extern int fake_join_failures;
extern int fake_join_error;
extern int fake_join_attempts;
extern int fake_leave_calls;
extern bool fake_tx_hold;
extern bool fake_join_hold;
extern struct rzi_lorawan_join_config fake_last_join;
void fake_complete_tx(void);
void fake_complete_join(void);
void fake_set_class_b_state(enum rzi_lorawan_class_b_state state);
extern uint32_t fake_otaa_dev_addr;
extern uint8_t fake_otaa_nwk_skey[16];
extern uint8_t fake_otaa_app_skey[16];

static K_SEM_DEFINE(overflow_callback_entered, 0, 1);
static K_SEM_DEFINE(overflow_callback_release, 0, 1);
static atomic_t hold_callback;

struct callback_stats {
	atomic_t modem_resets;
	atomic_t inspect_prejoin;
	struct rzi_lorawan_prejoin_result first_result;
	int first_query;
	int first_send;
	atomic_t test_mode_statuses;
	atomic_t last_test_mode_status;
	atomic_t joined;
	atomic_t join_attempt_failed;
	atomic_t leave_on_join_failure;
	atomic_t rejoin_after_blocker;
	atomic_t uplink;
	atomic_t downlink;
	atomic_t errors;
	atomic_t payload_valid;
	atomic_t check_frame_order;
	atomic_t link_checks;
	atomic_t link_check_unanswered;
	atomic_t ping_slot_results;
	atomic_t last_ping_slot_answered;
	atomic_t times;
	atomic_t class_b;
	atomic_t duty_cycle;
	atomic_t duty_events;
	atomic_t duty_missed;
	atomic_t class_b_missed;
	atomic_t no_downlink;
	atomic_t last_error;
	atomic_t last_join_error;
	atomic_t last_tx_error;
	atomic_t last_tx_status;
	atomic_t last_mac_time_status;
	atomic_t last_class_b_state;
};

static void on_event(const struct rzi_lorawan_event *event, void *user_data)
{
	struct callback_stats *stats = user_data;

	switch (event->type) {
	case RZI_LORAWAN_EVENT_TEST_MODE:
		atomic_set(&stats->last_test_mode_status, event->test_mode_status.status);
		atomic_inc(&stats->test_mode_statuses);
		k_sem_give(&callback_sem);
		break;
	case RZI_LORAWAN_EVENT_RESET:
		atomic_set(&stats->modem_resets, event->reset.count);
		k_sem_give(&callback_sem);
		break;
	case RZI_LORAWAN_EVENT_JOINED:
		if (atomic_cas(&stats->inspect_prejoin, 1, 0)) {
			const uint8_t payload[] = {0x12, 0x34};

			stats->first_query = rzi_lorawan_get_prejoin_result(&stats->first_result);

			stats->first_send = rzi_lorawan_send(10, payload, sizeof(payload),
							     RZI_LORAWAN_MSG_UNCONFIRMED);
		}
		atomic_inc(&stats->joined);
		k_sem_give(&callback_sem);
		break;
	case RZI_LORAWAN_EVENT_JOINFAIL:
		atomic_set(&stats->last_join_error, event->error);
		if (atomic_cas(&stats->leave_on_join_failure, 1, 0)) {
			zassert_ok(rzi_lorawan_leave());
		}
		atomic_inc(&stats->join_attempt_failed);
		k_sem_give(&callback_sem);
		break;
	case RZI_LORAWAN_EVENT_TXDONE:
		atomic_set(&stats->last_tx_error, event->txdone.error);
		atomic_set(&stats->last_tx_status, event->txdone.status);
		atomic_inc(&stats->uplink);
		k_sem_give(&callback_sem);
		break;
	case RZI_LORAWAN_EVENT_DOWNDATA:
		zassert_equal(event->downlink.rssi_dbm, -42);
		zassert_equal(event->downlink.snr_db, 3);
		zassert_equal(event->downlink.flags, RZI_LORAWAN_DOWNLINK_FPENDING);
		zassert_equal(event->downlink.window, RZI_LORAWAN_RX_WINDOW_RX1);
		zassert_equal(event->downlink.data_rate, RZI_LORAWAN_DR_10);
		zassert_equal(event->downlink.frequency_hz, 923300000U);
		zassert_equal(event->missed_events, 0);
		if (atomic_get(&stats->check_frame_order)) {
			unsigned int index = atomic_get(&stats->downlink);

			zassert_equal(event->downlink.port, 3 + index);
			zassert_equal(event->downlink.size, 2);
			zassert_equal(event->downlink.data[0], 0xab);
			zassert_equal(event->downlink.data[1], (uint8_t)(0xcd + index));
		}
		if (event->downlink.port == 3 && event->downlink.size == 2 &&
		    event->downlink.data[0] == 0xab && event->downlink.data[1] == 0xcd) {
			atomic_set(&stats->payload_valid, 1);
		}
		atomic_inc(&stats->downlink);
		k_sem_give(&callback_sem);
		break;
	case RZI_LORAWAN_EVENT_ERROR:
		if (atomic_cas(&hold_callback, 1, 0)) {
			k_sem_give(&overflow_callback_entered);
			zassert_ok(k_sem_take(&overflow_callback_release, K_SECONDS(2)));
			if (atomic_cas(&stats->rejoin_after_blocker, 1, 0)) {
				zassert_ok(rzi_lorawan_leave());
				zassert_ok(rzi_lorawan_join());
				fake_complete_join();
			}
		}
		atomic_set(&stats->last_error, event->error);
		atomic_inc(&stats->errors);
		k_sem_give(&callback_sem);
		break;
	case RZI_LORAWAN_EVENT_LINK_CHECK:
		if (event->link_check.status == RZI_LORAWAN_EVENT_MAC_REQUEST_ANSWERED) {
			zassert_equal(event->link_check.demod_margin, 10);
			zassert_equal(event->link_check.gateway_count, 2);
			atomic_inc(&stats->link_checks);
		} else {
			zassert_equal(event->link_check.status,
				      RZI_LORAWAN_EVENT_MAC_REQUEST_NOT_ANSWERED);
			atomic_inc(&stats->link_check_unanswered);
		}
		k_sem_give(&callback_sem);
		break;
	case RZI_LORAWAN_EVENT_CLASS_B_PING_SLOT_INFO:
		atomic_set(&stats->last_ping_slot_answered, event->class_b_ping_slot_info.status);
		atomic_inc(&stats->ping_slot_results);
		k_sem_give(&callback_sem);
		break;
	case RZI_LORAWAN_EVENT_LORAWAN_MAC_TIME:
		atomic_set(&stats->last_mac_time_status, event->lorawan_mac_time.status);
		atomic_inc(&stats->times);
		k_sem_give(&callback_sem);
		break;
	case RZI_LORAWAN_EVENT_CLASS_B_STATUS:
		atomic_set(&stats->class_b_missed, event->missed_events);
		atomic_set(&stats->last_class_b_state, event->class_b_status.status);
		atomic_inc(&stats->class_b);
		k_sem_give(&callback_sem);
		break;
	case RZI_LORAWAN_EVENT_REGIONAL_DUTY_CYCLE:
		atomic_set(&stats->duty_cycle, event->regional_duty_cycle.status ? 1 : 0);
		atomic_set(&stats->duty_missed, event->missed_events);
		atomic_inc(&stats->duty_events);
		k_sem_give(&callback_sem);
		break;
	case RZI_LORAWAN_EVENT_NO_DOWNLINK_THRESHOLD:
		atomic_set(&stats->no_downlink, event->no_downlink.status);
		k_sem_give(&callback_sem);
		break;
	default:
		break;
	}
}

static const struct rzi_lorawan_callbacks callbacks = {
	.on_event = on_event,
};

static void notify_downlinks(uint8_t frames)
{
	fake_frames_available = frames;
	fake_sink(&(struct rzi_lorawan_backend_event){
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_DOWNDATA,
	});
}

static void wait_for_callbacks(unsigned int count)
{
	for (unsigned int i = 0; i < count; ++i) {
		zassert_ok(k_sem_take(&callback_sem, K_SECONDS(1)));
	}
}

static void wait_for_service_state(enum rzi_lorawan_state expected)
{
	int64_t deadline = k_uptime_get() + 1000;
	enum rzi_lorawan_state state = RZI_LORAWAN_STATE_NOT_READY;

	do {
		zassert_ok(rzi_lorawan_get_state(&state));
		if (state == expected) {
			return;
		}
		k_sleep(K_MSEC(1));
	} while (k_uptime_get() < deadline);
	zassert_equal(state, expected);
}

ZTEST(rzi_lorawan_service, test_sdk_metadata_and_feature_discovery)
{
	zassert_equal(strcmp(rzi_version_get_string(), RZI_VERSION_STRING), 0);
	zassert_not_null(rzi_lorawan_backend.multicast);
	zassert_equal(rzi_lorawan_get_capabilities() &
			      (RZI_LORAWAN_CAP_CLASS_B | RZI_LORAWAN_CAP_CLASS_C |
			       RZI_LORAWAN_CAP_MULTICAST),
		      RZI_LORAWAN_CAP_CLASS_B | RZI_LORAWAN_CAP_CLASS_C |
			      RZI_LORAWAN_CAP_MULTICAST);
}

ZTEST(rzi_lorawan_service, test_lifecycle_and_multiple_subscribers)
{
	struct callback_stats first = {0};
	struct callback_stats second = {0};
	struct rzi_lorawan_callbacks first_callbacks = callbacks;
	struct rzi_lorawan_callbacks second_callbacks = callbacks;
	const uint8_t payload[] = {0x12, 0x34};
	enum rzi_lorawan_state state;
	bool joined = false;

	zassert_ok(rzi_lorawan_get_state(&state));
	zassert_equal(state, RZI_LORAWAN_STATE_NOT_READY);
	zassert_equal(rzi_lorawan_leave(), -RZI_ERR_NOT_READY);
	zassert_equal(rzi_lorawan_get_state(NULL), -RZI_ERR_INVALID);
	first_callbacks.user_data = &first;
	second_callbacks.user_data = &second;
	zassert_ok(rzi_lorawan_register_callbacks(&first_callbacks));
	zassert_ok(rzi_lorawan_register_callbacks(&second_callbacks));
	zassert_equal(rzi_lorawan_register_callbacks(&first_callbacks), -RZI_ERR_ALREADY);
	zassert_equal(rzi_lorawan_register_callbacks(&callbacks), -RZI_ERR_NO_RESOURCE);

	zassert_ok(rzi_lorawan_set_join_backoff_bypass(true));
	zassert_ok(rzi_lorawan_init(RZI_LORAWAN_REGION_US_915));
	zassert_ok(rzi_lorawan_get_state(&state));
	zassert_equal(state, RZI_LORAWAN_STATE_NOT_JOINED);
	zassert_equal(rzi_lorawan_init(RZI_LORAWAN_REGION_US_915), -RZI_ERR_ALREADY);
	zassert_equal(rzi_lorawan_send(10, payload, sizeof(payload), RZI_LORAWAN_MSG_CONFIRMED),
		      -RZI_ERR_NOT_JOINED);

	{
		uint32_t dev_addr = 0xffffffffU;
		uint8_t stored[16];
		uint8_t key[16];

		memset(stored, 0x5a, sizeof(stored));
		zassert_ok(rzi_lorawan_set_activation(RZI_LORAWAN_ACTIVATION_ABP));
		zassert_ok(rzi_lorawan_set_dev_addr(0xaabbccddU));
		zassert_ok(rzi_lorawan_set_nwk_skey(stored, sizeof(stored)));
		zassert_ok(rzi_lorawan_set_app_skey(stored, sizeof(stored)));
		zassert_ok(rzi_lorawan_get_dev_addr(&dev_addr));
		zassert_equal(dev_addr, 0xaabbccddU);
		zassert_ok(rzi_lorawan_get_nwk_skey(key, sizeof(key)));
		zassert_mem_equal(key, stored, sizeof(stored));
		zassert_ok(rzi_lorawan_get_app_skey(key, sizeof(key)));
		zassert_mem_equal(key, stored, sizeof(stored));
		zassert_ok(rzi_lorawan_join());
		wait_for_callbacks(2);
		zassert_equal(atomic_get(&first.joined), 1);
		zassert_equal(atomic_get(&second.joined), 1);
		zassert_equal(fake_last_join.activation, RZI_LORAWAN_ACTIVATION_ABP);
		zassert_equal(fake_last_join.abp.dev_addr, 0xaabbccddU);
		zassert_mem_equal(fake_last_join.abp.network_session_key, stored, sizeof(stored));
		zassert_mem_equal(fake_last_join.abp.application_session_key, stored,
				  sizeof(stored));
		zassert_ok(rzi_lorawan_get_state(&state));
		zassert_equal(state, RZI_LORAWAN_STATE_JOINED);
		zassert_ok(rzi_lorawan_leave());
		zassert_ok(rzi_lorawan_get_state(&state));
		zassert_equal(state, RZI_LORAWAN_STATE_NOT_JOINED);
		zassert_ok(rzi_lorawan_set_activation(RZI_LORAWAN_ACTIVATION_OTAA));
	}
	zassert_ok(rzi_lorawan_join());
	wait_for_callbacks(2);
	zassert_equal(atomic_get(&first.joined), 2);
	zassert_equal(atomic_get(&second.joined), 2);
	{
		uint32_t dev_addr = 0;
		uint8_t key[16];

		zassert_ok(rzi_lorawan_get_dev_addr(&dev_addr));
		zassert_equal(dev_addr, fake_otaa_dev_addr);
		zassert_ok(rzi_lorawan_get_nwk_skey(key, sizeof(key)));
		zassert_mem_equal(key, fake_otaa_nwk_skey, sizeof(key));
		zassert_ok(rzi_lorawan_get_app_skey(key, sizeof(key)));
		zassert_mem_equal(key, fake_otaa_app_skey, sizeof(key));
	}
	zassert_ok(rzi_lorawan_get_state(&state));
	zassert_equal(state, RZI_LORAWAN_STATE_JOINED);

	zassert_ok(rzi_lorawan_unregister_callbacks(&first_callbacks));
	zassert_ok(rzi_lorawan_send(10, payload, sizeof(payload), RZI_LORAWAN_MSG_CONFIRMED));
	wait_for_callbacks(1);
	zassert_equal(atomic_get(&first.uplink), 0);
	zassert_equal(atomic_get(&second.uplink), 1);
	zassert_equal(atomic_get(&second.last_tx_error), 0);
	zassert_equal(atomic_get(&second.last_tx_status), RZI_LORAWAN_EVENT_TXDONE_CONFIRMED);

	zassert_ok(rzi_lorawan_send(10, payload, sizeof(payload), RZI_LORAWAN_MSG_UNCONFIRMED));
	wait_for_callbacks(1);
	zassert_equal(atomic_get(&second.uplink), 2);
	zassert_equal(atomic_get(&second.last_tx_error), 0);
	zassert_equal(atomic_get(&second.last_tx_status), RZI_LORAWAN_EVENT_TXDONE_SENT);

	{
		const struct rzi_lorawan_backend_event tx_error = {
			.kind = RZI_LORAWAN_BACKEND_PUBLIC,
			.payload.notification.event.type = RZI_LORAWAN_EVENT_TXDONE,
			.payload.notification.event.txdone.status =
				RZI_LORAWAN_EVENT_TXDONE_NOT_SENT,
			.payload.notification.event.txdone.error = -RZI_ERR_IO,
		};
		const struct rzi_lorawan_backend_event error = {
			.kind = RZI_LORAWAN_BACKEND_PUBLIC,
			.payload.notification.event.type = RZI_LORAWAN_EVENT_ERROR,
			.payload.notification.event.error = -RZI_ERR_IO,
		};
		const struct rzi_lorawan_backend_event join_attempt_failed = {
			.kind = RZI_LORAWAN_BACKEND_PUBLIC,
			.payload.notification.event.type = RZI_LORAWAN_EVENT_JOINFAIL,
			.payload.notification.event.error = -RZI_ERR_TIMEOUT,
		};

		const struct rzi_lorawan_backend_event reset = {
			.kind = RZI_LORAWAN_BACKEND_PUBLIC,
			.payload.notification.event.type = RZI_LORAWAN_EVENT_RESET,
			.payload.notification.event.reset.count = 0x1234,
		};

		fake_sink(&reset);
		wait_for_callbacks(1);
		zassert_equal(atomic_get(&second.modem_resets), 0x1234);
		fake_frames_read = 0;
		notify_downlinks(1);
		wait_for_callbacks(1);
		fake_sink(&tx_error);
		wait_for_callbacks(1);
		fake_sink(&error);
		wait_for_callbacks(1);
		fake_sink(&join_attempt_failed);
		wait_for_callbacks(1);
	}
	zassert_equal(atomic_get(&second.downlink), 1);
	zassert_true(atomic_get(&second.payload_valid));
	zassert_equal(atomic_get(&second.uplink), 3);
	zassert_equal(atomic_get(&second.last_tx_error), -RZI_ERR_IO);
	zassert_equal(atomic_get(&second.last_tx_status), RZI_LORAWAN_EVENT_TXDONE_NOT_SENT);
	zassert_equal(atomic_get(&second.errors), 1);
	zassert_equal(atomic_get(&second.last_error), -RZI_ERR_IO);
	zassert_equal(atomic_get(&second.join_attempt_failed), 1);
	zassert_equal(atomic_get(&second.last_join_error), -RZI_ERR_TIMEOUT);

	zassert_ok(rzi_lorawan_set_class(RZI_LORAWAN_CLASS_A));
	zassert_ok(rzi_lorawan_set_class(RZI_LORAWAN_CLASS_C));
	zassert_ok(rzi_lorawan_set_class(RZI_LORAWAN_CLASS_A));
	zassert_ok(rzi_lorawan_set_class(RZI_LORAWAN_CLASS_B));
	zassert_ok(rzi_lorawan_set_class(RZI_LORAWAN_CLASS_B));
	k_sleep(K_MSEC(20));
	zassert_equal(atomic_get(&second.class_b), 0);
	zassert_equal(k_sem_take(&callback_sem, K_NO_WAIT), -EBUSY);
	fake_set_class_error = -RZI_ERR_IO;
	zassert_equal(rzi_lorawan_set_class(RZI_LORAWAN_CLASS_A), -RZI_ERR_IO);
	fake_set_class_error = 0;
	{
		enum rzi_lorawan_class device_class;

		zassert_ok(rzi_lorawan_get_class(&device_class));
		zassert_equal(device_class, RZI_LORAWAN_CLASS_B);
		fake_set_class_b_state(RZI_LORAWAN_CLASS_B_ACTIVE);
		wait_for_callbacks(1);
		zassert_equal(atomic_get(&second.class_b), 1);
		zassert_equal(atomic_get(&second.last_class_b_state), RZI_LORAWAN_CLASS_B_ACTIVE);
	}
	zassert_ok(rzi_lorawan_stop_class_b());
	wait_for_callbacks(1);
	zassert_equal(atomic_get(&second.class_b), 2);
	zassert_equal(atomic_get(&second.last_class_b_state), RZI_LORAWAN_CLASS_B_IDLE);
	zassert_ok(rzi_lorawan_is_joined(&joined));
	zassert_true(joined);

	{
		enum rzi_lorawan_region region;
		enum rzi_lorawan_class device_class;
		enum rzi_lorawan_data_rate data_rate;
		bool flag = true;
		uint8_t tx_power = 0xff;
		uint32_t delay = 0;
		uint32_t frequency_hz = 0;
		int16_t rssi = 0;
		int8_t snr = 0;
		const char *version = NULL;
		size_t count = 0;
		struct rzi_lorawan_multicast_session session = {
			.device_class = RZI_LORAWAN_CLASS_C,
			.dev_addr = 0x11223344,
			.frequency_hz = 869525000,
			.data_rate = RZI_LORAWAN_DR_8,
			.group_id = -1,
		};
		struct rzi_lorawan_multicast_session listed;
		struct rzi_lorawan_network_time time;
		enum rzi_lorawan_link_check_mode link_mode;

		zassert_ok(rzi_lorawan_get_region(&region));
		zassert_equal(region, RZI_LORAWAN_REGION_US_915);
		zassert_ok(rzi_lorawan_set_adr(false));
		zassert_ok(rzi_lorawan_get_adr(&flag));
		zassert_false(flag);
		zassert_equal(rzi_lorawan_set_data_rate(RZI_LORAWAN_DR_8), -RZI_ERR_INVALID);
		zassert_equal(rzi_lorawan_set_data_rate(RZI_LORAWAN_DR_14), -RZI_ERR_INVALID);
		zassert_ok(rzi_lorawan_set_data_rate(RZI_LORAWAN_DR_3));
		zassert_ok(rzi_lorawan_get_data_rate(&data_rate));
		zassert_equal(data_rate, RZI_LORAWAN_DR_3);
		zassert_ok(rzi_lorawan_set_duty_cycle(false));
		zassert_ok(rzi_lorawan_get_duty_cycle(&flag));
		zassert_false(flag);
		/* RUI3 parameters this backend does not implement. */
		zassert_equal(rzi_lorawan_set_rx2_data_rate(RZI_LORAWAN_DR_8),
			      -RZI_ERR_NOT_SUPPORTED);
		zassert_equal(rzi_lorawan_get_rx2_data_rate(&data_rate), -RZI_ERR_NOT_SUPPORTED);
		zassert_equal(rzi_lorawan_set_tx_power(4), -RZI_ERR_NOT_SUPPORTED);
		zassert_equal(rzi_lorawan_get_tx_power(&tx_power), -RZI_ERR_NOT_SUPPORTED);
		zassert_equal(rzi_lorawan_set_rx1_delay(1500), -RZI_ERR_NOT_SUPPORTED);
		zassert_equal(rzi_lorawan_get_rx2_delay(&delay), -RZI_ERR_NOT_SUPPORTED);
		zassert_equal(rzi_lorawan_set_join_accept_delay1(5000), -RZI_ERR_NOT_SUPPORTED);
		zassert_equal(rzi_lorawan_get_rx2_frequency(&frequency_hz), -RZI_ERR_NOT_SUPPORTED);
		zassert_ok(rzi_lorawan_set_public_network(false));
		zassert_ok(rzi_lorawan_get_public_network(&flag));
		zassert_false(flag);
		zassert_ok(rzi_lorawan_set_lbt(true));
		zassert_ok(rzi_lorawan_get_lbt(&flag));
		zassert_true(flag);
		zassert_ok(rzi_lorawan_get_last_rssi(&rssi));
		zassert_ok(rzi_lorawan_get_last_snr(&snr));
		zassert_equal(snr, 3);
		zassert_ok(rzi_lorawan_get_protocol_version(&version));
		zassert_ok(strcmp(version, "LoRaWAN 1.0.4"));
		zassert_ok(rzi_lorawan_query_tx_possible(10));
		zassert_equal(rzi_lorawan_query_tx_possible(200), -RZI_ERR_TOO_LARGE);
		zassert_ok(rzi_lorawan_set_ping_slot_periodicity(3));
		zassert_ok(rzi_lorawan_get_class(&device_class));
		zassert_equal(device_class, RZI_LORAWAN_CLASS_A);
		zassert_ok(rzi_lorawan_add_multicast_session(&session));
		zassert_ok(rzi_lorawan_get_multicast_count(&count));
		zassert_equal(count, 1);
		zassert_ok(rzi_lorawan_get_multicast_session(0, &listed));
		zassert_equal(listed.dev_addr, 0x11223344);
		zassert_ok(rzi_lorawan_remove_multicast_session(0x11223344));
		zassert_ok(rzi_lorawan_set_certification_mode(true));
		zassert_ok(rzi_lorawan_get_certification_mode(&flag));
		zassert_true(flag);
		zassert_ok(rzi_lorawan_request_link_check(RZI_LORAWAN_LINK_CHECK_ONCE));
		wait_for_callbacks(1);
		zassert_equal(atomic_get(&second.link_checks), 1);
		zassert_ok(rzi_lorawan_get_link_check_mode(&link_mode));
		zassert_equal(link_mode, RZI_LORAWAN_LINK_CHECK_DISABLED);
		zassert_ok(rzi_lorawan_request_ping_slot_info());
		wait_for_callbacks(1);
		zassert_equal(atomic_get(&second.ping_slot_results), 1);
		zassert_equal(atomic_get(&second.last_ping_slot_answered), 1);
		zassert_ok(rzi_lorawan_request_device_time(true));
		wait_for_callbacks(1);
		zassert_equal(atomic_get(&second.last_mac_time_status),
			      RZI_LORAWAN_EVENT_MAC_REQUEST_ANSWERED);
		zassert_ok(rzi_lorawan_get_network_time(&time));
		zassert_equal(time.gps_seconds, 1000);
	}
	{
		const struct rzi_lorawan_backend_event time_failed = {
			.kind = RZI_LORAWAN_BACKEND_PUBLIC,
			.payload.notification.event.type = RZI_LORAWAN_EVENT_LORAWAN_MAC_TIME,
			.payload.notification.event.lorawan_mac_time.status =
				RZI_LORAWAN_EVENT_MAC_REQUEST_NOT_ANSWERED,
		};

		fake_sink(&time_failed);
		wait_for_callbacks(1);
		zassert_equal(atomic_get(&second.last_mac_time_status),
			      RZI_LORAWAN_EVENT_MAC_REQUEST_NOT_ANSWERED);
	}

	{
		const struct rzi_lorawan_backend_event unanswered_link_check = {
			.kind = RZI_LORAWAN_BACKEND_PUBLIC,
			.payload.notification.event.type = RZI_LORAWAN_EVENT_LINK_CHECK,
			.payload.notification.event.link_check.status =
				RZI_LORAWAN_EVENT_MAC_REQUEST_NOT_ANSWERED,
		};
		const struct rzi_lorawan_backend_event unanswered_ping_slot = {
			.kind = RZI_LORAWAN_BACKEND_PUBLIC,
			.payload.notification.event.type = RZI_LORAWAN_EVENT_CLASS_B_PING_SLOT_INFO,
			.payload.notification.event.class_b_ping_slot_info.status =
				RZI_LORAWAN_EVENT_MAC_REQUEST_NOT_ANSWERED,
		};
		atomic_val_t class_b_events = atomic_get(&second.class_b);

		fake_sink(&unanswered_link_check);
		wait_for_callbacks(1);
		zassert_equal(atomic_get(&second.link_check_unanswered), 1);
		zassert_equal(atomic_get(&second.link_checks), 1);

		fake_sink(&unanswered_ping_slot);
		wait_for_callbacks(1);
		zassert_equal(atomic_get(&second.last_ping_slot_answered), 0);
		zassert_equal(atomic_get(&second.ping_slot_results), 2);
		zassert_equal(atomic_get(&second.class_b), class_b_events);
	}

	zassert_ok(rzi_lorawan_unregister_callbacks(&second_callbacks));
	zassert_equal(rzi_lorawan_unregister_callbacks(&second_callbacks), -RZI_ERR_NOT_FOUND);
}

ZTEST(rzi_lorawan_service, test_oversized_uplink_is_too_large)
{
	uint8_t too_big[RZI_LORAWAN_MAX_PAYLOAD + 1U] = {0};

	zassert_equal(rzi_lorawan_send(10, too_big, sizeof(too_big), RZI_LORAWAN_MSG_UNCONFIRMED),
		      -RZI_ERR_TOO_LARGE);
}

static bool usp_registered;

static void wait_for_count(atomic_t *counter, atomic_val_t count)
{
	for (int i = 0; i < 200 && atomic_get(counter) < count; ++i) {
		k_sleep(K_MSEC(5));
	}
	zassert_equal(atomic_get(counter), count);
}

/* Static so a failed test cannot leave a subscriber pointing at its stack. */
static struct callback_stats usp_stats;
static struct rzi_lorawan_callbacks usp_callbacks;

static struct callback_stats *subscribe(void)
{
	memset(&usp_stats, 0, sizeof(usp_stats));
	usp_callbacks = callbacks;
	usp_callbacks.user_data = &usp_stats;
	zassert_ok(rzi_lorawan_register_callbacks(&usp_callbacks));
	usp_registered = true;
	return &usp_stats;
}

static void unsubscribe_after(void *fixture)
{
	ARG_UNUSED(fixture);
	if (usp_registered) {
		zassert_ok(rzi_lorawan_unregister_callbacks(&usp_callbacks));
		usp_registered = false;
	}
	fake_tx_hold = false;
	fake_downlink_error = 0;
	fake_join_hold = false;
	fake_join_error = 0;
}

static void ensure_ready_and_left(void)
{
	int rc = rzi_lorawan_set_join_backoff_bypass(true);

	if (rc == 0) {
		zassert_ok(rzi_lorawan_init(RZI_LORAWAN_REGION_US_915));
	} else {
		zassert_equal(rc, -RZI_ERR_INVALID_STATE);
	}
	zassert_ok(rzi_lorawan_leave());
	k_sleep(K_MSEC(20));
	k_sem_reset(&callback_sem);
	{
		uint32_t stale_mask;

		zassert_ok(rzi_lorawan_get_dropped_event_mask(&stale_mask));
	}
	fake_join_failures = 0;
	fake_join_attempts = 0;
	fake_leave_calls = 0;
}

ZTEST(rzi_lorawan_service, test_rejected_rejoin_preserves_joined_state)
{
	struct callback_stats *stats;
	enum rzi_lorawan_state state;
	bool joined = false;

	ensure_ready_and_left();
	stats = subscribe();
	zassert_ok(rzi_lorawan_join());
	wait_for_count(&stats->joined, 1);
	zassert_equal(rzi_lorawan_join(), -RZI_ERR_BUSY);
	zassert_ok(rzi_lorawan_get_state(&state));
	zassert_equal(state, RZI_LORAWAN_STATE_JOINED);
	zassert_ok(rzi_lorawan_is_joined(&joined));
	zassert_true(joined);
}

ZTEST(rzi_lorawan_service, test_rejected_join_can_be_retried)
{
	struct callback_stats *stats;
	enum rzi_lorawan_state state;

	ensure_ready_and_left();
	stats = subscribe();
	fake_join_error = -RZI_ERR_IO;
	zassert_equal(rzi_lorawan_join(), -RZI_ERR_IO);
	zassert_ok(rzi_lorawan_get_state(&state));
	zassert_equal(state, RZI_LORAWAN_STATE_NOT_JOINED);
	fake_join_error = 0;
	zassert_ok(rzi_lorawan_join());
	wait_for_count(&stats->joined, 1);
	zassert_ok(rzi_lorawan_get_state(&state));
	zassert_equal(state, RZI_LORAWAN_STATE_JOINED);
}

ZTEST(rzi_lorawan_service, test_usp_leave_aborts_pending_attempt_and_is_idempotent)
{
	bool joined = true;
	int rc;

	ensure_ready_and_left();
	fake_join_failures = -1;
	zassert_ok(rzi_lorawan_join());
	zassert_equal(rzi_lorawan_join(), -RZI_ERR_BUSY);

	/* Leave must not depend on a separate modem status query. */
	fake_joined_query_error = -RZI_ERR_IO;
	rc = rzi_lorawan_leave();
	fake_joined_query_error = 0;
	zassert_ok(rc);
	zassert_equal(fake_leave_calls, 1);
	zassert_ok(rzi_lorawan_is_joined(&joined));
	zassert_false(joined);

	/* Leaving again while idle must not touch the stack. */
	zassert_ok(rzi_lorawan_leave());
	zassert_equal(fake_leave_calls, 1);

	/* No more attempts after the stop. */
	fake_join_attempts = 0;
	k_sleep(K_MSEC(30));
	zassert_equal(fake_join_attempts, 0);
}

ZTEST(rzi_lorawan_service, test_usp_join_retries_run_in_the_stack)
{
	struct callback_stats *stats;
	int attempts_at_cancel;
	bool joined = false;

	ensure_ready_and_left();
	stats = subscribe();

	/* Two attempts fail before the third attempt joins. */
	fake_join_failures = 2;
	zassert_ok(rzi_lorawan_join());
	wait_for_count(&stats->joined, 1);
	zassert_equal(fake_join_attempts, 3);
	zassert_equal(fake_leave_calls, 0);
	zassert_equal(atomic_get(&stats->join_attempt_failed), 2);
	zassert_ok(rzi_lorawan_is_joined(&joined));
	zassert_true(joined);

	/* A run of failed attempts leaves the backend joining until canceled. */
	zassert_ok(rzi_lorawan_leave());
	fake_join_attempts = 0;
	fake_leave_calls = 0;
	fake_join_failures = -1;
	zassert_ok(rzi_lorawan_join());
	wait_for_count(&stats->join_attempt_failed, 7);
	zassert_equal(atomic_get(&stats->last_join_error), 0);
	zassert_equal(fake_leave_calls, 0);
	wait_for_service_state(RZI_LORAWAN_STATE_NOT_JOINED);
	zassert_ok(rzi_lorawan_leave());
	zassert_equal(fake_leave_calls, 1);
	wait_for_service_state(RZI_LORAWAN_STATE_NOT_JOINED);
	/* A successful cancellation removes any work scheduled for later attempts. */
	attempts_at_cancel = fake_join_attempts;

	k_sleep(K_MSEC(30));
	zassert_equal(fake_join_attempts, attempts_at_cancel);
}

ZTEST(rzi_lorawan_service, test_usp_leave_from_attempt_failure_callback)
{
	static struct callback_stats second;
	const struct rzi_lorawan_callbacks observer = {.on_event = on_event, .user_data = &second};
	struct callback_stats *stats;

	ensure_ready_and_left();
	stats = subscribe();
	memset(&second, 0, sizeof(second));
	zassert_ok(rzi_lorawan_register_callbacks(&observer));
	atomic_set(&stats->leave_on_join_failure, 1);
	fake_join_failures = -1;

	zassert_ok(rzi_lorawan_join());
	wait_for_count(&stats->join_attempt_failed, 1);
	wait_for_service_state(RZI_LORAWAN_STATE_NOT_JOINED);
	zassert_equal(atomic_get(&stats->join_attempt_failed), 1);
	zassert_equal(fake_leave_calls, 1);
	/* A following event proves the second subscriber passed the cancelled attempt. */
	fake_sink(&(struct rzi_lorawan_backend_event){
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_RESET,
		.payload.notification.event.reset.count = 7,
	});
	wait_for_count(&second.modem_resets, 7);
	zassert_equal(atomic_get(&second.join_attempt_failed), 0);
	zassert_ok(rzi_lorawan_unregister_callbacks(&observer));
}

static void hold_dispatcher(void)
{
	const struct rzi_lorawan_backend_event blocker = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_ERROR,
		.payload.notification.event.error = -RZI_ERR_OVERFLOW,
	};

	k_sem_reset(&overflow_callback_entered);
	k_sem_reset(&overflow_callback_release);
	atomic_set(&hold_callback, 1);
	fake_sink(&blocker);
	zassert_ok(k_sem_take(&overflow_callback_entered, K_SECONDS(1)));
}

ZTEST(rzi_lorawan_service, test_downlink_read_at_dispatch_preserves_frame_order)
{
	struct callback_stats *stats;
	struct rzi_lorawan_event_stats before, after;

	ensure_ready_and_left();
	stats = subscribe();
	atomic_set(&stats->check_frame_order, 1);
	fake_frames_read = 0;
	hold_dispatcher();
	zassert_ok(rzi_lorawan_get_event_stats(&before));
	notify_downlinks(18);
	zassert_equal(fake_frames_read, 0);
	k_sem_give(&overflow_callback_release);
	wait_for_count(&stats->downlink, 18);
	zassert_equal(fake_frames_read, 18);
	zassert_equal(atomic_get(&stats->errors), 1); /* blocker only */
	zassert_ok(rzi_lorawan_get_event_stats(&after));
	zassert_equal(after.queue_drops, before.queue_drops);
	zassert_ok(rzi_lorawan_stop());
	k_sem_reset(&callback_sem);
}

ZTEST(rzi_lorawan_service, test_downlink_read_error_does_not_spin)
{
	struct callback_stats *stats;

	ensure_ready_and_left();
	stats = subscribe();
	fake_frames_read = 0;
	fake_downlink_error = -RZI_ERR_IO;
	notify_downlinks(1);
	wait_for_count(&stats->errors, 1);
	zassert_equal(atomic_get(&stats->last_error), -RZI_ERR_IO);
	fake_downlink_error = 0;
	notify_downlinks(2);
	wait_for_count(&stats->downlink, 2);
	zassert_equal(atomic_get(&stats->errors), 1);
	zassert_ok(rzi_lorawan_stop());
	k_sem_reset(&callback_sem);
}

static void fill_dispatcher_queue(void)
{
	const struct rzi_lorawan_backend_event queued = {
		.kind = RZI_LORAWAN_BACKEND_STATE_CHANGED,
		.payload.state = RZI_LORAWAN_PHASE_JOINED,
	};

	for (size_t i = 0; i < CONFIG_RZI_LORAWAN_EVENT_QUEUE_SIZE; ++i) {
		fake_sink(&queued);
	}
}

#ifdef CONFIG_TEST_LORAWAN_PREJOIN
static void prejoin_isr(const void *unused)
{
	struct rzi_lorawan_prejoin_result snapshot = {.requested = UINT32_MAX};

	ARG_UNUSED(unused);
	zassert_equal(rzi_lorawan_get_prejoin_result(&snapshot), -RZI_ERR_ISR);
	zassert_equal(snapshot.requested, UINT32_MAX);
	zassert_equal(rzi_lorawan_set_adr(false), -RZI_ERR_ISR);
}

ZTEST(rzi_lorawan_service, test_prejoin_thread_context)
{
	irq_offload(prejoin_isr, NULL);
}

ZTEST(rzi_lorawan_service, test_prejoin_first_uplink_and_one_shot)
{
	struct rzi_lorawan_prejoin_result result;
	struct callback_stats *stats;
	enum rzi_lorawan_data_rate rate;
	uint8_t distribution[RZI_LORAWAN_DR_DISTRIBUTION_LENGTH];
	uint32_t expected = BIT(RZI_LORAWAN_PREJOIN_ADR_PROFILE) |
			    BIT(RZI_LORAWAN_PREJOIN_NB_TRANS) | BIT(RZI_LORAWAN_PREJOIN_CLASS);
	unsigned int previous_calls = fake_period_calls;
	uint8_t count;

	ensure_ready_and_left();
	stats = subscribe();
	fake_join_hold = true;
	atomic_set(&stats->inspect_prejoin, 1);
	memset(distribution, 3, sizeof(distribution));
	zassert_ok(rzi_lorawan_set_adr(true));
	zassert_ok(rzi_lorawan_set_data_rate(RZI_LORAWAN_DR_1));
	zassert_ok(rzi_lorawan_set_adr_profile(RZI_LORAWAN_ADR_CUSTOM, distribution));
	memset(distribution, 1, sizeof(distribution));
	zassert_equal(rzi_lorawan_set_data_rate(RZI_LORAWAN_DR_15), -RZI_ERR_INVALID);
	zassert_ok(rzi_lorawan_set_nb_trans(2));
	zassert_ok(rzi_lorawan_set_class(RZI_LORAWAN_CLASS_B));
	zassert_ok(rzi_lorawan_join());
	wait_for_service_state(RZI_LORAWAN_STATE_NOT_JOINED);
	zassert_equal(rzi_lorawan_join(), -RZI_ERR_BUSY);
	zassert_equal(rzi_lorawan_set_adr(false), -RZI_ERR_BUSY);
	zassert_ok(rzi_lorawan_leave());
	zassert_ok(rzi_lorawan_join());
	hold_dispatcher();
	fill_dispatcher_queue();
	fake_complete_join();
	zassert_equal(rzi_lorawan_send(1, NULL, 0, RZI_LORAWAN_MSG_UNCONFIRMED), -RZI_ERR_BUSY);
	zassert_equal(rzi_lorawan_send_empty(false, 0, RZI_LORAWAN_MSG_UNCONFIRMED), -RZI_ERR_BUSY);
	k_sem_give(&overflow_callback_release);
	wait_for_count(&stats->joined, 1);
	zassert_ok(rzi_lorawan_get_prejoin_result(&result));
	zassert_equal(result.requested, expected);
	zassert_equal(result.attempted, expected);
	zassert_equal(result.errors[RZI_LORAWAN_PREJOIN_NB_TRANS], 0);
	zassert_equal(fake_period_calls, previous_calls);
	zassert_ok(stats->first_query);
	zassert_ok(stats->first_send);
	zassert_equal(stats->first_result.requested, expected);
	zassert_ok(rzi_lorawan_get_nb_trans(&count));
	zassert_equal(count, 2);
	zassert_true(fake_setting_order[RZI_LORAWAN_PREJOIN_ADR_PROFILE] <
		     fake_setting_order[RZI_LORAWAN_PREJOIN_NB_TRANS]);
	zassert_ok(rzi_lorawan_get_data_rate(&rate));
	zassert_equal(rate, RZI_LORAWAN_DR_3);
	zassert_ok(rzi_lorawan_leave());
	zassert_ok(rzi_lorawan_join());
	fake_complete_join();
	wait_for_count(&stats->joined, 2);
	zassert_equal(rzi_lorawan_get_prejoin_result(&result), -RZI_ERR_NO_DATA);
	zassert_equal(result.requested, expected);
}

ZTEST(rzi_lorawan_service, test_prejoin_partial_failure)
{
	struct rzi_lorawan_prejoin_result result;
	struct callback_stats *stats;
	uint16_t restore_rates = fake_session_rates;

	ensure_ready_and_left();
	stats = subscribe();
	zassert_ok(rzi_lorawan_set_data_rate(RZI_LORAWAN_DR_3));
	zassert_ok(rzi_lorawan_set_nb_trans(3));
	zassert_ok(rzi_lorawan_set_ping_slot_periodicity(0));
	zassert_ok(rzi_lorawan_set_class(RZI_LORAWAN_CLASS_B));
	atomic_set(&stats->inspect_prejoin, 1);
	fake_period_error = -RZI_ERR_IO;
	fake_session_rates = BIT(0);
	fake_joined_query_error = -RZI_ERR_IO;
	zassert_ok(rzi_lorawan_join());
	wait_for_count(&stats->joined, 1);
	zassert_ok(rzi_lorawan_get_prejoin_result(&result));
	zassert_ok(stats->first_query);
	zassert_equal(stats->first_send, -RZI_ERR_IO);
	zassert_equal(result.attempted, BIT(RZI_LORAWAN_PREJOIN_PING_SLOT_PERIODICITY));
	zassert_equal(result.errors[RZI_LORAWAN_PREJOIN_DATA_RATE], -RZI_ERR_INVALID);
	zassert_equal(result.errors[RZI_LORAWAN_PREJOIN_NB_TRANS], -RZI_ERR_INVALID_STATE);
	zassert_equal(result.errors[RZI_LORAWAN_PREJOIN_CLASS], -RZI_ERR_INVALID_STATE);
	zassert_equal(result.errors[RZI_LORAWAN_PREJOIN_PING_SLOT_PERIODICITY], -RZI_ERR_IO);
	zassert_equal(rzi_lorawan_send_empty(false, 0, RZI_LORAWAN_MSG_UNCONFIRMED), -RZI_ERR_IO);
	unsigned int calls = fake_period_calls;
	const struct rzi_lorawan_backend_event duplicate = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_JOINED,
	};

	fake_sink(&duplicate);
	wait_for_count(&stats->joined, 2);
	zassert_equal(fake_period_calls, calls);
	fake_joined_query_error = 0;
	fake_period_error = 0;
	fake_session_rates = restore_rates;
	zassert_ok(rzi_lorawan_leave());
	zassert_ok(rzi_lorawan_join());
	wait_for_count(&stats->joined, 3);
	zassert_equal(rzi_lorawan_get_prejoin_result(&result), -RZI_ERR_NO_DATA);
}

ZTEST(rzi_lorawan_service, test_prejoin_retry_stop_and_independent_class)
{
	struct rzi_lorawan_prejoin_result result;
	struct callback_stats *stats;
	enum rzi_lorawan_class dev_class;
	unsigned int calls = fake_period_calls;

	ensure_ready_and_left();
	stats = subscribe();
	zassert_equal(rzi_lorawan_get_prejoin_result(NULL), -RZI_ERR_INVALID);
	zassert_ok(rzi_lorawan_set_ping_slot_periodicity(7));
	zassert_ok(rzi_lorawan_set_class(RZI_LORAWAN_CLASS_B));
	zassert_ok(rzi_lorawan_set_class(RZI_LORAWAN_CLASS_C));
	fake_join_error = -RZI_ERR_BUSY;
	zassert_equal(rzi_lorawan_join(), -RZI_ERR_BUSY);
	fake_join_error = 0;
	fake_stop_error = -RZI_ERR_IO;
	zassert_equal(rzi_lorawan_stop(), -RZI_ERR_IO);
	fake_stop_error = 0;
	fake_period_error = -RZI_ERR_IO;
	fake_join_failures = 1;
	zassert_ok(rzi_lorawan_set_activation(RZI_LORAWAN_ACTIVATION_OTAA));
	zassert_ok(rzi_lorawan_join());
	wait_for_count(&stats->joined, 1);
	zassert_ok(rzi_lorawan_get_prejoin_result(&result));
	zassert_equal(fake_period_calls, calls + 1);
	zassert_equal(result.errors[RZI_LORAWAN_PREJOIN_PING_SLOT_PERIODICITY], -RZI_ERR_IO);
	zassert_equal(result.errors[RZI_LORAWAN_PREJOIN_CLASS], 0);
	zassert_ok(rzi_lorawan_get_class(&dev_class));
	zassert_equal(dev_class, RZI_LORAWAN_CLASS_C);
	fake_period_error = 0;
	zassert_ok(rzi_lorawan_leave());
	zassert_ok(rzi_lorawan_set_class(RZI_LORAWAN_CLASS_A));
	zassert_ok(rzi_lorawan_stop());
	zassert_equal(rzi_lorawan_get_prejoin_result(&result), -RZI_ERR_NOT_READY);
	zassert_ok(rzi_lorawan_init(RZI_LORAWAN_REGION_US_915));
	zassert_ok(rzi_lorawan_join());
	wait_for_count(&stats->joined, 2);
	zassert_equal(rzi_lorawan_get_prejoin_result(&result), -RZI_ERR_NO_DATA);
}

ZTEST(rzi_lorawan_service, test_reset_does_not_invalidate_queued_joined)
{
	const struct rzi_lorawan_backend_event reset = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_RESET,
	};
	struct rzi_lorawan_prejoin_result result;
	unsigned int period_calls = fake_period_calls;
	unsigned int adr_calls = fake_setting_calls[RZI_LORAWAN_PREJOIN_ADR];
	enum rzi_lorawan_data_rate before, after;
	bool adr;

	ensure_ready_and_left();
	subscribe();
	zassert_ok(rzi_lorawan_get_data_rate(&before));
	zassert_ok(rzi_lorawan_set_data_rate(RZI_LORAWAN_DR_0));
	zassert_ok(rzi_lorawan_set_adr(false));
	zassert_ok(rzi_lorawan_set_ping_slot_periodicity(0));
	zassert_ok(rzi_lorawan_set_class(RZI_LORAWAN_CLASS_B));
	fake_join_hold = true;
	zassert_ok(rzi_lorawan_join());
	hold_dispatcher();
	fake_complete_join();
	fake_sink(&reset);
	k_sem_give(&overflow_callback_release);
	wait_for_service_state(RZI_LORAWAN_STATE_JOINED);
	zassert_ok(rzi_lorawan_get_prejoin_result(&result));
	zassert_equal(result.requested, BIT(RZI_LORAWAN_PREJOIN_ADR) |
						BIT(RZI_LORAWAN_PREJOIN_PING_SLOT_PERIODICITY) |
						BIT(RZI_LORAWAN_PREJOIN_CLASS));
	zassert_equal(result.attempted, result.requested);
	zassert_equal(fake_period_calls, period_calls + 1);
	zassert_equal(fake_setting_calls[RZI_LORAWAN_PREJOIN_ADR], adr_calls + 1);
	zassert_true(fake_setting_order[RZI_LORAWAN_PREJOIN_PING_SLOT_PERIODICITY] <
		     fake_setting_order[RZI_LORAWAN_PREJOIN_CLASS]);
	zassert_ok(rzi_lorawan_get_adr(&adr));
	zassert_false(adr);
	zassert_ok(rzi_lorawan_get_data_rate(&after));
	zassert_equal(before, after);
}

ZTEST(rzi_lorawan_service, test_prejoin_reset_during_apply)
{
	struct rzi_lorawan_prejoin_result result;
	struct callback_stats *stats;
	const struct rzi_lorawan_backend_event not_joined = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_JOINED,
	};
	unsigned int calls = fake_period_calls;

	ensure_ready_and_left();
	stats = subscribe();
	fake_join_hold = true;
	zassert_ok(rzi_lorawan_set_ping_slot_periodicity(1));
	zassert_ok(rzi_lorawan_set_class(RZI_LORAWAN_CLASS_B));
	zassert_ok(rzi_lorawan_join());
	fake_sink(&not_joined);
	k_sleep(K_MSEC(20));
	zassert_equal(atomic_get(&stats->joined), 0);
	zassert_equal(fake_period_calls, calls);
	fake_reset_on_period = true;
	fake_complete_join();
	wait_for_service_state(RZI_LORAWAN_STATE_JOINED);
	zassert_equal(fake_period_calls, calls + 1);
	zassert_ok(rzi_lorawan_get_prejoin_result(&result));
	zassert_ok(rzi_lorawan_leave());
	zassert_ok(rzi_lorawan_join());
	fake_complete_join();
	wait_for_count(&stats->joined, 2);
	zassert_equal(fake_period_calls, calls + 1);
}

#else
ZTEST(rzi_lorawan_service, test_backend_without_prejoin)
{
	struct rzi_lorawan_prejoin_result snapshot = {.requested = UINT32_MAX};

	ensure_ready_and_left();
	zassert_equal(rzi_lorawan_get_prejoin_result(&snapshot), -RZI_ERR_NOT_SUPPORTED);
	zassert_equal(snapshot.requested, UINT32_MAX);
	zassert_equal(rzi_lorawan_set_nb_trans(2), -RZI_ERR_NOT_JOINED);
	zassert_ok(rzi_lorawan_deinit());
}
#endif

ZTEST(rzi_lorawan_service, test_pending_states_merge_without_losing_request_results)
{
	struct rzi_lorawan_backend_event state = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_CLASS_B_STATUS,
		.payload.notification.event.class_b_status.status = RZI_LORAWAN_CLASS_B_ACTIVE,
		.payload.notification.event.missed_events = 2,
	};
	struct rzi_lorawan_backend_event result = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_LINK_CHECK,
	};
	struct rzi_lorawan_event_stats before, after;
	struct callback_stats *stats;

	ensure_ready_and_left();
	stats = subscribe();
	hold_dispatcher();
	zassert_ok(rzi_lorawan_get_event_stats(&before));
	fake_sink(&state);
	fake_sink(&result);
	state.payload.notification.event.class_b_status.status = RZI_LORAWAN_CLASS_B_IDLE;
	state.payload.notification.event.missed_events = 3;
	fake_sink(&state);
	result.payload.notification.event.link_check = (struct rzi_lorawan_link_check_result){
		.status = RZI_LORAWAN_EVENT_MAC_REQUEST_ANSWERED,
		.demod_margin = 10,
		.gateway_count = 2,
	};
	fake_sink(&result);
	state.payload.notification.event.type = RZI_LORAWAN_EVENT_REGIONAL_DUTY_CYCLE;
	state.payload.notification.event.missed_events = 0;
	for (size_t i = 0; i < 258; ++i) {
		state.payload.notification.event.regional_duty_cycle.status = i % 2;
		fake_sink(&state);
	}
	result.payload.notification.event.type = RZI_LORAWAN_EVENT_ERROR;
	result.payload.notification.event.error = -RZI_ERR_IO;
	fake_sink(&result);
	result.payload.notification.event.error = -RZI_ERR_INVALID;
	fake_sink(&result);
	k_sem_give(&overflow_callback_release);

	wait_for_count(&stats->errors, 3);
	zassert_equal(atomic_get(&stats->last_error), -RZI_ERR_INVALID);
	zassert_equal(atomic_get(&stats->link_check_unanswered), 1);
	zassert_equal(atomic_get(&stats->link_checks), 1);
	zassert_equal(atomic_get(&stats->class_b), 1);
	zassert_equal(atomic_get(&stats->last_class_b_state), RZI_LORAWAN_CLASS_B_IDLE);
	zassert_equal(atomic_get(&stats->class_b_missed), 6);
	zassert_equal(atomic_get(&stats->duty_events), 1);
	zassert_equal(atomic_get(&stats->duty_cycle), 1);
	zassert_equal(atomic_get(&stats->duty_missed), UINT8_MAX);
	zassert_ok(rzi_lorawan_get_event_stats(&after));
	zassert_equal(after.queue_drops, before.queue_drops);
}

ZTEST(rzi_lorawan_service, test_queued_txdone_does_not_block_an_idle_backend)
{
	const uint8_t payload[] = {0x12, 0x34};
	struct callback_stats *stats;

	ensure_ready_and_left();
	stats = subscribe();
	zassert_ok(rzi_lorawan_join());
	wait_for_count(&stats->joined, 1);
	hold_dispatcher();
	zassert_ok(rzi_lorawan_send(10, payload, sizeof(payload), RZI_LORAWAN_MSG_UNCONFIRMED));
	zassert_ok(rzi_lorawan_send_empty(false, 0, RZI_LORAWAN_MSG_CONFIRMED));
	zassert_ok(rzi_lorawan_send(10, payload, sizeof(payload), RZI_LORAWAN_MSG_UNCONFIRMED));
	k_sem_give(&overflow_callback_release);

	wait_for_count(&stats->uplink, 3);
	zassert_equal(atomic_get(&stats->last_tx_status), RZI_LORAWAN_EVENT_TXDONE_SENT);
}

ZTEST(rzi_lorawan_service, test_usp_full_queue_retains_tx_done_and_reports_dropped_reset)
{
	const uint8_t payload[] = {0x12, 0x34};
	struct rzi_lorawan_event_stats before, after;
	struct callback_stats *stats;
	uint32_t mask;
	bool busy;

	ensure_ready_and_left();
	stats = subscribe();
	zassert_ok(rzi_lorawan_join());
	wait_for_count(&stats->joined, 1);
	hold_dispatcher();
	zassert_ok(rzi_lorawan_get_event_stats(&before));
	fill_dispatcher_queue();
	zassert_ok(rzi_lorawan_send(10, payload, sizeof(payload), RZI_LORAWAN_MSG_UNCONFIRMED));
	zassert_ok(rzi_lorawan_is_busy(&busy));
	/* The modem completed, although dispatch is blocked. */
	zassert_false(busy);
	const struct rzi_lorawan_backend_event reset = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_RESET,
		.payload.notification.event.reset.count = 7,
	};
	fake_sink(&reset);
	fake_sink(&reset);
	k_sem_give(&overflow_callback_release);
	wait_for_count(&stats->uplink, 1);
	wait_for_count(&stats->modem_resets, 7);
	wait_for_count(&stats->errors, 2);
	zassert_ok(rzi_lorawan_get_dropped_event_mask(&mask));
	zassert_equal(mask, BIT(RZI_LORAWAN_EVENT_RESET));
	zassert_ok(rzi_lorawan_get_event_stats(&after));
	zassert_equal(after.queue_drops, before.queue_drops + 1);
	zassert_ok(rzi_lorawan_get_dropped_event_mask(&mask));
	zassert_equal(mask, 0U);
	zassert_equal(atomic_get(&stats->last_error), -RZI_ERR_OVERFLOW);
	zassert_equal(atomic_get(&stats->uplink), 1);
	zassert_ok(rzi_lorawan_send_empty(false, 0, RZI_LORAWAN_MSG_CONFIRMED));
	wait_for_count(&stats->uplink, 2);
}

ZTEST(rzi_lorawan_service, test_usp_stale_reset_preserves_pending_join)
{
	const struct rzi_lorawan_backend_event reset = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_RESET,
	};
	const struct rzi_lorawan_backend_event marker = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_ERROR,
		.payload.notification.event.error = -RZI_ERR_IO,
	};
	struct callback_stats *stats;
	enum rzi_lorawan_state state;
	const uint8_t dev_eui[8] = {0x12};

	ensure_ready_and_left();
	stats = subscribe();
	fake_join_hold = true;
	hold_dispatcher();
	/* RESET notifications must not change the pending join. */
	fake_sink(&reset);
	fake_sink(&reset);
	zassert_ok(rzi_lorawan_join());
	k_sem_give(&overflow_callback_release);
	fake_sink(&marker);
	wait_for_count(&stats->errors, 2);
	zassert_ok(rzi_lorawan_get_state(&state));
	zassert_equal(state, RZI_LORAWAN_STATE_NOT_JOINED);
	zassert_equal(rzi_lorawan_set_dev_eui(dev_eui, sizeof(dev_eui)), -RZI_ERR_BUSY);
	zassert_ok(rzi_lorawan_leave());
	zassert_equal(fake_leave_calls, 1);
}

ZTEST(rzi_lorawan_service, test_usp_joined_survives_full_callback_queue)
{
	struct callback_stats *stats;
	enum rzi_lorawan_state state;
	const uint8_t dev_eui[8] = {0x12};

	ensure_ready_and_left();
	stats = subscribe();
	fake_join_hold = true;
	zassert_ok(rzi_lorawan_join());
	hold_dispatcher();
	fill_dispatcher_queue();
	fake_complete_join();
	k_sem_give(&overflow_callback_release);

	wait_for_count(&stats->joined, 1);
	zassert_ok(rzi_lorawan_get_state(&state));
	zassert_equal(state, RZI_LORAWAN_STATE_JOINED);
	zassert_ok(rzi_lorawan_set_dev_eui(dev_eui, sizeof(dev_eui)));
	{
		uint32_t mask;

		zassert_ok(rzi_lorawan_get_dropped_event_mask(&mask));
		zassert_equal(mask, 0U);
	}
}

ZTEST(rzi_lorawan_service, test_queued_joinfail_is_discarded_after_leave_and_rejoin)
{
	struct callback_stats *stats;

	ensure_ready_and_left();
	stats = subscribe();
	fake_join_hold = true;
	zassert_ok(rzi_lorawan_join());
	hold_dispatcher();
	fake_sink(&(struct rzi_lorawan_backend_event){
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_JOINFAIL,
	});
	/* Cancellation must not wait for an unrelated application callback. */
	zassert_ok(rzi_lorawan_leave());
	zassert_ok(rzi_lorawan_join());
	fake_complete_join();
	k_sem_give(&overflow_callback_release);
	wait_for_count(&stats->joined, 1);
	zassert_equal(atomic_get(&stats->join_attempt_failed), 0);
}

ZTEST(rzi_lorawan_service, test_usp_stale_joined_is_discarded_after_leave_and_rejoin)
{
	struct callback_stats *stats;
	enum rzi_lorawan_state state;

	ensure_ready_and_left();
	stats = subscribe();
	fake_join_hold = true;
	zassert_ok(rzi_lorawan_join());
	hold_dispatcher();
	fake_complete_join();
	atomic_set(&stats->rejoin_after_blocker, 1);
	k_sem_give(&overflow_callback_release);

	/* The old JOINED was still queued when leave ended that session. */
	wait_for_count(&stats->joined, 1);
	zassert_equal(fake_leave_calls, 1);
	k_sleep(K_MSEC(20));
	zassert_equal(atomic_get(&stats->joined), 1);
	zassert_ok(rzi_lorawan_get_state(&state));
	zassert_equal(state, RZI_LORAWAN_STATE_JOINED);
}

ZTEST(rzi_lorawan_service, test_usp_busy_and_empty_uplink)
{
	struct callback_stats *stats;
	const uint8_t payload[] = {0x12, 0x34};
	bool busy = true;
	bool joined;

	ensure_ready_and_left();
	stats = subscribe();
	zassert_equal(rzi_lorawan_send_empty(false, 0, RZI_LORAWAN_MSG_UNCONFIRMED),
		      -RZI_ERR_NOT_JOINED);
	zassert_ok(rzi_lorawan_join());
	wait_for_count(&stats->joined, 1);

	fake_tx_hold = true;
	zassert_ok(rzi_lorawan_is_busy(&busy));
	zassert_false(busy);
	zassert_ok(rzi_lorawan_send(10, payload, sizeof(payload), RZI_LORAWAN_MSG_UNCONFIRMED));
	zassert_ok(rzi_lorawan_is_busy(&busy));
	zassert_true(busy);
	zassert_equal(rzi_lorawan_leave(), -RZI_ERR_BUSY);
	zassert_equal(rzi_lorawan_join(), -RZI_ERR_BUSY);
	zassert_equal(rzi_lorawan_send_empty(true, 20, RZI_LORAWAN_MSG_UNCONFIRMED), -RZI_ERR_BUSY);
	zassert_equal(rzi_lorawan_send(10, payload, sizeof(payload), RZI_LORAWAN_MSG_CONFIRMED),
		      -RZI_ERR_BUSY);
	fake_complete_tx();
	wait_for_count(&stats->uplink, 1);
	zassert_ok(rzi_lorawan_is_busy(&busy));
	zassert_false(busy);
	fake_tx_hold = false;

	zassert_equal(rzi_lorawan_send_empty(true, 0, RZI_LORAWAN_MSG_UNCONFIRMED),
		      -RZI_ERR_INVALID);
	zassert_ok(rzi_lorawan_send_empty(true, 20, RZI_LORAWAN_MSG_CONFIRMED));
	wait_for_count(&stats->uplink, 2);
	zassert_ok(rzi_lorawan_leave());
	zassert_ok(rzi_lorawan_is_joined(&joined));
	zassert_false(joined);
}

ZTEST(rzi_lorawan_service, test_usp_join_backoff_query_contract)
{
	uint32_t remaining_s = UINT32_MAX;

	ensure_ready_and_left();
	zassert_equal(rzi_lorawan_get_join_backoff(NULL), -RZI_ERR_INVALID);

	/* Querying before join is valid; zero and nonzero values pass through. */
	fake_join_backoff_s = 123;
	zassert_ok(rzi_lorawan_get_join_backoff(&remaining_s));
	zassert_equal(remaining_s, 123U);
	fake_join_backoff_s = 0;
	zassert_ok(rzi_lorawan_get_join_backoff(&remaining_s));
	zassert_equal(remaining_s, 0U);

	/* A failed query must not turn an unavailable value into a zero delay. */
	remaining_s = 456;
	fake_join_backoff_error = -RZI_ERR_IO;
	zassert_equal(rzi_lorawan_get_join_backoff(&remaining_s), -RZI_ERR_IO);
	zassert_equal(remaining_s, 456U);
	fake_join_backoff_error = 0;
}

ZTEST(rzi_lorawan_service, test_usp_link_controls)
{
	struct callback_stats *stats;
	uint8_t distribution[RZI_LORAWAN_DR_DISTRIBUTION_LENGTH] = {0};
	enum rzi_lorawan_adr_profile profile;
	uint8_t nb_trans = 0;
	int32_t budget;
	bool flag;
	struct rzi_lorawan_csma_params csma;

	ensure_ready_and_left();
	stats = subscribe();
	zassert_equal(rzi_lorawan_set_adr_profile(RZI_LORAWAN_ADR_MOBILE_LOW_POWER, NULL),
		      IS_ENABLED(CONFIG_TEST_LORAWAN_PREJOIN) ? 0 : -RZI_ERR_NOT_JOINED);
	zassert_ok(rzi_lorawan_join());
	wait_for_count(&stats->joined, 1);

	zassert_equal(rzi_lorawan_set_adr_profile(RZI_LORAWAN_ADR_CUSTOM, NULL), -RZI_ERR_INVALID);
	distribution[3] = 16;
	zassert_equal(rzi_lorawan_set_adr_profile(RZI_LORAWAN_ADR_CUSTOM, distribution),
		      -RZI_ERR_INVALID);
	zassert_equal(rzi_lorawan_set_adr_profile((enum rzi_lorawan_adr_profile)4, NULL),
		      -RZI_ERR_INVALID);
	zassert_ok(rzi_lorawan_set_adr_profile(RZI_LORAWAN_ADR_NETWORK, NULL));
	zassert_ok(rzi_lorawan_get_adr_profile(&profile));
	zassert_equal(profile, RZI_LORAWAN_ADR_NETWORK);
	zassert_ok(rzi_lorawan_get_adr(&flag));
	zassert_true(flag);

	/* NbTrans belongs to the network while ADR is network-controlled. */
	zassert_equal(rzi_lorawan_set_nb_trans(16), -RZI_ERR_INVALID);
	zassert_equal(rzi_lorawan_set_nb_trans(3), -RZI_ERR_INVALID);
	zassert_ok(rzi_lorawan_set_adr_profile(RZI_LORAWAN_ADR_MOBILE_LONG_RANGE, NULL));
	zassert_ok(rzi_lorawan_set_nb_trans(3));
	zassert_ok(rzi_lorawan_get_nb_trans(&nb_trans));
	zassert_equal(nb_trans, 3);

	/* Controls the fake (like a build without them) does not provide. */
	zassert_equal(rzi_lorawan_set_adr_ack(1, 32), -RZI_ERR_INVALID);
	zassert_equal(rzi_lorawan_set_adr_ack(64, 32), -RZI_ERR_NOT_SUPPORTED);
	zassert_equal(rzi_lorawan_get_duty_cycle_status(&budget), -RZI_ERR_NOT_SUPPORTED);
	zassert_equal(rzi_lorawan_get_csma(&flag), -RZI_ERR_NOT_SUPPORTED);
	zassert_equal(rzi_lorawan_get_csma_params(&csma), -RZI_ERR_NOT_SUPPORTED);
	zassert_equal(rzi_lorawan_set_crystal_error(30), -RZI_ERR_NOT_SUPPORTED);
}

ZTEST(rzi_lorawan_service, test_usp_status_events)
{
	struct callback_stats *stats;
	const struct rzi_lorawan_backend_event limited = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_REGIONAL_DUTY_CYCLE,
		.payload.notification.event.regional_duty_cycle.status = true,
	};
	const struct rzi_lorawan_backend_event no_downlink = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_NO_DOWNLINK_THRESHOLD,
		.payload.notification.event.no_downlink.status =
			RZI_LORAWAN_EVENT_NO_RX_THRESHOLD_USER_THRESHOLD,
	};
	const struct rzi_lorawan_backend_event dropped = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_ERROR,
		.payload.notification.event.error = -RZI_ERR_OVERFLOW,
	};

	struct rzi_lorawan_backend_event test_status = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_TEST_MODE,
	};

	ensure_ready_and_left();
	stats = subscribe();
	fake_sink(&limited);
	fake_sink(&no_downlink);
	fake_sink(&dropped);
	wait_for_count(&stats->errors, 1);
	zassert_equal(atomic_get(&stats->duty_cycle), 1);
	zassert_equal(atomic_get(&stats->no_downlink),
		      RZI_LORAWAN_EVENT_NO_RX_THRESHOLD_USER_THRESHOLD);
	zassert_equal(atomic_get(&stats->last_error), -RZI_ERR_OVERFLOW);

	test_status.payload.notification.event.test_mode_status.status =
		RZI_LORAWAN_EVENT_TEST_MODE_TX_DONE;
	fake_sink(&test_status);
	wait_for_count(&stats->test_mode_statuses, 1);
	zassert_equal(atomic_get(&stats->last_test_mode_status),
		      RZI_LORAWAN_EVENT_TEST_MODE_TX_DONE);
	test_status.payload.notification.event.test_mode_status.status =
		RZI_LORAWAN_EVENT_TEST_MODE_TX_COMPLETED;
	fake_sink(&test_status);
	wait_for_count(&stats->test_mode_statuses, 2);
	zassert_equal(atomic_get(&stats->last_test_mode_status),
		      RZI_LORAWAN_EVENT_TEST_MODE_TX_COMPLETED);
}

static void assert_all_channels(void)
{
	const uint16_t all[RZI_LORAWAN_CHANNEL_MASK_WORDS] = {0xffff, 0xffff, 0xffff,
							      0xffff, 0x00ff, 0};
	uint16_t mask[RZI_LORAWAN_CHANNEL_MASK_WORDS];

	zassert_ok(rzi_lorawan_get_channel_mask(mask, ARRAY_SIZE(mask)));
	zassert_mem_equal(mask, all, sizeof(all));
}

static void join_and_stop(void)
{
	fake_join_failures = -1;
	zassert_ok(rzi_lorawan_join());
	zassert_equal(rzi_lorawan_set_sub_band(1), -RZI_ERR_BUSY);
	zassert_ok(rzi_lorawan_leave());
	fake_join_failures = 0;
}

ZTEST(rzi_lorawan_service, test_usp_channel_mask_reaches_the_join)
{
	const uint16_t fsb2[RZI_LORAWAN_CHANNEL_MASK_WORDS] = {0xff00, 0, 0, 0, 0x0002, 0};
	uint16_t mask[RZI_LORAWAN_CHANNEL_MASK_WORDS] = {0};
	uint32_t frequency_hz = 1;
	uint8_t sub_band = 9;

	ensure_ready_and_left();
	assert_all_channels();
	zassert_ok(rzi_lorawan_get_sub_band(&sub_band));
	zassert_equal(sub_band, 0);
	zassert_ok(rzi_lorawan_get_fixed_channel(&frequency_hz));
	zassert_equal(frequency_hz, 0);

	zassert_equal(rzi_lorawan_set_channel_mask(mask, ARRAY_SIZE(mask)), -RZI_ERR_INVALID);
	mask[4] = BIT(8); /* channel 72 does not exist */
	zassert_equal(rzi_lorawan_set_channel_mask(mask, ARRAY_SIZE(mask)), -RZI_ERR_INVALID);
	mask[4] = 0x0001;
	zassert_equal(rzi_lorawan_set_channel_mask(mask, 4), -RZI_ERR_INVALID);
	zassert_equal(rzi_lorawan_get_channel_mask(mask, 4), -RZI_ERR_INVALID);
	zassert_equal(rzi_lorawan_set_sub_band(9), -RZI_ERR_INVALID);
	zassert_equal(rzi_lorawan_set_fixed_channel(902400000U), -RZI_ERR_INVALID);

	/* FSB 2: channels 8-15 and 65. */
	zassert_ok(rzi_lorawan_set_sub_band(2));
	zassert_ok(rzi_lorawan_get_channel_mask(mask, ARRAY_SIZE(mask)));
	zassert_mem_equal(mask, fsb2, sizeof(fsb2));
	zassert_ok(rzi_lorawan_get_sub_band(&sub_band));
	zassert_equal(sub_band, 2);
	join_and_stop();
	zassert_true(fake_last_join.channel_mask_set);
	zassert_mem_equal(fake_last_join.channel_mask, fsb2, sizeof(fsb2));

	zassert_ok(rzi_lorawan_set_fixed_channel(902300000U + 10U * 200000U));
	zassert_ok(rzi_lorawan_get_fixed_channel(&frequency_hz));
	zassert_equal(frequency_hz, 904300000U);
	zassert_equal(rzi_lorawan_get_sub_band(&sub_band), -RZI_ERR_NO_DATA);
	zassert_ok(rzi_lorawan_set_fixed_channel(903000000U + 3U * 1600000U));
	zassert_ok(rzi_lorawan_get_channel_mask(mask, ARRAY_SIZE(mask)));
	zassert_equal(mask[0], 0);
	zassert_equal(mask[4], BIT(3));
	zassert_ok(rzi_lorawan_get_fixed_channel(&frequency_hz));
	zassert_equal(frequency_hz, 907800000U);

	/* Zero, or a mask with every channel, lifts the restriction. */
	zassert_ok(rzi_lorawan_set_fixed_channel(0));
	assert_all_channels();
	join_and_stop();
	zassert_false(fake_last_join.channel_mask_set);
	zassert_ok(rzi_lorawan_set_sub_band(5));
	zassert_ok(rzi_lorawan_get_channel_mask(mask, ARRAY_SIZE(mask)));
	memset(mask, 0xff, 8);
	mask[4] = 0x00ff;
	zassert_ok(rzi_lorawan_set_channel_mask(mask, 5));
	join_and_stop();
	zassert_false(fake_last_join.channel_mask_set);
}

#if defined(CONFIG_RZI_POWER)
/* Force a scheduling point while a caller is acquiring its PM reference. */
int __real_rzi_power_lock_get(enum rzi_power_lock lock);
int __wrap_rzi_power_lock_get(enum rzi_power_lock lock)
{
	k_sleep(K_TICKS(1));
	return __real_rzi_power_lock_get(lock);
}

static K_THREAD_STACK_ARRAY_DEFINE(class_stacks, 2, 2048);
static struct k_thread class_threads[2];
K_SEM_DEFINE(class_start, 0, 2);

static void class_worker(void *unused1, void *unused2, void *unused3)
{
	ARG_UNUSED(unused1);
	ARG_UNUSED(unused2);
	ARG_UNUSED(unused3);
	k_sem_take(&class_start, K_FOREVER);
	rzi_lorawan_note_class(RZI_LORAWAN_CLASS_C);
}

ZTEST(rzi_lorawan_service, test_power_class_c_concurrent_notes)
{
	uint32_t lock_mask;

	rzi_lorawan_note_class(RZI_LORAWAN_CLASS_A);
	for (size_t i = 0; i < ARRAY_SIZE(class_threads); ++i) {
		k_thread_create(&class_threads[i], class_stacks[i],
				K_THREAD_STACK_SIZEOF(class_stacks[i]), class_worker, NULL, NULL,
				NULL, K_PRIO_PREEMPT(0), 0, K_NO_WAIT);
	}
	k_sem_give(&class_start);
	k_sem_give(&class_start);
	for (size_t i = 0; i < ARRAY_SIZE(class_threads); ++i) {
		zassert_ok(k_thread_join(&class_threads[i], K_SECONDS(1)));
	}
	zassert_ok(rzi_power_get_lock_mask(&lock_mask));
	zassert_true((lock_mask & BIT(RZI_POWER_LOCK_LORAWAN)) != 0U);
	rzi_lorawan_note_class(RZI_LORAWAN_CLASS_A);
	zassert_ok(rzi_power_get_lock_mask(&lock_mask));
	zassert_equal(lock_mask & BIT(RZI_POWER_LOCK_LORAWAN), 0U);
	zassert_equal(rzi_power_lock_put(RZI_POWER_LOCK_LORAWAN), -RZI_ERR_INVALID);
}
#endif

ZTEST_SUITE(rzi_lorawan_service, NULL, NULL, NULL, unsubscribe_after, NULL);
