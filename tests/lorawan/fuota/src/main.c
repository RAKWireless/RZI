/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/ztest.h>

#include <rzi/init.h>
#include <rzi/lorawan/fuota.h>
#include <rzi/lorawan/lorawan.h>

#include "backend/lorawan_backend.h"

K_SEM_DEFINE(fuota_sem, 0, 8);
static K_SEM_DEFINE(callback_release, 0, 1);
static K_SEM_DEFINE(keepalive, 0, 1);

struct fuota_stats {
	atomic_t state;
	atomic_t complete;
	atomic_t wait_result;
};

static rzi_lorawan_event_sink_t fake_sink;
static bool session_joined;
static atomic_t clock_sync_calls;
static uint8_t fake_image[] = {0x11, 0x22, 0x33, 0x44};

static int fake_init(enum rzi_lorawan_region region, rzi_lorawan_event_sink_t event_sink)
{
	ARG_UNUSED(region);
	session_joined = false;
	fake_sink = event_sink;
	return 0;
}

static int fake_join(const struct rzi_lorawan_join_config *config)
{
	const struct rzi_lorawan_backend_event event = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_JOINED,
	};

	ARG_UNUSED(config);
	session_joined = true;
	fake_sink(&event);
	return 0;
}

static int fake_leave(void)
{
	session_joined = false;
	return 0;
}

static int fake_send(uint8_t port, const uint8_t *data, size_t size,
		     enum rzi_lorawan_message_type type)
{
	ARG_UNUSED(port);
	ARG_UNUSED(data);
	ARG_UNUSED(size);
	ARG_UNUSED(type);
	k_sem_give(&keepalive);
	return 0;
}

static int fake_set_class(enum rzi_lorawan_class device_class)
{
	return device_class == RZI_LORAWAN_CLASS_C ? 0 : -RZI_ERR_NOT_SUPPORTED;
}

static int fake_is_joined(bool *joined)
{
	*joined = session_joined;
	return 0;
}

static int fake_start_clock_sync(void)
{
	atomic_inc(&clock_sync_calls);
	return 0;
}

static int fake_get_image_size(size_t *size)
{
	*size = sizeof(fake_image);
	return 0;
}

static int fake_read_image(uint32_t offset, uint8_t *buffer, size_t size)
{
	if (offset + size > sizeof(fake_image)) {
		return -RZI_ERR_INVALID;
	}
	memcpy(buffer, &fake_image[offset], size);
	return 0;
}

static int fake_reboot(void)
{
	return -RZI_ERR_IO;
}

static const struct rzi_lorawan_fuota_ops fake_fuota_ops = {
	.start_clock_sync = fake_start_clock_sync,
	.get_image_size = fake_get_image_size,
	.read_image = fake_read_image,
	.reboot = fake_reboot,
};

static int fake_is_busy(bool *busy)
{
	*busy = false;
	return 0;
}

const struct rzi_lorawan_backend_api rzi_lorawan_backend = {
	.capabilities = RZI_LORAWAN_CAP_CLASS_C | RZI_LORAWAN_CAP_FUOTA,
	.base.init = fake_init,
	.base.join = fake_join,
	.base.leave = fake_leave,
	.base.send = fake_send,
	.base.set_class = fake_set_class,
	.base.is_joined = fake_is_joined,
	.base.is_busy = fake_is_busy,
	.fuota = &fake_fuota_ops,
};

static void on_state_changed(enum rzi_fuota_state next, void *user_data)
{
	struct fuota_stats *stats = user_data;

	atomic_set(&stats->state, next);
	k_sem_give(&fuota_sem);
	if (next == RZI_FUOTA_STATE_TRANSFERRING) {
		atomic_set(&stats->wait_result, k_sem_take(&callback_release, K_SECONDS(3)));
	}
}

static void on_complete(int status, void *user_data)
{
	struct fuota_stats *stats = user_data;

	atomic_set(&stats->complete, status);
	k_sem_give(&fuota_sem);
}

static void wait_for(unsigned int count)
{
	for (unsigned int i = 0; i < count; ++i) {
		zassert_ok(k_sem_take(&fuota_sem, K_SECONDS(1)));
	}
}

ZTEST(rzi_lorawan_fuota, test_session_and_image_access)
{
	static struct fuota_stats stats;
	const struct rzi_fuota_callbacks fuota_callbacks = {
		.state_changed = on_state_changed,
		.complete = on_complete,
		.user_data = &stats,
	};
	struct rzi_fuota_status status = {0};
	uint8_t image[sizeof(fake_image)] = {0};
	const struct rzi_lorawan_backend_event started = {
		.kind = RZI_LORAWAN_BACKEND_FUOTA,
		.payload.fuota.kind = RZI_LORAWAN_BACKEND_FUOTA_SESSION_STARTED,
		.payload.fuota.successful = true,
	};
	const struct rzi_lorawan_backend_event done = {
		.kind = RZI_LORAWAN_BACKEND_FUOTA,
		.payload.fuota.kind = RZI_LORAWAN_BACKEND_FUOTA_TRANSFER_DONE,
		.payload.fuota.successful = true,
	};

	k_sem_reset(&fuota_sem);
	k_sem_reset(&keepalive);
	atomic_set(&clock_sync_calls, 0);
	zassert_ok(rzi_fuota_register_callbacks(&fuota_callbacks));
	zassert_ok(rzi_init());
	zassert_true((rzi_lorawan_get_capabilities() & RZI_LORAWAN_CAP_FUOTA) != 0U);
	zassert_ok(rzi_lorawan_join());
	wait_for(1);
	zassert_equal(atomic_get(&clock_sync_calls), 1);
	zassert_equal(atomic_get(&stats.state), RZI_FUOTA_STATE_READY);
	zassert_ok(rzi_fuota_get_status(&status));
	zassert_equal(status.state, RZI_FUOTA_STATE_READY);
	zassert_false(status.image_ready);

	zassert_ok(k_sem_take(&keepalive, K_SECONDS(2)));
	fake_sink(&started);
	wait_for(1);
	zassert_equal(atomic_get(&stats.state), RZI_FUOTA_STATE_TRANSFERRING);
	zassert_equal(k_sem_take(&keepalive, K_MSEC(1100)), -EAGAIN);
	for (size_t i = 0; i < CONFIG_RZI_LORAWAN_EVENT_QUEUE_SIZE; i++) {
		fake_sink(&(struct rzi_lorawan_backend_event){
			.kind = RZI_LORAWAN_BACKEND_STATE_CHANGED,
			.payload.state = RZI_LORAWAN_PHASE_JOINED,
		});
	}
	zassert_false(rzi_fuota_uplink_allowed());
	fake_sink(&done);
	k_sem_give(&callback_release);
	wait_for(2);
	zassert_ok(atomic_get(&stats.wait_result));
	zassert_equal(atomic_get(&stats.state), RZI_FUOTA_STATE_COMPLETE);
	zassert_true(rzi_fuota_uplink_allowed());
	zassert_ok(atomic_get(&stats.complete));
	zassert_equal(k_sem_take(&keepalive, K_MSEC(1100)), -EAGAIN);
	zassert_ok(rzi_fuota_get_status(&status));
	zassert_true(status.image_ready);
	zassert_equal(status.image_size, sizeof(fake_image));
	zassert_ok(rzi_fuota_read_image(0, image, sizeof(image)));
	zassert_mem_equal(image, fake_image, sizeof(fake_image));
	zassert_ok(rzi_lorawan_set_class(RZI_LORAWAN_CLASS_C));
	zassert_equal(rzi_fuota_apply(), -RZI_ERR_NOT_SUPPORTED);
	wait_for(3); /* INSTALLING, FAILED and the installation error callback. */
	zassert_equal(atomic_get(&stats.state), RZI_FUOTA_STATE_FAILED);
	zassert_equal(atomic_get(&stats.complete), -RZI_ERR_NOT_SUPPORTED);
	zassert_ok(rzi_lorawan_leave());
	wait_for(1);
	zassert_ok(rzi_fuota_get_status(&status));
	zassert_equal(status.state, RZI_FUOTA_STATE_IDLE);
	zassert_false(status.image_ready);

	zassert_ok(rzi_init());
	zassert_ok(rzi_lorawan_join());
	wait_for(1);
	zassert_ok(rzi_lorawan_leave());
	wait_for(1);
}

static void leave_on_joined(const struct rzi_lorawan_event *event, void *user_data)
{
	atomic_t *result = user_data;

	if (event->type == RZI_LORAWAN_EVENT_JOINED) {
		atomic_set(result, rzi_lorawan_leave());
		k_sem_give(&fuota_sem);
	}
}

ZTEST(rzi_lorawan_fuota, test_leave_from_joined_skips_fuota_start)
{
	static struct fuota_stats stats;
	static atomic_t leave_result;
	const struct rzi_lorawan_callbacks subscriber = {
		.on_event = leave_on_joined,
		.user_data = &leave_result,
	};
	const struct rzi_fuota_callbacks callbacks = {
		.state_changed = on_state_changed,
		.user_data = &stats,
	};

	k_sem_reset(&fuota_sem);
	atomic_set(&clock_sync_calls, 0);
	atomic_set(&leave_result, -EINPROGRESS);
	zassert_ok(rzi_fuota_register_callbacks(&callbacks));
	zassert_ok(rzi_init());
	zassert_ok(rzi_lorawan_register_callbacks(&subscriber));
	zassert_ok(rzi_lorawan_join());
	wait_for(1);
	zassert_ok(atomic_get(&leave_result));
	zassert_ok(rzi_lorawan_unregister_callbacks(&subscriber));

	/* Only the second JOINED may start clock synchronization. */
	zassert_ok(rzi_lorawan_join());
	wait_for(1);
	zassert_equal(atomic_get(&stats.state), RZI_FUOTA_STATE_READY);
	zassert_equal(atomic_get(&clock_sync_calls), 1);
	zassert_ok(rzi_lorawan_leave());
	wait_for(1);
	zassert_equal(atomic_get(&stats.state), RZI_FUOTA_STATE_IDLE);
}

ZTEST(rzi_lorawan_fuota, test_leave_during_transfer_callback)
{
	static struct fuota_stats stats;
	const struct rzi_fuota_callbacks callbacks = {
		.state_changed = on_state_changed,
		.complete = on_complete,
		.user_data = &stats,
	};

	k_sem_reset(&fuota_sem);
	k_sem_reset(&callback_release);
	atomic_set(&stats.complete, -EINPROGRESS);
	zassert_ok(rzi_fuota_register_callbacks(&callbacks));
	zassert_ok(rzi_init());
	zassert_ok(rzi_lorawan_join());
	wait_for(1);
	fake_sink(&(struct rzi_lorawan_backend_event){
		.kind = RZI_LORAWAN_BACKEND_FUOTA,
		.payload.fuota.kind = RZI_LORAWAN_BACKEND_FUOTA_SESSION_STARTED,
	});
	wait_for(1);
	zassert_equal(atomic_get(&stats.state), RZI_FUOTA_STATE_TRANSFERRING);

	/* Queue an old result while the dispatcher is inside the application callback. */
	fake_sink(&(struct rzi_lorawan_backend_event){
		.kind = RZI_LORAWAN_BACKEND_FUOTA,
		.payload.fuota.kind = RZI_LORAWAN_BACKEND_FUOTA_TRANSFER_DONE,
		.payload.fuota.successful = true,
	});
	zassert_ok(rzi_lorawan_leave());
	zassert_ok(rzi_lorawan_join());
	k_sem_give(&callback_release);
	wait_for(2);
	zassert_ok(atomic_get(&stats.wait_result), "Leave blocked behind the callback");
	zassert_equal(atomic_get(&stats.complete), -EINPROGRESS);
	zassert_equal(atomic_get(&stats.state), RZI_FUOTA_STATE_READY);
	zassert_ok(rzi_lorawan_leave());
	wait_for(1);
}

static void pause_dispatcher(const struct rzi_lorawan_event *event, void *user_data)
{
	struct fuota_stats *stats = user_data;

	if (event->type == RZI_LORAWAN_EVENT_NO_DOWNLINK_THRESHOLD) {
		k_sem_give(&fuota_sem);
		atomic_set(&stats->wait_result, k_sem_take(&callback_release, K_SECONDS(3)));
	}
}

ZTEST(rzi_lorawan_fuota, test_keepalive_waits_for_new_joined)
{
	static struct fuota_stats stats;
	const struct rzi_lorawan_callbacks subscriber = {
		.on_event = pause_dispatcher,
		.user_data = &stats,
	};
	const struct rzi_fuota_callbacks callbacks = {
		.state_changed = on_state_changed,
		.user_data = &stats,
	};

	k_sem_reset(&fuota_sem);
	k_sem_reset(&callback_release);
	k_sem_reset(&keepalive);
	zassert_ok(rzi_fuota_register_callbacks(&callbacks));
	zassert_ok(rzi_init());
	zassert_ok(rzi_lorawan_register_callbacks(&subscriber));
	zassert_ok(rzi_lorawan_join());
	wait_for(1);
	fake_sink(&(struct rzi_lorawan_backend_event){
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_NO_DOWNLINK_THRESHOLD,
	});
	wait_for(1);
	zassert_ok(rzi_lorawan_leave());
	zassert_ok(rzi_lorawan_join());

	/* The modem is joined again, but the dispatcher still sees the old READY. */
	zassert_equal(k_sem_take(&keepalive, K_MSEC(1100)), -EAGAIN);
	k_sem_give(&callback_release);
	wait_for(2);
	zassert_ok(atomic_get(&stats.wait_result));
	zassert_ok(k_sem_take(&keepalive, K_SECONDS(2)));
	zassert_ok(rzi_lorawan_unregister_callbacks(&subscriber));
	zassert_ok(rzi_lorawan_leave());
	wait_for(1);
}

ZTEST_SUITE(rzi_lorawan_fuota, NULL, NULL, NULL, NULL, NULL);
