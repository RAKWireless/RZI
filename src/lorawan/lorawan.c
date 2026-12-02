/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Backend-independent RZI LoRaWAN service implementation.
 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <rzi/lorawan/lorawan.h>

#if defined(CONFIG_RZI_POWER)
#include <rzi/power/power.h>
#endif

#include "backend/lorawan_backend.h"
#include "lorawan_priv.h"
#include "lorawan_service.h"

#define SERVICE_MAX 2U

K_MSGQ_DEFINE(events, sizeof(struct rzi_lorawan_backend_event), CONFIG_RZI_LORAWAN_EVENT_QUEUE_SIZE,
	      4);
K_MUTEX_DEFINE(callbacks_lock);
K_MUTEX_DEFINE(config_lock);
K_MUTEX_DEFINE(services_lock);
K_MUTEX_DEFINE(lifecycle_lock);
K_MUTEX_DEFINE(dispatch_lock);
K_SEM_DEFINE(dispatch_drained, 0, 1);

static const struct rzi_lorawan_service *services[SERVICE_MAX];
static size_t service_count;

struct callback_slot {
	bool active;
	struct rzi_lorawan_callbacks callbacks;
};

static struct callback_slot callback_slots[CONFIG_RZI_LORAWAN_MAX_CALLBACKS];
static enum rzi_lorawan_region configured_region = RZI_LORAWAN_REGION_EU_868;
static enum rzi_lorawan_class configured_class = RZI_LORAWAN_CLASS_A;
static bool configured_join_backoff_bypass;
static atomic_t service_state = ATOMIC_INIT(RZI_LORAWAN_STATE_STOPPED);
static atomic_t backend_active;
static atomic_t overflow;
static atomic_t join_sequence_active;
static atomic_t join_retries_remaining;
static bool last_downlink_valid;
static int16_t last_rssi_dbm;
static int8_t last_snr_quarter_db;
#if defined(CONFIG_RZI_POWER)
static bool power_class_c_held;
#endif

/* Caller holds config_lock across the class update and lock reference. */
#if defined(CONFIG_RZI_POWER)
static void update_class_c_power_locked(bool class_c)
{
	if (class_c && !power_class_c_held && rzi_power_lock_get(RZI_POWER_LOCK_LORAWAN) == 0) {
		power_class_c_held = true;
	} else if (!class_c && power_class_c_held &&
		   rzi_power_lock_put(RZI_POWER_LOCK_LORAWAN) == 0) {
		power_class_c_held = false;
	}
}
#else
static void update_class_c_power_locked(bool class_c)
{
	ARG_UNUSED(class_c);
}
#endif

static void queue_event(const struct rzi_lorawan_backend_event *event)
{
	if (k_msgq_put(&events, event, K_NO_WAIT) != 0) {
		atomic_set(&overflow, 1);
	}
}

static void publish(const struct rzi_lorawan_backend_event *event)
{
	if (atomic_get(&backend_active)) {
		queue_event(event);
	}
}

static void publish_state(enum rzi_lorawan_state state)
{
	const struct rzi_lorawan_backend_event event = {
		.type = RZI_LORAWAN_BACKEND_STATE_CHANGED,
		.state = state,
	};

	queue_event(&event);
}

static enum rzi_lorawan_state get_service_state(void)
{
	return (enum rzi_lorawan_state)atomic_get(&service_state);
}

static void transition_state(enum rzi_lorawan_state next)
{
	enum rzi_lorawan_state previous =
		(enum rzi_lorawan_state)atomic_set(&service_state, (atomic_val_t)next);

	if (previous != next) {
		publish_state(next);
	}
}

static bool event_from_backend(const struct rzi_lorawan_backend_event *event,
			       struct rzi_lorawan_event *out)
{
	memset(out, 0, sizeof(*out));
	switch (event->type) {
	case RZI_LORAWAN_BACKEND_MODEM_RESET:
		out->type = RZI_LORAWAN_EVENT_MODEM_RESET;
		out->modem_reset_count = event->modem_reset_count;
		return true;
	case RZI_LORAWAN_BACKEND_READY:
		out->type = RZI_LORAWAN_EVENT_READY;
		return true;
	case RZI_LORAWAN_BACKEND_JOINED:
		out->type = RZI_LORAWAN_EVENT_JOINED;
		return true;
	case RZI_LORAWAN_BACKEND_JOIN_FAILED:
		out->type = RZI_LORAWAN_EVENT_JOIN_FAILED;
		out->error = event->error != 0 ? event->error : -RZI_ERR_TIMEOUT;
		return true;
	case RZI_LORAWAN_BACKEND_TX_DONE:
		out->type = RZI_LORAWAN_EVENT_TXDONE;
		out->tx.status = event->tx_status;
		out->tx.error = event->error;
		return true;
	case RZI_LORAWAN_BACKEND_DOWNLINK:
		last_rssi_dbm = event->downlink.rssi_dbm;
		last_snr_quarter_db = event->downlink.snr_quarter_db;
		last_downlink_valid = true;
		out->type = RZI_LORAWAN_EVENT_DOWNDATA;
		out->downlink.port = event->downlink.port;
		out->downlink.size = event->downlink.size;
		out->downlink.rssi_dbm = event->downlink.rssi_dbm;
		out->downlink.snr_quarter_db = event->downlink.snr_quarter_db;
		out->downlink.flags = event->downlink.flags;
		out->downlink.window = event->downlink.window;
		out->downlink.multicast_group = event->downlink.multicast_group;
		out->downlink.data_rate = event->downlink.data_rate;
		out->downlink.frequency_hz = event->downlink.frequency_hz;
		out->downlink.data = event->downlink.data;
		return true;
	case RZI_LORAWAN_BACKEND_ERROR:
		out->type = RZI_LORAWAN_EVENT_ERROR;
		out->error = event->error;
		return true;
	case RZI_LORAWAN_BACKEND_STATE_CHANGED:
		out->type = RZI_LORAWAN_EVENT_STATE_CHANGED;
		out->state = event->state;
		return true;
	case RZI_LORAWAN_BACKEND_LINK_CHECK:
		out->type = RZI_LORAWAN_EVENT_LINK_CHECK;
		out->link_check = event->link_check;
		return true;
	case RZI_LORAWAN_BACKEND_LINK_CHECK_INCOMPLETE:
		out->type = RZI_LORAWAN_EVENT_LINK_CHECK_INCOMPLETE;
		out->link_check_incomplete = event->link_check_incomplete;
		return true;
	case RZI_LORAWAN_BACKEND_CLASS_B_PING_SLOT_INFO:
		out->type = RZI_LORAWAN_EVENT_CLASS_B_PING_SLOT_INFO;
		out->ping_slot_info_answered = event->ping_slot_info_answered;
		return true;
	case RZI_LORAWAN_BACKEND_DEVICE_TIME:
		out->type = RZI_LORAWAN_EVENT_LORAWAN_MAC_TIME;
		out->error = event->error;
		return true;
	case RZI_LORAWAN_BACKEND_CLASS_B:
		out->type = RZI_LORAWAN_EVENT_CLASS_B;
		out->class_b = event->class_b;
		return true;
	case RZI_LORAWAN_BACKEND_DUTY_CYCLE:
		out->type = RZI_LORAWAN_EVENT_REGIONAL_DUTY_CYCLE;
		out->duty_cycle_limited = event->duty_cycle_limited;
		return true;
	case RZI_LORAWAN_BACKEND_NO_DOWNLINK:
		out->type = RZI_LORAWAN_EVENT_NO_DOWNLINK_THRESHOLD;
		out->no_downlink = event->no_downlink;
		return true;
	case RZI_LORAWAN_BACKEND_FUOTA:
	default:
		return false;
	}
}

static void clear_join_sequence(void)
{
	atomic_clear(&join_sequence_active);
	atomic_set(&join_retries_remaining, 0);
	rzi_lorawan_credentials_set_join_active(false);
}

/*
 * The backend keeps retrying after each JOIN_FAILED until JOINED or leave().
 * The service only counts attempts and stops the backend at the limit.
 */
static bool swallow_join_event(const struct rzi_lorawan_backend_event *event)
{
	if (event->type == RZI_LORAWAN_BACKEND_JOINED) {
		clear_join_sequence();
		return false;
	}
	if (event->type != RZI_LORAWAN_BACKEND_JOIN_FAILED || !atomic_get(&join_sequence_active)) {
		return false;
	}
	if (atomic_get(&join_retries_remaining) > 0) {
		atomic_dec(&join_retries_remaining);
		return true;
	}
	clear_join_sequence();
	(void)rzi_lorawan_backend.base.leave();
	return false;
}

static void update_state_from_backend(const struct rzi_lorawan_backend_event *event)
{
	switch (event->type) {
	case RZI_LORAWAN_BACKEND_READY: {
		bool joined = false;

		if (rzi_lorawan_backend.base.is_joined(&joined) == 0 && joined) {
			transition_state(RZI_LORAWAN_STATE_JOINED);
		} else {
			transition_state(RZI_LORAWAN_STATE_READY);
		}
		break;
	}
	case RZI_LORAWAN_BACKEND_JOINED:
		transition_state(RZI_LORAWAN_STATE_JOINED);
		break;
	case RZI_LORAWAN_BACKEND_JOIN_FAILED:
		if (get_service_state() == RZI_LORAWAN_STATE_JOINING) {
			transition_state(RZI_LORAWAN_STATE_READY);
		}
		break;
	case RZI_LORAWAN_BACKEND_ERROR:
		if (get_service_state() == RZI_LORAWAN_STATE_STARTING) {
			transition_state(RZI_LORAWAN_STATE_STOPPED);
		}
		break;
	default:
		break;
	}
}

static void dispatch(const struct rzi_lorawan_backend_event *event)
{
	struct callback_slot subscribers[CONFIG_RZI_LORAWAN_MAX_CALLBACKS] = {0};
	const struct rzi_lorawan_service *attached[SERVICE_MAX];
	struct rzi_lorawan_event public_event;
	size_t count = 0;
	size_t attached_count;
	bool deliver;

	if (!atomic_get(&backend_active) && event->type != RZI_LORAWAN_BACKEND_STATE_CHANGED &&
	    event->type != RZI_LORAWAN_BACKEND_TX_DONE) {
		return;
	}

	k_mutex_lock(&callbacks_lock, K_FOREVER);
	for (size_t i = 0; i < ARRAY_SIZE(callback_slots); ++i) {
		if (callback_slots[i].active) {
			subscribers[count++] = callback_slots[i];
		}
	}
	k_mutex_unlock(&callbacks_lock);

	if (event->type == RZI_LORAWAN_BACKEND_JOIN_FAILED && event->join_attempt_failed) {
		const struct rzi_lorawan_event attempt = {
			.type = RZI_LORAWAN_EVENT_JOIN_ATTEMPT_FAILED,
			.error = event->error != 0 ? event->error : -RZI_ERR_TIMEOUT,
		};

		for (size_t i = 0; i < count; ++i) {
			const struct rzi_lorawan_callbacks *callbacks = &subscribers[i].callbacks;

			if (callbacks->on_event != NULL) {
				callbacks->on_event(&attempt, callbacks->user_data);
			}
		}
	}

	if (swallow_join_event(event)) {
		return;
	}

	update_state_from_backend(event);
	deliver = event_from_backend(event, &public_event);
	for (size_t i = 0; i < count; ++i) {
		const struct rzi_lorawan_callbacks *callbacks = &subscribers[i].callbacks;

		if (deliver && callbacks->on_event != NULL) {
			callbacks->on_event(&public_event, callbacks->user_data);
		}
	}

	k_mutex_lock(&services_lock, K_FOREVER);
	attached_count = service_count;
	memcpy(attached, services, attached_count * sizeof(attached[0]));
	k_mutex_unlock(&services_lock);
	for (size_t i = 0; i < attached_count; ++i) {
		if (attached[i]->on_event != NULL) {
			attached[i]->on_event(event);
		}
	}
}

static void dispatcher(void *unused1, void *unused2, void *unused3)
{
	struct rzi_lorawan_backend_event event;

	ARG_UNUSED(unused1);
	ARG_UNUSED(unused2);
	ARG_UNUSED(unused3);

	for (;;) {
		k_msgq_get(&events, &event, K_FOREVER);
		if (event.type == RZI_LORAWAN_BACKEND_BARRIER) {
			k_sem_give(&dispatch_drained);
			continue;
		}
		k_mutex_lock(&dispatch_lock, K_FOREVER);
		dispatch(&event);
		if (atomic_cas(&overflow, 1, 0)) {
			const struct rzi_lorawan_backend_event error = {
				.type = RZI_LORAWAN_BACKEND_ERROR,
				.error = -RZI_ERR_OVERFLOW,
			};

			dispatch(&error);
		}
		k_mutex_unlock(&dispatch_lock);
	}
}

K_THREAD_DEFINE(rzi_lorawan_dispatcher, CONFIG_RZI_LORAWAN_DISPATCHER_STACK_SIZE, dispatcher, NULL,
		NULL, NULL, CONFIG_RZI_LORAWAN_DISPATCHER_PRIORITY, 0, 0);

int rzi_lorawan_check_thread(void)
{
	return k_is_in_isr() ? -RZI_ERR_ISR : 0;
}

int rzi_lorawan_check_ready(void)
{
	enum rzi_lorawan_state state;
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	state = get_service_state();
	if (!atomic_get(&backend_active) || state == RZI_LORAWAN_STATE_STOPPED ||
	    state == RZI_LORAWAN_STATE_STARTING) {
		return -RZI_ERR_NOT_READY;
	}
	return 0;
}

int rzi_lorawan_get_state(enum rzi_lorawan_state *state)
{
	if (state == NULL) {
		return -RZI_ERR_INVALID;
	}
	*state = get_service_state();
	return 0;
}

static int check_context(void)
{
	return rzi_lorawan_check_ready();
}

void rzi_lorawan_note_class(enum rzi_lorawan_class device_class)
{
	k_mutex_lock(&config_lock, K_FOREVER);
	configured_class = device_class;
	update_class_c_power_locked(device_class == RZI_LORAWAN_CLASS_C);
	k_mutex_unlock(&config_lock);
}

static bool callbacks_empty(const struct rzi_lorawan_callbacks *callbacks)
{
	return callbacks->on_event == NULL;
}

static bool same_subscriber(const struct rzi_lorawan_callbacks *registered,
			    const struct rzi_lorawan_callbacks *callbacks)
{
	return registered->on_event == callbacks->on_event &&
	       registered->user_data == callbacks->user_data;
}

int rzi_lorawan_register_callbacks(const struct rzi_lorawan_callbacks *callbacks)
{
	struct callback_slot *available = NULL;

	if (k_is_in_isr()) {
		return -RZI_ERR_ISR;
	}
	if (callbacks == NULL || callbacks_empty(callbacks)) {
		return -RZI_ERR_INVALID;
	}

	k_mutex_lock(&callbacks_lock, K_FOREVER);
	for (size_t i = 0; i < ARRAY_SIZE(callback_slots); ++i) {
		if (!callback_slots[i].active) {
			if (available == NULL) {
				available = &callback_slots[i];
			}
			continue;
		}
		if (same_subscriber(&callback_slots[i].callbacks, callbacks)) {
			k_mutex_unlock(&callbacks_lock);
			return -RZI_ERR_ALREADY;
		}
	}
	if (available == NULL) {
		k_mutex_unlock(&callbacks_lock);
		return -RZI_ERR_NO_RESOURCE;
	}

	available->callbacks = *callbacks;
	available->active = true;
	k_mutex_unlock(&callbacks_lock);
	return 0;
}

int rzi_lorawan_unregister_callbacks(const struct rzi_lorawan_callbacks *callbacks)
{
	int rc = -RZI_ERR_NOT_FOUND;

	if (k_is_in_isr()) {
		return -RZI_ERR_ISR;
	}
	if (callbacks == NULL || callbacks_empty(callbacks)) {
		return -RZI_ERR_INVALID;
	}

	k_mutex_lock(&callbacks_lock, K_FOREVER);
	for (size_t i = 0; i < ARRAY_SIZE(callback_slots); ++i) {
		if (callback_slots[i].active &&
		    same_subscriber(&callback_slots[i].callbacks, callbacks)) {
			memset(&callback_slots[i], 0, sizeof(callback_slots[i]));
			rc = 0;
			break;
		}
	}
	k_mutex_unlock(&callbacks_lock);
	return rc;
}

int rzi_lorawan_set_region(enum rzi_lorawan_region region)
{
	int rc = 0;

	if (k_is_in_isr()) {
		return -RZI_ERR_ISR;
	}
	if ((unsigned int)region > RZI_LORAWAN_REGION_RU_864) {
		return -RZI_ERR_INVALID;
	}

	k_mutex_lock(&config_lock, K_FOREVER);
	if (get_service_state() != RZI_LORAWAN_STATE_STOPPED || atomic_get(&backend_active)) {
		rc = -RZI_ERR_INVALID_STATE;
	} else {
		rc = rzi_lorawan_config_set_region(region);
		if (rc == 0) {
			configured_region = region;
		}
	}
	k_mutex_unlock(&config_lock);
	return rc;
}

int rzi_lorawan_set_join_backoff_bypass(bool enabled)
{
	int rc = 0;

	if (k_is_in_isr()) {
		return -RZI_ERR_ISR;
	}

	k_mutex_lock(&config_lock, K_FOREVER);
	if (get_service_state() != RZI_LORAWAN_STATE_STOPPED || atomic_get(&backend_active)) {
		rc = -RZI_ERR_INVALID_STATE;
	} else {
		configured_join_backoff_bypass = enabled;
	}
	k_mutex_unlock(&config_lock);
	return rc;
}

static __maybe_unused bool capability_matches(uint32_t capability, const void *ops)
{
	return ((rzi_lorawan_backend.capabilities & capability) != 0U) == (ops != NULL);
}

static void check_backend_contract(void)
{
	__ASSERT(capability_matches(RZI_LORAWAN_CAP_CLASS_B, rzi_lorawan_backend.class_b),
		 "class_b ops do not match RZI_LORAWAN_CAP_CLASS_B");
	__ASSERT(capability_matches(RZI_LORAWAN_CAP_MULTICAST, rzi_lorawan_backend.multicast),
		 "multicast ops do not match RZI_LORAWAN_CAP_MULTICAST");
#ifdef CONFIG_RZI_LORAWAN_FUOTA
	__ASSERT(capability_matches(RZI_LORAWAN_CAP_FUOTA, rzi_lorawan_backend.fuota),
		 "fuota ops do not match RZI_LORAWAN_CAP_FUOTA");
#endif
	__ASSERT(rzi_lorawan_backend.base.init != NULL, "backend must provide init");
	__ASSERT(rzi_lorawan_backend.base.join != NULL, "backend must provide join");
	__ASSERT(rzi_lorawan_backend.base.leave != NULL, "backend must provide leave");
	__ASSERT(rzi_lorawan_backend.base.send != NULL, "backend must provide send");
	__ASSERT(rzi_lorawan_backend.base.set_class != NULL, "backend must provide set_class");
	__ASSERT(rzi_lorawan_backend.base.is_joined != NULL, "backend must report joined state");
	__ASSERT(rzi_lorawan_backend.base.is_busy != NULL, "backend must report busy");
}

int rzi_lorawan_init(enum rzi_lorawan_region region)
{
	bool bypass;
	int rc;

	if (k_is_in_isr()) {
		return -RZI_ERR_ISR;
	}
	if ((unsigned int)region > RZI_LORAWAN_REGION_RU_864) {
		return -RZI_ERR_INVALID;
	}

	if (k_current_get() == rzi_lorawan_dispatcher) {
		return -RZI_ERR_DENIED;
	}
	check_backend_contract();
	k_mutex_lock(&lifecycle_lock, K_FOREVER);
	k_mutex_lock(&config_lock, K_FOREVER);
	if (atomic_get(&backend_active) ||
	    !atomic_cas(&service_state, RZI_LORAWAN_STATE_STOPPED, RZI_LORAWAN_STATE_STARTING)) {
		k_mutex_unlock(&config_lock);
		k_mutex_unlock(&lifecycle_lock);
		return -RZI_ERR_ALREADY;
	}
	publish_state(RZI_LORAWAN_STATE_STARTING);
	rc = rzi_lorawan_config_set_region(region);
	if (rc != 0) {
		transition_state(RZI_LORAWAN_STATE_STOPPED);
		k_mutex_unlock(&config_lock);
		k_mutex_unlock(&lifecycle_lock);
		return rc;
	}
	configured_region = region;
	bypass = configured_join_backoff_bypass;
	k_mutex_unlock(&config_lock);

	atomic_set(&backend_active, 1);
	rc = rzi_lorawan_backend.base.init(region, bypass, publish);
	if (rc != 0) {
		atomic_clear(&backend_active);
		transition_state(RZI_LORAWAN_STATE_STOPPED);
	} else {
		const struct rzi_lorawan_service *attached[SERVICE_MAX];
		size_t attached_count;

		k_mutex_lock(&services_lock, K_FOREVER);
		attached_count = service_count;
		memcpy(attached, services, attached_count * sizeof(attached[0]));
		k_mutex_unlock(&services_lock);
		for (size_t i = 0; i < attached_count; ++i) {
			if (attached[i]->on_initialized != NULL) {
				attached[i]->on_initialized();
			}
		}
	}
	k_mutex_unlock(&lifecycle_lock);
	return rc;
}

/* Caller holds lifecycle_lock; lifecycle calls from callbacks are rejected. */
static int stop_locked(void)
{
	const struct rzi_lorawan_service *attached[SERVICE_MAX];
	const struct rzi_lorawan_backend_event barrier = {.type = RZI_LORAWAN_BACKEND_BARRIER};
	size_t count;
	int rc = 0;

	k_mutex_lock(&services_lock, K_FOREVER);
	count = service_count;
	memcpy(attached, services, count * sizeof(attached[0]));
	k_mutex_unlock(&services_lock);
	/* Freeze dispatcher callbacks and optional-service event handling. */
	k_mutex_lock(&dispatch_lock, K_FOREVER);
	if (atomic_get(&backend_active)) {
		if (rzi_lorawan_backend.base.stop == NULL) {
			rc = -RZI_ERR_NOT_SUPPORTED;
			goto out_unlock_dispatch;
		}
		for (size_t i = 0; i < count; ++i) {
			if (attached[i]->on_stopping != NULL) {
				rc = attached[i]->on_stopping();
				if (rc != 0) {
					goto out_unlock_dispatch;
				}
			}
		}
		rc = rzi_lorawan_backend.base.stop();
		if (rc != 0) {
			goto out_unlock_dispatch;
		}
		atomic_clear(&backend_active);
	}
	clear_join_sequence();
	k_mutex_lock(&config_lock, K_FOREVER);
	update_class_c_power_locked(false);
	configured_class = RZI_LORAWAN_CLASS_A;
	last_downlink_valid = false;
	k_mutex_unlock(&config_lock);
	for (size_t i = 0; i < count; ++i) {
		if (attached[i]->on_stopped != NULL) {
			attached[i]->on_stopped();
		}
	}
	transition_state(RZI_LORAWAN_STATE_STOPPED);

out_unlock_dispatch:
	k_mutex_unlock(&dispatch_lock);
	if (rc != 0) {
		return rc;
	}
	/* Drain accepted completions on their documented dispatcher thread. */
	k_sem_reset(&dispatch_drained);
	k_msgq_put(&events, &barrier, K_FOREVER);
	k_sem_take(&dispatch_drained, K_FOREVER);
	return 0;
}

static int check_lifecycle_context(void)
{
	if (k_is_in_isr()) {
		return -RZI_ERR_ISR;
	}
	return k_current_get() == rzi_lorawan_dispatcher ? -RZI_ERR_DENIED : 0;
}

int rzi_lorawan_stop(void)
{
	int rc = check_lifecycle_context();

	if (rc != 0) {
		return rc;
	}
	k_mutex_lock(&lifecycle_lock, K_FOREVER);
	rc = stop_locked();
	k_mutex_unlock(&lifecycle_lock);
	return rc;
}

int rzi_lorawan_deinit(void)
{
	const struct rzi_lorawan_service *attached[SERVICE_MAX];
	size_t count;
	int rc = check_lifecycle_context();

	if (rc != 0) {
		return rc;
	}
	k_mutex_lock(&lifecycle_lock, K_FOREVER);
	rc = stop_locked();
	if (rc == 0 && rzi_lorawan_backend.base.deinit != NULL) {
		rc = rzi_lorawan_backend.base.deinit();
	}
	if (rc == 0) {
		k_mutex_lock(&callbacks_lock, K_FOREVER);
		memset(callback_slots, 0, sizeof(callback_slots));
		k_mutex_unlock(&callbacks_lock);
		k_mutex_lock(&services_lock, K_FOREVER);
		count = service_count;
		memcpy(attached, services, count * sizeof(attached[0]));
		k_mutex_unlock(&services_lock);
		for (size_t i = 0; i < count; ++i) {
			if (attached[i]->on_deinit != NULL) {
				attached[i]->on_deinit();
			}
		}
	}
	k_mutex_unlock(&lifecycle_lock);
	return rc;
}

int rzi_lorawan_register_service(const struct rzi_lorawan_service *service)
{
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (service == NULL) {
		return -RZI_ERR_INVALID;
	}

	k_mutex_lock(&services_lock, K_FOREVER);
	if (service_count >= ARRAY_SIZE(services)) {
		rc = -RZI_ERR_NO_RESOURCE;
	} else {
		services[service_count++] = service;
	}
	k_mutex_unlock(&services_lock);
	return rc;
}

static int begin_join(void)
{
	struct rzi_lorawan_join_config config;
	uint8_t attempts = 0;
	int rc = rzi_lorawan_get_join_attempts(&attempts);

	if (rc != 0) {
		return rc;
	}
	rc = rzi_lorawan_credentials_build_config(&config);
	if (rc != 0) {
		return rc;
	}
	if (!atomic_cas(&join_sequence_active, 0, 1)) {
		return -RZI_ERR_BUSY;
	}
	if (!atomic_cas(&service_state, RZI_LORAWAN_STATE_READY, RZI_LORAWAN_STATE_JOINING)) {
		clear_join_sequence();
		rc = check_context();
		return rc != 0 ? rc : -RZI_ERR_BUSY;
	}
	atomic_set(&join_retries_remaining, attempts);
	rzi_lorawan_credentials_set_join_active(true);
	publish_state(RZI_LORAWAN_STATE_JOINING);
	rc = rzi_lorawan_backend.base.join(&config);
	if (rc != 0) {
		clear_join_sequence();
		if (atomic_cas(&service_state, RZI_LORAWAN_STATE_JOINING,
			       RZI_LORAWAN_STATE_READY)) {
			publish_state(RZI_LORAWAN_STATE_READY);
		}
	}
	return rc;
}

static int stop_join(void)
{
	bool was_active = atomic_get(&join_sequence_active) != 0;
	bool joined = false;
	int rc;

	clear_join_sequence();
	if (!was_active || check_context() != 0) {
		return 0;
	}
	rc = rzi_lorawan_backend.base.is_joined(&joined);
	if (rc == 0 && !joined) {
		/* Abort an attempt still waiting for Join-Accept. */
		rc = rzi_lorawan_backend.base.leave();
		if (rc == -RZI_ERR_NOT_SUPPORTED) {
			rc = 0;
		}
	}
	if (rc == 0 && !joined) {
		transition_state(RZI_LORAWAN_STATE_READY);
	}
	return rc;
}

int rzi_lorawan_join(int32_t start, int32_t auto_join, int32_t interval, int32_t attempts)
{
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (start != RZI_LORAWAN_JOIN_KEEP && start != 0 && start != 1) {
		return -RZI_ERR_INVALID;
	}
	if (start == 1 && atomic_get(&join_sequence_active)) {
		return -RZI_ERR_BUSY;
	}
	rc = rzi_lorawan_credentials_update_policy(auto_join, interval, attempts);
	if (rc != 0) {
		return rc;
	}
	if (start == 0) {
		return stop_join();
	}
	if (start != 1) {
		return 0;
	}
	rc = check_context();
	if (rc != 0) {
		return rc;
	}
	return begin_join();
}

int rzi_lorawan_leave(void)
{
	int rc = check_context();

	if (rc == 0) {
		rc = rzi_lorawan_backend.base.leave();
		if (rc == 0) {
			k_mutex_lock(&config_lock, K_FOREVER);
			update_class_c_power_locked(false);
			k_mutex_unlock(&config_lock);
			transition_state(RZI_LORAWAN_STATE_READY);
		}
	}
	return rc;
}

static bool message_type_valid(enum rzi_lorawan_message_type type)
{
	return type == RZI_LORAWAN_MSG_UNCONFIRMED || type == RZI_LORAWAN_MSG_CONFIRMED;
}

static int check_joined(void)
{
	bool joined = false;
	int rc = check_context();

	if (rc != 0) {
		return rc;
	}
	rc = rzi_lorawan_backend.base.is_joined(&joined);
	if (rc != 0) {
		return rc;
	}
	return joined ? 0 : -RZI_ERR_NOT_JOINED;
}

int rzi_lorawan_send(uint8_t port, const uint8_t *data, size_t size,
		     enum rzi_lorawan_message_type type)
{
	int rc;

	if ((data == NULL && size != 0U) || port == 0 || port > 223 || !message_type_valid(type)) {
		return -RZI_ERR_INVALID;
	}
	if (size > RZI_LORAWAN_MAX_PAYLOAD) {
		return -RZI_ERR_TOO_LARGE;
	}
	rc = check_joined();
	if (rc != 0) {
		return rc;
	}
	rzi_lorawan_mac_commands_on_uplink();
	return rzi_lorawan_backend.base.send(port, data, size, type);
}

int rzi_lorawan_send_empty(bool with_port, uint8_t port, enum rzi_lorawan_message_type type)
{
	const struct rzi_lorawan_network_ops *ops = rzi_lorawan_backend.network;
	int rc;

	if ((with_port && (port == 0 || port > 223)) || !message_type_valid(type)) {
		return -RZI_ERR_INVALID;
	}
	rc = check_context();
	if (rc != 0) {
		return rc;
	}
	if (ops == NULL || ops->send_empty == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	rc = check_joined();
	if (rc != 0) {
		return rc;
	}
	rzi_lorawan_mac_commands_on_uplink();
	return ops->send_empty(with_port, port, type);
}

int rzi_lorawan_set_class(enum rzi_lorawan_class device_class)
{
	int rc;

	if ((unsigned int)device_class > RZI_LORAWAN_CLASS_C) {
		return -RZI_ERR_INVALID;
	}
	rc = check_context();
	if (rc != 0) {
		return rc;
	}
	if ((device_class == RZI_LORAWAN_CLASS_B &&
	     (rzi_lorawan_backend.capabilities & RZI_LORAWAN_CAP_CLASS_B) == 0U) ||
	    (device_class == RZI_LORAWAN_CLASS_C &&
	     (rzi_lorawan_backend.capabilities & RZI_LORAWAN_CAP_CLASS_C) == 0U)) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	rc = rzi_lorawan_backend.base.set_class(device_class);
	if (rc == 0) {
		rzi_lorawan_note_class(device_class);
	}
	return rc;
}

int rzi_lorawan_is_joined(bool *joined)
{
	int rc;

	if (joined == NULL) {
		return -RZI_ERR_INVALID;
	}
	rc = check_context();
	return rc != 0 ? rc : rzi_lorawan_backend.base.is_joined(joined);
}

uint32_t rzi_lorawan_get_capabilities(void)
{
	return rzi_lorawan_backend.capabilities;
}

int rzi_lorawan_get_region(enum rzi_lorawan_region *region)
{
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (region == NULL) {
		return -RZI_ERR_INVALID;
	}
	k_mutex_lock(&config_lock, K_FOREVER);
	if (get_service_state() == RZI_LORAWAN_STATE_STOPPED) {
		rc = rzi_lorawan_config_get_region(&configured_region);
	}
	if (rc == 0) {
		*region = configured_region;
	}
	k_mutex_unlock(&config_lock);
	return rc;
}

int rzi_lorawan_get_class(enum rzi_lorawan_class *device_class)
{
	int rc = rzi_lorawan_check_ready();

	if (rc != 0) {
		return rc;
	}
	if (device_class == NULL) {
		return -RZI_ERR_INVALID;
	}
	if (rzi_lorawan_backend.base.get_class != NULL) {
		rc = rzi_lorawan_backend.base.get_class(device_class);
		if (rc == 0) {
			rzi_lorawan_note_class(*device_class);
			return 0;
		}
		if (rc != -RZI_ERR_NOT_SUPPORTED) {
			return rc;
		}
	}
	k_mutex_lock(&config_lock, K_FOREVER);
	*device_class = configured_class;
	k_mutex_unlock(&config_lock);
	return 0;
}

int rzi_lorawan_get_last_rssi(int16_t *rssi_dbm)
{
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (rssi_dbm == NULL) {
		return -RZI_ERR_INVALID;
	}
	if (!last_downlink_valid) {
		return -RZI_ERR_NO_DATA;
	}
	*rssi_dbm = last_rssi_dbm;
	return 0;
}

int rzi_lorawan_get_last_snr(int8_t *snr_quarter_db)
{
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (snr_quarter_db == NULL) {
		return -RZI_ERR_INVALID;
	}
	if (!last_downlink_valid) {
		return -RZI_ERR_NO_DATA;
	}
	*snr_quarter_db = last_snr_quarter_db;
	return 0;
}

int rzi_lorawan_get_protocol_version(const char **version)
{
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (version == NULL) {
		return -RZI_ERR_INVALID;
	}
	if (rzi_lorawan_backend.base.get_protocol_version == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	return rzi_lorawan_backend.base.get_protocol_version(version);
}

int rzi_lorawan_is_busy(bool *busy)
{
	enum rzi_lorawan_state state;
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (busy == NULL) {
		return -RZI_ERR_INVALID;
	}
	state = get_service_state();
	if (state == RZI_LORAWAN_STATE_STOPPED) {
		*busy = false;
		return 0;
	}
	if (state == RZI_LORAWAN_STATE_STARTING) {
		*busy = true;
		return 0;
	}
	return rzi_lorawan_backend.base.is_busy(busy);
}
