/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <rzi/err.h>
#include <rzi/lorawan/lorawan.h>

#include <uplink_log_port.h>

#include "uplink_log_rzi.h"

LOG_MODULE_REGISTER(uplink_log_rzi, LOG_LEVEL_INF);

static K_MUTEX_DEFINE(lib_lock);
static K_SEM_DEFINE(wake, 0, 1);
static atomic_t business_paused;

/* Give the MAC one minute after each successful join before sending FPort 101. */
static K_TIMER_DEFINE(join_settle_timer, NULL, NULL);

void uplink_log_rzi_set_paused(bool pause)
{
	atomic_set(&business_paused, pause);
	k_sem_give(&wake);
}

bool uplink_log_rzi_paused(void)
{
	return atomic_get(&business_paused) != 0;
}

/* Accessed under lib_lock, including asynchronous TXDONE delivery. */
static uint32_t expected_tx_id;
static int64_t fuota_event_due_ticks;
static atomic_t tx_fail_count;
static atomic_t last_rssi = ATOMIC_INIT(-180);
static atomic_t last_snr;

static uint32_t port_uptime_sec(void *ctx)
{
	ARG_UNUSED(ctx);
	return k_uptime_seconds();
}

static void port_boot_finished(void *ctx)
{
	ARG_UNUSED(ctx);
	fuota_event_due_ticks = k_uptime_ticks() + k_ms_to_ticks_ceil64(5000);
}

static int port_send(void *ctx, const uint8_t *frame, size_t size, bool confirmed)
{
	int rc;

	ARG_UNUSED(ctx);
	if (uplink_log_rzi_paused() || k_timer_remaining_ticks(&join_settle_timer) > 0) {
		return -RZI_ERR_BUSY;
	}
	/* Byte 5 carries the event domain in its low nibble. */
	if (frame[2] == UPLINK_LOG_TYPE_EVENT && (frame[5] & 0x0f) == UPLINK_LOG_EVENT_DOMAIN_FUOTA &&
	    k_uptime_ticks() < fuota_event_due_ticks) {
		return -RZI_ERR_BUSY;
	}
	rc = rzi_lorawan_send_tracked(UPLINK_LOG_FPORT, frame, size,
				      confirmed ? RZI_LORAWAN_MSG_CONFIRMED
						: RZI_LORAWAN_MSG_UNCONFIRMED,
				      &expected_tx_id);
	if (rc == 0) {
		LOG_INF("Log uplink type 0x%02x, %s", frame[2],
			confirmed ? "confirmed" : "unconfirmed");
	} else if (rc != -RZI_ERR_BUSY) {
		LOG_DBG("Log uplink deferred: %s", rzi_err_str(rc));
	}
	return rc;
}

static void port_lock(void *ctx)
{
	ARG_UNUSED(ctx);
	k_mutex_lock(&lib_lock, K_FOREVER);
}

static void port_unlock(void *ctx)
{
	ARG_UNUSED(ctx);
	k_mutex_unlock(&lib_lock);
}

static void port_wakeup(void *ctx)
{
	ARG_UNUSED(ctx);
	k_sem_give(&wake);
}

static const struct uplink_log_port port = {
	.uptime_sec = port_uptime_sec,
	.send = port_send,
	.lock = port_lock,
	.unlock = port_unlock,
	.wakeup = port_wakeup,
	.boot_finished = port_boot_finished,
};

int uplink_log_rzi_init(const struct uplink_log_options *options)
{
	return uplink_log_init(&port, options);
}

static enum uplink_log_tx_result map_tx_result(const struct rzi_lorawan_tx_result *tx)
{
	if (tx->error != 0) {
		return UPLINK_LOG_TX_FAILED;
	}
	switch (tx->status) {
	case RZI_LORAWAN_EVENT_TXDONE_CONFIRMED:
		return UPLINK_LOG_TX_ACKED;
	case RZI_LORAWAN_EVENT_TXDONE_SENT:
		return UPLINK_LOG_TX_SENT;
	default:
		return UPLINK_LOG_TX_FAILED;
	}
}

static void set_link(bool up)
{
	int rc = uplink_log_set_link(up);

	if (rc != UPLINK_LOG_OK) {
		LOG_WRN("Log link update failed: %d", rc);
	}
}

void uplink_log_rzi_on_lorawan_event(const struct rzi_lorawan_event *event)
{
	switch (event->type) {
	case RZI_LORAWAN_EVENT_JOINED:
		k_timer_start(&join_settle_timer, K_MINUTES(1), K_NO_WAIT);
		set_link(true);
		break;
	case RZI_LORAWAN_EVENT_JOIN_FAILED:
		set_link(false);
		break;
	case RZI_LORAWAN_EVENT_STATE_CHANGED:
		if (event->state != RZI_LORAWAN_STATE_JOINED) {
			set_link(false);
		}
		break;
	case RZI_LORAWAN_EVENT_TXDONE:
		if (event->tx.status == RZI_LORAWAN_EVENT_TXDONE_NOT_SENT &&
		    atomic_get(&tx_fail_count) < UINT8_MAX) {
			atomic_inc(&tx_fail_count);
		}
		k_mutex_lock(&lib_lock, K_FOREVER);
		if (expected_tx_id && expected_tx_id == event->tx.id) {
			expected_tx_id = 0;
			(void)uplink_log_on_tx_result(map_tx_result(&event->tx));
		}
		k_mutex_unlock(&lib_lock);
		break;
	case RZI_LORAWAN_EVENT_DOWNDATA:
		atomic_set(&last_rssi, event->downlink.rssi_dbm);
		atomic_set(&last_snr, event->downlink.snr_quarter_db / 4);
		break;
	default:
		break;
	}
}

uint32_t uplink_log_rzi_process(void)
{
	static bool drain_paused;
	bool pause = uplink_log_rzi_paused();
	k_ticks_t remaining = k_timer_remaining_ticks(&join_settle_timer);
	uint32_t next;

	if (pause != drain_paused) {
		int rc = pause ? uplink_log_pause_drain() : uplink_log_resume_drain();

		if (rc == UPLINK_LOG_OK) {
			drain_paused = pause;
		}
	}
	if (remaining > 0) {
		return k_ticks_to_ms_ceil32(remaining);
	}
	next = uplink_log_process();
	return MIN((uint64_t)next * MSEC_PER_SEC, UINT32_MAX);
}

void uplink_log_rzi_wait(uint32_t wait_ms)
{
	(void)k_sem_take(&wake, wait_ms == UINT32_MAX ? K_FOREVER : K_MSEC(wait_ms));
}

void uplink_log_rzi_wakeup(void)
{
	k_sem_give(&wake);
}

int16_t uplink_log_rzi_last_rssi(void)
{
	return (int16_t)atomic_get(&last_rssi);
}

int8_t uplink_log_rzi_last_snr(void)
{
	return (int8_t)atomic_get(&last_snr);
}

uint8_t uplink_log_rzi_tx_fail_count(void)
{
	return (uint8_t)atomic_get(&tx_fail_count);
}
