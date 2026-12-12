/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/ztest.h>

#include <rzi/lorawan/lorawan.h>

#include "lorawan_service.h"

extern int fake_stop_calls;
extern int fake_stop_error;
extern int fake_deinit_calls;
extern int fake_deinit_error;
extern bool fake_start_error_event;

struct callback_stats {
	atomic_t joined;
	atomic_t try_stop;
	atomic_t stop_result;
};

static void on_event(const struct rzi_lorawan_event *event, void *user_data)
{
	struct callback_stats *stats = user_data;

	if (event->type == RZI_LORAWAN_EVENT_JOINED) {
		atomic_inc(&stats->joined);
		if (atomic_cas(&stats->try_stop, 1, 0)) {
			atomic_set(&stats->stop_result, rzi_lorawan_stop());
		}
	}
}

static void wait_for_state(enum rzi_lorawan_state expected)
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

static void wait_for_count(const atomic_t *value, atomic_val_t expected)
{
	int64_t deadline = k_uptime_get() + 1000;

	while (atomic_get(value) < expected && k_uptime_get() < deadline) {
		k_sleep(K_MSEC(1));
	}
	zassert_equal(atomic_get(value), expected);
}

ZTEST(rzi_lorawan_lifecycle, test_stop_restart_and_deinit_contract)
{
	struct callback_stats stats = {0};
	const struct rzi_lorawan_callbacks callbacks = {
		.on_event = on_event,
		.user_data = &stats,
	};

	fake_stop_calls = 0;
	fake_deinit_calls = 0;
	zassert_ok(rzi_lorawan_set_join_backoff_bypass(true));
	zassert_ok(rzi_lorawan_register_callbacks(&callbacks));
	atomic_set(&stats.try_stop, 1);
	zassert_ok(rzi_lorawan_init(RZI_LORAWAN_REGION_US_915));
	/* init() blocks until the backend is configured. */
	wait_for_state(RZI_LORAWAN_STATE_NOT_JOINED);
	zassert_ok(rzi_lorawan_join());
	wait_for_count(&stats.joined, 1);
	zassert_equal(atomic_get(&stats.stop_result), -RZI_ERR_DENIED);

	fake_stop_error = -RZI_ERR_BUSY;
	zassert_equal(rzi_lorawan_stop(), -RZI_ERR_BUSY);
	zassert_equal(fake_stop_calls, 1);
	wait_for_state(RZI_LORAWAN_STATE_JOINED);

	fake_stop_error = 0;
	zassert_ok(rzi_lorawan_stop());
	zassert_equal(fake_stop_calls, 2);
	wait_for_state(RZI_LORAWAN_STATE_NOT_READY);
	zassert_ok(rzi_lorawan_stop());
	zassert_equal(fake_stop_calls, 2);

	zassert_ok(rzi_lorawan_init(RZI_LORAWAN_REGION_US_915));
	wait_for_state(RZI_LORAWAN_STATE_NOT_JOINED);
	fake_deinit_error = -RZI_ERR_IO;
	zassert_equal(rzi_lorawan_deinit(), -RZI_ERR_IO);
	zassert_equal(fake_stop_calls, 3);
	zassert_equal(fake_deinit_calls, 1);
	wait_for_state(RZI_LORAWAN_STATE_NOT_READY);

	fake_deinit_error = 0;
	zassert_ok(rzi_lorawan_deinit());
	zassert_equal(fake_stop_calls, 3);
	zassert_equal(fake_deinit_calls, 2);

	zassert_ok(rzi_lorawan_init(RZI_LORAWAN_REGION_US_915));
	wait_for_state(RZI_LORAWAN_STATE_NOT_JOINED);
	zassert_ok(rzi_lorawan_deinit());

	zassert_ok(rzi_lorawan_register_callbacks(&callbacks));
	fake_start_error_event = true;
	/* A startup error fails init() and releases the backend for a retry. */
	zassert_equal(rzi_lorawan_init(RZI_LORAWAN_REGION_US_915), -RZI_ERR_IO);
	wait_for_state(RZI_LORAWAN_STATE_NOT_READY);
	zassert_ok(rzi_lorawan_set_region(RZI_LORAWAN_REGION_US_915));
	fake_start_error_event = false;
	zassert_ok(rzi_lorawan_init(RZI_LORAWAN_REGION_US_915));
	wait_for_state(RZI_LORAWAN_STATE_NOT_JOINED);
	zassert_ok(rzi_lorawan_deinit());
}

static K_SEM_DEFINE(join_callback_entered, 0, 1);
static K_SEM_DEFINE(service_stopped, 0, 1);
static atomic_t txdone_count;

static void signal_stopped(void)
{
	k_sem_give(&service_stopped);
}

RZI_LORAWAN_SERVICE_DEFINE(drain_test_service) = {
	.on_stopped = signal_stopped,
};

static void on_drain_event(const struct rzi_lorawan_event *event, void *user_data)
{
	enum rzi_lorawan_region region;

	ARG_UNUSED(user_data);
	if (event->type == RZI_LORAWAN_EVENT_JOINED) {
		k_sem_give(&join_callback_entered);
		/* Stop must reach the service hook while this callback is still running. */
		zassert_ok(k_sem_take(&service_stopped, K_SECONDS(1)));
		zassert_ok(rzi_lorawan_get_region(&region));
		zassert_equal(region, RZI_LORAWAN_REGION_US_915);
	} else if (event->type == RZI_LORAWAN_EVENT_TXDONE) {
		atomic_inc(&txdone_count);
	}
}

ZTEST(rzi_lorawan_lifecycle, test_stop_drains_queued_tx_while_join_callback_runs)
{
	const struct rzi_lorawan_callbacks callbacks = {.on_event = on_drain_event};

	k_sem_reset(&service_stopped);
	atomic_clear(&txdone_count);
	zassert_ok(rzi_lorawan_set_join_backoff_bypass(true));
	zassert_ok(rzi_lorawan_register_callbacks(&callbacks));
	zassert_ok(rzi_lorawan_init(RZI_LORAWAN_REGION_US_915));
	zassert_ok(rzi_lorawan_join());
	zassert_ok(k_sem_take(&join_callback_entered, K_SECONDS(1)));
	/* Subscriber updates must remain possible during delivery of a snapshot. */
	zassert_ok(rzi_lorawan_unregister_callbacks(&callbacks));
	zassert_ok(rzi_lorawan_register_callbacks(&callbacks));
	zassert_ok(rzi_lorawan_send_empty(false, 0, RZI_LORAWAN_MSG_UNCONFIRMED));
	zassert_equal(atomic_get(&txdone_count), 0);
	zassert_ok(rzi_lorawan_stop());
	zassert_equal(atomic_get(&txdone_count), 1);
	zassert_ok(rzi_lorawan_deinit());
}

ZTEST_SUITE(rzi_lorawan_lifecycle, NULL, NULL, NULL, NULL, NULL);
