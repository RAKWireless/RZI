/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/ztest.h>

#include <rzi/init.h>
#include <rzi/lorawan/lorawan.h>

extern bool fake_join_hold;
extern bool fake_start_error_event;

struct callback_stats {
	atomic_t joined;
	atomic_t try_leave;
	atomic_t leave_result;
};

static void on_event(const struct rzi_lorawan_event *event, void *user_data)
{
	struct callback_stats *stats = user_data;

	if (event->type == RZI_LORAWAN_EVENT_JOINED) {
		atomic_inc(&stats->joined);
		if (atomic_cas(&stats->try_leave, 1, 0)) {
			atomic_set(&stats->leave_result, rzi_lorawan_leave());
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

ZTEST(rzi_lorawan_lifecycle, test_resident_service_and_region_windows)
{
	struct callback_stats stats = {0};
	const struct rzi_lorawan_callbacks callbacks = {
		.on_event = on_event,
		.user_data = &stats,
	};
	enum rzi_lorawan_region region;

	zassert_ok(rzi_lorawan_register_callbacks(&callbacks));
	fake_start_error_event = true;
	zassert_equal(rzi_init(), -RZI_ERR_IO);
	wait_for_state(RZI_LORAWAN_STATE_NOT_READY);
	zassert_equal(rzi_lorawan_set_region(RZI_LORAWAN_REGION_US_915), -RZI_ERR_NOT_READY);
	fake_start_error_event = false;
	zassert_ok(rzi_init());
	zassert_ok(rzi_lorawan_set_region(RZI_LORAWAN_REGION_US_915));

	fake_join_hold = true;
	zassert_ok(rzi_lorawan_join());
	zassert_equal(rzi_lorawan_set_region(RZI_LORAWAN_REGION_EU_868), -RZI_ERR_BUSY);
	zassert_ok(rzi_lorawan_leave());
	fake_join_hold = false;
	zassert_ok(rzi_lorawan_join());
	wait_for_count(&stats.joined, 1);
	zassert_ok(rzi_init());
	wait_for_state(RZI_LORAWAN_STATE_JOINED);
	zassert_equal(rzi_lorawan_set_region(RZI_LORAWAN_REGION_EU_868), -RZI_ERR_BUSY);
	zassert_ok(rzi_lorawan_get_region(&region));
	zassert_equal(region, RZI_LORAWAN_REGION_US_915);
	zassert_ok(rzi_lorawan_leave());
	zassert_ok(rzi_lorawan_set_region(RZI_LORAWAN_REGION_EU_868));
	wait_for_state(RZI_LORAWAN_STATE_NOT_JOINED);

	atomic_set(&stats.try_leave, 1);
	zassert_ok(rzi_lorawan_join());
	wait_for_count(&stats.joined, 2);
	wait_for_state(RZI_LORAWAN_STATE_NOT_JOINED);
	zassert_ok(atomic_get(&stats.leave_result));
	zassert_ok(rzi_lorawan_unregister_callbacks(&callbacks));
}

ZTEST_SUITE(rzi_lorawan_lifecycle, NULL, NULL, NULL, NULL, NULL);
