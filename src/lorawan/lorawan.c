/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Backend-independent RZI LoRaWAN service implementation.
 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>
#include <rzi/lorawan/lorawan.h>

#if defined(CONFIG_RZI_POWER)
#include <rzi/power/power.h>
#endif

#include "backend/lorawan_backend.h"
#include "lorawan_priv.h"
#include "lorawan_service.h"

#define SERVICE_MAX      2U
#define OVERFLOW_PENDING BIT(31)

BUILD_ASSERT(RZI_LORAWAN_EVENT_ERROR < 31, "public event types must fit in the overflow mask");

K_MSGQ_DEFINE(events, sizeof(struct rzi_lorawan_backend_event), CONFIG_RZI_LORAWAN_EVENT_QUEUE_SIZE,
	      4);
K_MUTEX_DEFINE(callbacks_lock);
K_MUTEX_DEFINE(config_lock);
K_MUTEX_DEFINE(join_lock);
K_MUTEX_DEFINE(services_lock);
K_MUTEX_DEFINE(lifecycle_lock);
K_MUTEX_DEFINE(dispatch_lock);
K_SEM_DEFINE(dispatch_drained, 0, 1);
static K_SEM_DEFINE(dispatch_wakeup, 0, 1);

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
static atomic_t service_state = ATOMIC_INIT(RZI_LORAWAN_PHASE_STOPPED);
/* Accept backend events during init, but only allow JOIN after service setup. */
enum backend_state {
	BACKEND_STOPPED,
	BACKEND_INITIALIZING,
	BACKEND_STARTED,
};
static atomic_t backend_state = ATOMIC_INIT(BACKEND_STOPPED);
static atomic_t overflow;
static atomic_t dropped_events;
static atomic_t join_generation;
/* Protected by join_lock. A modem reset invalidates the active generation. */
static uint32_t active_join_generation;

/* join_lock protects the batch and its published result. Zero is a valid setting value. */
static struct {
	uint32_t requested;
	uint8_t values[RZI_LORAWAN_PREJOIN_SETTING_COUNT];
	uint8_t distribution[RZI_LORAWAN_DR_DISTRIBUTION_LENGTH];
} prejoin;
static struct rzi_lorawan_prejoin_result prejoin_result;
static uint32_t result_generation;

struct deferred_lifecycle_events {
	bool joined;
	uint32_t joined_generation;
	bool reset;
	uint32_t reset_generation;
	uint16_t reset_count;
	int reset_error;
	bool reset_aborted_uplink;
};

static struct k_spinlock deferred_lifecycle_lock;
static struct deferred_lifecycle_events deferred_lifecycle;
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

static bool event_from_backend(const struct rzi_lorawan_backend_event *event,
			       struct rzi_lorawan_event *out);

static bool defer_lifecycle_event(const struct rzi_lorawan_backend_event *event)
{
	k_spinlock_key_t key;

	if (event->type != RZI_LORAWAN_BACKEND_JOINED && event->type != RZI_LORAWAN_BACKEND_RESET) {
		return false;
	}
	key = k_spin_lock(&deferred_lifecycle_lock);
	if (event->type == RZI_LORAWAN_BACKEND_RESET) {
		deferred_lifecycle.reset = true;
		deferred_lifecycle.reset_generation = event->join_generation;
		deferred_lifecycle.reset_count = event->modem_reset_count;
		deferred_lifecycle.reset_error = event->error;
		deferred_lifecycle.reset_aborted_uplink |= event->reset_aborted_uplink;
	} else {
		deferred_lifecycle.joined = true;
		deferred_lifecycle.joined_generation = event->join_generation;
	}
	k_spin_unlock(&deferred_lifecycle_lock, key);
	return true;
}

/* Backend events and service-owned state notifications share one submission path. */
static void submit_event(const struct rzi_lorawan_backend_event *event)
{
	struct rzi_lorawan_backend_event stamped;

	/* State notifications also cover startup and teardown of the backend. */
	if (event->type != RZI_LORAWAN_BACKEND_STATE_CHANGED && !atomic_get(&backend_state)) {
		return;
	}
	if (event->type == RZI_LORAWAN_BACKEND_JOINED) {
		stamped = (struct rzi_lorawan_backend_event){
			.type = event->type,
			.join_generation = (uint32_t)atomic_get(&join_generation),
		};
		event = &stamped;
	} else if (event->type == RZI_LORAWAN_BACKEND_RESET) {
		/* A reset ends every earlier session; its readiness belongs to the new one. */
		stamped = *event;
		stamped.join_generation = (uint32_t)atomic_inc(&join_generation) + 1U;
		event = &stamped;
	}

	if (k_msgq_put(&events, event, K_NO_WAIT) != 0 && !defer_lifecycle_event(event)) {
		struct rzi_lorawan_event dropped;
		atomic_val_t mask = OVERFLOW_PENDING;

		if (event_from_backend(event, &dropped)) {
			mask |= BIT(dropped.type);
		}
		atomic_or(&overflow, mask);
	}
	k_sem_give(&dispatch_wakeup);
}

static void publish_state(enum rzi_lorawan_phase state)
{
	const struct rzi_lorawan_backend_event event = {
		.type = RZI_LORAWAN_BACKEND_STATE_CHANGED,
		.state = state,
	};

	submit_event(&event);
}

static enum rzi_lorawan_phase get_service_state(void)
{
	return (enum rzi_lorawan_phase)atomic_get(&service_state);
}

static void transition_state(enum rzi_lorawan_phase next)
{
	enum rzi_lorawan_phase previous =
		(enum rzi_lorawan_phase)atomic_set(&service_state, (atomic_val_t)next);

	if (previous != next) {
		publish_state(next);
	}
}

static bool event_from_backend(const struct rzi_lorawan_backend_event *event,
			       struct rzi_lorawan_event *out)
{
	memset(out, 0, sizeof(*out));
	switch (event->type) {
	case RZI_LORAWAN_BACKEND_TEST_MODE:
		out->type = RZI_LORAWAN_EVENT_TEST_MODE;
		out->test_mode_status = event->test_mode_status;
		return true;
	case RZI_LORAWAN_BACKEND_RESET:
		if (event->error != 0) {
			out->type = RZI_LORAWAN_EVENT_ERROR;
			out->error = event->error;
		} else {
			out->type = RZI_LORAWAN_EVENT_RESET;
			out->modem_reset_count = event->modem_reset_count;
		}
		return true;
	case RZI_LORAWAN_BACKEND_JOINED:
		out->type = RZI_LORAWAN_EVENT_JOINED;
		return true;
	case RZI_LORAWAN_BACKEND_JOINFAIL:
		out->type = RZI_LORAWAN_EVENT_JOINFAIL;
		out->error = event->error;
		return true;
	case RZI_LORAWAN_BACKEND_TXDONE:
		out->type = RZI_LORAWAN_EVENT_TXDONE;
		out->tx.status = event->tx_status;
		out->tx.error = event->error;
		return true;
	case RZI_LORAWAN_BACKEND_DOWNDATA:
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
	case RZI_LORAWAN_BACKEND_LINK_CHECK:
		out->type = RZI_LORAWAN_EVENT_LINK_CHECK;
		out->link_check = event->link_check;
		return true;
	case RZI_LORAWAN_BACKEND_CLASS_B_PING_SLOT_INFO:
		out->type = RZI_LORAWAN_EVENT_CLASS_B_PING_SLOT_INFO;
		out->class_b_ping_slot_info = event->class_b_ping_slot_info;
		return true;
	case RZI_LORAWAN_BACKEND_LORAWAN_MAC_TIME:
		out->type = RZI_LORAWAN_EVENT_LORAWAN_MAC_TIME;
		out->lorawan_mac_time = event->lorawan_mac_time;
		return true;
	case RZI_LORAWAN_BACKEND_CLASS_B_STATUS:
		out->type = RZI_LORAWAN_EVENT_CLASS_B_STATUS;
		out->class_b = event->class_b;
		return true;
	case RZI_LORAWAN_BACKEND_REGIONAL_DUTY_CYCLE:
		out->type = RZI_LORAWAN_EVENT_REGIONAL_DUTY_CYCLE;
		out->duty_cycle_limited = event->duty_cycle_limited;
		return true;
	case RZI_LORAWAN_BACKEND_NO_DOWNLINK_THRESHOLD:
		out->type = RZI_LORAWAN_EVENT_NO_DOWNLINK_THRESHOLD;
		out->no_downlink = event->no_downlink;
		return true;
	case RZI_LORAWAN_BACKEND_FUOTA:
	default:
		return false;
	}
}

#define UPLINK_POLICY                                                                              \
	(BIT(RZI_LORAWAN_PREJOIN_ADR) | BIT(RZI_LORAWAN_PREJOIN_ADR_PROFILE) |                     \
	 BIT(RZI_LORAWAN_PREJOIN_DATA_RATE))

static int validate_prejoin_rate(enum rzi_lorawan_prejoin_setting setting, uint8_t value,
				 const uint8_t *distribution, bool staging)
{
	uint16_t mask;
	int rc;

	if (setting != RZI_LORAWAN_PREJOIN_DATA_RATE &&
	    !(setting == RZI_LORAWAN_PREJOIN_ADR_PROFILE && value == RZI_LORAWAN_ADR_CUSTOM)) {
		return 0;
	}
	rc = staging ? rzi_lorawan_backend.prejoin_region_rates(&mask)
		     : rzi_lorawan_backend.network->get_enabled_data_rates(&mask);
	if (rc != 0) {
		return rc;
	}
	if (setting == RZI_LORAWAN_PREJOIN_DATA_RATE) {
		return (mask & BIT(value)) ? 0 : -RZI_ERR_INVALID;
	}
	for (size_t i = 0; i < RZI_LORAWAN_DR_DISTRIBUTION_LENGTH; ++i) {
		if (mask & BIT(distribution[i])) {
			return 0;
		}
	}
	return -RZI_ERR_INVALID;
}

static int apply_setting(enum rzi_lorawan_prejoin_setting setting, uint8_t value,
			 const uint8_t *distribution)
{
	const struct rzi_lorawan_network_ops *net = rzi_lorawan_backend.network;
	int rc;

	switch (setting) {
	case RZI_LORAWAN_PREJOIN_ADR:
		return net->set_adr(value);
	case RZI_LORAWAN_PREJOIN_ADR_PROFILE:
		return net->set_adr_profile(value, distribution);
	case RZI_LORAWAN_PREJOIN_DATA_RATE:
		return net->set_data_rate(value);
	case RZI_LORAWAN_PREJOIN_NB_TRANS:
		return net->set_nb_trans(value);
	case RZI_LORAWAN_PREJOIN_PING_SLOT_PERIODICITY:
		return rzi_lorawan_backend.class_b->set_ping_slot_periodicity(value);
	case RZI_LORAWAN_PREJOIN_CLASS:
		rc = rzi_lorawan_backend.base.set_class(value);
		if (rc == 0) {
			rzi_lorawan_note_class(value);
		}
		return rc;
	default:
		return -RZI_ERR_INVALID;
	}
}

int rzi_lorawan_prejoin_set(enum rzi_lorawan_prejoin_setting setting, uint8_t value,
			    const uint8_t *distribution)
{
	bool staging;
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	k_mutex_lock(&join_lock, K_FOREVER);
	rc = rzi_lorawan_check_ready();
	if (rc != 0) {
		goto out;
	}
	if (get_service_state() == RZI_LORAWAN_PHASE_JOINING) {
		rc = -RZI_ERR_BUSY;
		goto out;
	}
	staging = get_service_state() == RZI_LORAWAN_PHASE_READY;
	if (staging || setting == RZI_LORAWAN_PREJOIN_DATA_RATE) {
		rc = validate_prejoin_rate(setting, value, distribution, staging);
		if (rc != 0) {
			goto out;
		}
	}
	if (!staging) {
		rc = apply_setting(setting, value, distribution);
		goto out;
	}
	if (BIT(setting) & UPLINK_POLICY) {
		prejoin.requested &= ~UPLINK_POLICY;
	}
	prejoin.requested |= BIT(setting);
	prejoin.values[setting] = value;
	if (setting == RZI_LORAWAN_PREJOIN_ADR_PROFILE && value == RZI_LORAWAN_ADR_CUSTOM) {
		memcpy(prejoin.distribution, distribution, sizeof(prejoin.distribution));
	}
out:
	k_mutex_unlock(&join_lock);
	return rc;
}

/* Called under join_lock, before the JOINED state or any callback becomes visible. */
static void finish_prejoin(uint32_t generation)
{
	static const enum rzi_lorawan_prejoin_setting order[] = {
		RZI_LORAWAN_PREJOIN_ADR,
		RZI_LORAWAN_PREJOIN_ADR_PROFILE,
		RZI_LORAWAN_PREJOIN_DATA_RATE,
		RZI_LORAWAN_PREJOIN_NB_TRANS,
		RZI_LORAWAN_PREJOIN_PING_SLOT_PERIODICITY,
		RZI_LORAWAN_PREJOIN_CLASS,
	};
	struct rzi_lorawan_prejoin_result result = {.requested = prejoin.requested};
	bool policy_failed = false;

	if (!result.requested || generation != (uint32_t)atomic_get(&join_generation)) {
		return;
	}
	for (size_t i = 0; i < ARRAY_SIZE(order); ++i) {
		enum rzi_lorawan_prejoin_setting setting = order[i];
		uint8_t value = prejoin.values[setting];
		int rc;

		if (!(result.requested & BIT(setting))) {
			continue;
		}
		if (generation != (uint32_t)atomic_get(&join_generation)) {
			break;
		}
		if ((setting == RZI_LORAWAN_PREJOIN_NB_TRANS && policy_failed) ||
		    (setting == RZI_LORAWAN_PREJOIN_CLASS && value == RZI_LORAWAN_CLASS_B &&
		     result.errors[RZI_LORAWAN_PREJOIN_PING_SLOT_PERIODICITY] != 0)) {
			result.errors[setting] = -RZI_ERR_INVALID_STATE;
			continue;
		}
		rc = validate_prejoin_rate(setting, value, prejoin.distribution, false);
		if (rc == 0 && generation == (uint32_t)atomic_get(&join_generation)) {
			result.attempted |= BIT(setting);
			rc = apply_setting(setting, value, prejoin.distribution);
		}
		result.errors[setting] = rc;
		if (BIT(setting) & UPLINK_POLICY) {
			policy_failed = rc != 0;
		}
	}
	prejoin.requested = 0;
	if (generation == (uint32_t)atomic_get(&join_generation)) {
		prejoin_result = result;
		result_generation = generation;
	}
}

int rzi_lorawan_get_prejoin_result(struct rzi_lorawan_prejoin_result *result)
{
	int rc = rzi_lorawan_check_thread();

	if (rc != 0 || result == NULL) {
		return rc != 0 ? rc : -RZI_ERR_INVALID;
	}
	k_mutex_lock(&join_lock, K_FOREVER);
	rc = rzi_lorawan_check_ready();
	if (rc == 0) {
		if (!rzi_lorawan_backend.prejoin_region_rates) {
			rc = -RZI_ERR_NOT_SUPPORTED;
		} else if (!prejoin_result.requested ||
			   get_service_state() != RZI_LORAWAN_PHASE_JOINED ||
			   result_generation != (uint32_t)atomic_get(&join_generation)) {
			rc = -RZI_ERR_NO_DATA;
		} else {
			*result = prejoin_result;
		}
	}
	k_mutex_unlock(&join_lock);
	return rc;
}

static bool update_state_from_backend(const struct rzi_lorawan_backend_event *event)
{
	switch (event->type) {
	case RZI_LORAWAN_BACKEND_RESET: {
		bool joined = false;
		uint32_t generation;

		/*
		 * A join started after the reset supersedes its state change. Report
		 * the reset or the reconfiguration error to the application either way.
		 */
		k_mutex_lock(&join_lock, K_FOREVER);
		generation = (uint32_t)atomic_get(&join_generation);
		if (event->join_generation == generation &&
		    !(get_service_state() == RZI_LORAWAN_PHASE_JOINING &&
		      active_join_generation == generation)) {
			rzi_lorawan_credentials_set_join_active(false);
			if (event->error != 0) {
				rzi_lorawan_note_class(RZI_LORAWAN_CLASS_A);
				transition_state(RZI_LORAWAN_PHASE_STARTING);
			} else if (rzi_lorawan_backend.base.is_joined(&joined) == 0 && joined) {
				if (get_service_state() == RZI_LORAWAN_PHASE_JOINING) {
					finish_prejoin(generation);
				}
				if (generation == (uint32_t)atomic_get(&join_generation)) {
					transition_state(RZI_LORAWAN_PHASE_JOINED);
				}
			} else {
				transition_state(RZI_LORAWAN_PHASE_READY);
			}
		}
		k_mutex_unlock(&join_lock);
		break;
	}
	case RZI_LORAWAN_BACKEND_JOINED: {
		bool joined = false;
		bool current;

		k_mutex_lock(&join_lock, K_FOREVER);
		/* A query can be temporarily unavailable in modem test mode. */
		current = get_service_state() != RZI_LORAWAN_PHASE_STARTING &&
			  (rzi_lorawan_backend.base.is_joined(&joined) != 0 || joined) &&
			  event->join_generation == (uint32_t)atomic_get(&join_generation);
		if (current && prejoin.requested) {
			current = get_service_state() == RZI_LORAWAN_PHASE_JOINING &&
				  active_join_generation == event->join_generation;
		}
		if (current && prejoin.requested) {
			finish_prejoin(event->join_generation);
			current = event->join_generation == (uint32_t)atomic_get(&join_generation);
		}
		if (current) {
			rzi_lorawan_credentials_set_join_active(false);
			transition_state(RZI_LORAWAN_PHASE_JOINED);
		}
		k_mutex_unlock(&join_lock);
		return current;
	}
	case RZI_LORAWAN_BACKEND_DOWNDATA:
		last_rssi_dbm = event->downlink.rssi_dbm;
		last_snr_quarter_db = event->downlink.snr_quarter_db;
		last_downlink_valid = true;
		break;
	default:
		break;
	}
	return true;
}

static void dispatch(const struct rzi_lorawan_backend_event *event)
{
	struct callback_slot subscribers[CONFIG_RZI_LORAWAN_MAX_CALLBACKS] = {0};
	const struct rzi_lorawan_service *attached[SERVICE_MAX];
	struct rzi_lorawan_event public_event;
	size_t count = 0;
	size_t attached_count;
	bool deliver;
	bool abort_uplink = event->type == RZI_LORAWAN_BACKEND_RESET && event->reset_aborted_uplink;
	bool active = atomic_get(&backend_state) != 0;
	bool deliver_source = active || event->type != RZI_LORAWAN_BACKEND_RESET;

	if (!active && !abort_uplink && event->type != RZI_LORAWAN_BACKEND_STATE_CHANGED &&
	    event->type != RZI_LORAWAN_BACKEND_TXDONE) {
		return;
	}

	k_mutex_lock(&callbacks_lock, K_FOREVER);
	for (size_t i = 0; i < ARRAY_SIZE(callback_slots); ++i) {
		if (callback_slots[i].active) {
			subscribers[count++] = callback_slots[i];
		}
	}
	k_mutex_unlock(&callbacks_lock);

	if (deliver_source && !update_state_from_backend(event)) {
		return;
	}
	deliver = deliver_source && event_from_backend(event, &public_event);
	for (size_t i = 0; i < count; ++i) {
		const struct rzi_lorawan_callbacks *callbacks = &subscribers[i].callbacks;

		if (abort_uplink && callbacks->on_event != NULL) {
			const struct rzi_lorawan_event aborted = {
				.type = RZI_LORAWAN_EVENT_TXDONE,
				.tx.status = RZI_LORAWAN_EVENT_TXDONE_NOT_SENT,
				.tx.error = -RZI_ERR_IO,
			};

			callbacks->on_event(&aborted, callbacks->user_data);
		}
		if (deliver && callbacks->on_event != NULL) {
			callbacks->on_event(&public_event, callbacks->user_data);
			/* A subscriber can leave the network from inside this callback. */
			if (event->type == RZI_LORAWAN_BACKEND_JOINED &&
			    event->join_generation != (uint32_t)atomic_get(&join_generation)) {
				return;
			}
		}
	}

	if (!deliver_source) {
		return;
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

/* Caller holds dispatch_lock. Replay reset and activation even if the queue was full. */
static void dispatch_deferred_lifecycle(void)
{
	k_spinlock_key_t key = k_spin_lock(&deferred_lifecycle_lock);
	struct deferred_lifecycle_events pending = deferred_lifecycle;

	deferred_lifecycle = (struct deferred_lifecycle_events){0};
	k_spin_unlock(&deferred_lifecycle_lock, key);

	if (pending.reset) {
		const struct rzi_lorawan_backend_event reset = {
			.type = RZI_LORAWAN_BACKEND_RESET,
			.error = pending.reset_error,
			.join_generation = pending.reset_generation,
			.reset_aborted_uplink = pending.reset_aborted_uplink,
			.modem_reset_count = pending.reset_count,
		};

		dispatch(&reset);
	}
	if (pending.joined) {
		const struct rzi_lorawan_backend_event joined = {
			.type = RZI_LORAWAN_BACKEND_JOINED,
			.join_generation = pending.joined_generation,
		};

		dispatch(&joined);
	}
}

static void dispatcher(void *unused1, void *unused2, void *unused3)
{
	struct rzi_lorawan_backend_event event;

	ARG_UNUSED(unused1);
	ARG_UNUSED(unused2);
	ARG_UNUSED(unused3);

	for (;;) {
		unsigned int remaining = CONFIG_RZI_LORAWAN_EVENT_QUEUE_SIZE;
		bool have_event;

		k_sem_take(&dispatch_wakeup, K_FOREVER);
		do {
			atomic_val_t lost_events;

			have_event = k_msgq_get(&events, &event, K_NO_WAIT) == 0;
			k_mutex_lock(&dispatch_lock, K_FOREVER);
			if (have_event && event.type == RZI_LORAWAN_BACKEND_BARRIER) {
				dispatch_deferred_lifecycle();
				k_mutex_unlock(&dispatch_lock);
				k_sem_give(&dispatch_drained);
				continue;
			}
			if (have_event) {
				dispatch(&event);
			}
			/* Give retained events a turn even under sustained traffic. */
			if (!have_event || --remaining == 0) {
				dispatch_deferred_lifecycle();
				remaining = CONFIG_RZI_LORAWAN_EVENT_QUEUE_SIZE;
			}
			lost_events = atomic_set(&overflow, 0);
			if (lost_events != 0) {
				const struct rzi_lorawan_backend_event error = {
					.type = RZI_LORAWAN_BACKEND_ERROR,
					.error = -RZI_ERR_OVERFLOW,
				};

				atomic_or(&dropped_events, lost_events & ~OVERFLOW_PENDING);
				dispatch(&error);
			}
			k_mutex_unlock(&dispatch_lock);
		} while (have_event);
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
	enum rzi_lorawan_phase state;
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	state = get_service_state();
	if (!atomic_get(&backend_state) || state == RZI_LORAWAN_PHASE_STOPPED ||
	    state == RZI_LORAWAN_PHASE_STARTING) {
		return -RZI_ERR_NOT_READY;
	}
	return 0;
}

int rzi_lorawan_get_state(enum rzi_lorawan_state *state)
{
	if (state == NULL) {
		return -RZI_ERR_INVALID;
	}
	if (atomic_get(&backend_state) == BACKEND_INITIALIZING) {
		*state = RZI_LORAWAN_STATE_NOT_READY;
		return 0;
	}
	switch (get_service_state()) {
	case RZI_LORAWAN_PHASE_STOPPED:
	case RZI_LORAWAN_PHASE_STARTING:
		*state = RZI_LORAWAN_STATE_NOT_READY;
		break;
	case RZI_LORAWAN_PHASE_READY:
	case RZI_LORAWAN_PHASE_JOINING:
		*state = RZI_LORAWAN_STATE_NOT_JOINED;
		break;
	case RZI_LORAWAN_PHASE_JOINED:
		*state = RZI_LORAWAN_STATE_JOINED;
		break;
	default:
		return -RZI_ERR_INVALID_STATE;
	}
	return 0;
}

int rzi_lorawan_get_dropped_event_mask(uint32_t *mask)
{
	if (mask == NULL) {
		return -RZI_ERR_INVALID;
	}
	*mask = (uint32_t)atomic_set(&dropped_events, 0);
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
	if (get_service_state() != RZI_LORAWAN_PHASE_STOPPED || atomic_get(&backend_state)) {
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
	if (get_service_state() != RZI_LORAWAN_PHASE_STOPPED || atomic_get(&backend_state)) {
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

static int stop_locked(void);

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
	if (atomic_get(&backend_state) ||
	    !atomic_cas(&service_state, RZI_LORAWAN_PHASE_STOPPED, RZI_LORAWAN_PHASE_STARTING)) {
		k_mutex_unlock(&config_lock);
		k_mutex_unlock(&lifecycle_lock);
		return -RZI_ERR_ALREADY;
	}
	publish_state(RZI_LORAWAN_PHASE_STARTING);
	rc = rzi_lorawan_config_set_region(region);
	if (rc != 0) {
		transition_state(RZI_LORAWAN_PHASE_STOPPED);
		k_mutex_unlock(&config_lock);
		k_mutex_unlock(&lifecycle_lock);
		return rc;
	}
	configured_region = region;
	bypass = configured_join_backoff_bypass;
	k_mutex_unlock(&config_lock);

	atomic_set(&backend_state, BACKEND_INITIALIZING);
	/* The backend blocks until it is configured, or fails. */
	rc = rzi_lorawan_backend.base.init(region, bypass, submit_event);
	if (rc != 0) {
		atomic_clear(&backend_state);
		transition_state(RZI_LORAWAN_PHASE_STOPPED);
	} else {
		const struct rzi_lorawan_service *attached[SERVICE_MAX];
		size_t attached_count;
		bool joined = false;

		/* A backend that restarts the modem may also report RESET. */
		k_mutex_lock(&join_lock, K_FOREVER);
		if (get_service_state() == RZI_LORAWAN_PHASE_STARTING) {
			int joined_rc = rzi_lorawan_backend.base.is_joined(&joined);

			if (joined_rc == 0 && joined) {
				transition_state(RZI_LORAWAN_PHASE_JOINED);
			} else if (joined_rc != -RZI_ERR_NOT_READY) {
				transition_state(RZI_LORAWAN_PHASE_READY);
			}
		}
		k_mutex_unlock(&join_lock);
		k_mutex_lock(&services_lock, K_FOREVER);
		attached_count = service_count;
		memcpy(attached, services, attached_count * sizeof(attached[0]));
		k_mutex_unlock(&services_lock);
		for (size_t i = 0; i < attached_count; ++i) {
			if (attached[i]->on_initialized != NULL) {
				attached[i]->on_initialized();
			}
		}
		atomic_set(&backend_state, BACKEND_STARTED);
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
	if (atomic_get(&backend_state)) {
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
		k_mutex_lock(&join_lock, K_FOREVER);
		rc = rzi_lorawan_backend.base.stop();
		if (rc == 0) {
			atomic_clear(&backend_state);
			atomic_inc(&join_generation);
			prejoin.requested = 0;
			prejoin_result.requested = 0;
		}
		k_mutex_unlock(&join_lock);
		if (rc != 0) {
			goto out_unlock_dispatch;
		}
	}
	rzi_lorawan_credentials_set_join_active(false);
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
	transition_state(RZI_LORAWAN_PHASE_STOPPED);

out_unlock_dispatch:
	k_mutex_unlock(&dispatch_lock);
	if (rc != 0) {
		return rc;
	}
	/* Drain accepted completions on their documented dispatcher thread. */
	k_sem_reset(&dispatch_drained);
	k_msgq_put(&events, &barrier, K_FOREVER);
	k_sem_give(&dispatch_wakeup);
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

int rzi_lorawan_join(void)
{
	struct rzi_lorawan_join_config config;
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}

	k_mutex_lock(&join_lock, K_FOREVER);
	rc = atomic_get(&backend_state) == BACKEND_STARTED ? check_context() : -RZI_ERR_NOT_READY;
	if (rc == 0 && get_service_state() != RZI_LORAWAN_PHASE_READY) {
		rc = -RZI_ERR_BUSY;
	}
	if (rc == 0) {
		rzi_lorawan_credentials_set_join_active(true);
		rc = rzi_lorawan_credentials_build_config(&config);
		if (rc == 0) {
			atomic_val_t previous_generation = atomic_inc(&join_generation);
			atomic_val_t request_generation =
				(atomic_val_t)((uintptr_t)previous_generation + 1U);

			active_join_generation = (uint32_t)request_generation;
			transition_state(RZI_LORAWAN_PHASE_JOINING);
			rc = rzi_lorawan_backend.base.join(&config);
			if (rc != 0) {
				/* A rejected join must not supersede a reset waiting for dispatch.
				 */
				(void)atomic_cas(&join_generation, request_generation,
						 previous_generation);
				transition_state(RZI_LORAWAN_PHASE_READY);
			}
		}
		if (rc != 0) {
			rzi_lorawan_credentials_set_join_active(false);
		}
	}
	k_mutex_unlock(&join_lock);
	return rc;
}

/* Caller holds dispatch_lock, then join_lock. */
static int leave_network(void)
{
	int rc = rzi_lorawan_backend.base.leave();

	if (rc == 0) {
		atomic_inc(&join_generation);
		rzi_lorawan_credentials_set_join_active(false);
		k_mutex_lock(&config_lock, K_FOREVER);
		update_class_c_power_locked(false);
		k_mutex_unlock(&config_lock);
		transition_state(RZI_LORAWAN_PHASE_READY);
	}
	return rc;
}

int rzi_lorawan_cancel_join(void)
{
	bool joined = false;
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}

	k_mutex_lock(&dispatch_lock, K_FOREVER);
	k_mutex_lock(&join_lock, K_FOREVER);
	if (atomic_get(&backend_state) && get_service_state() == RZI_LORAWAN_PHASE_JOINING) {
		rc = rzi_lorawan_backend.base.is_joined(&joined);
		if (rc == 0) {
			rc = joined ? -RZI_ERR_ALREADY : leave_network();
		}
	}
	k_mutex_unlock(&join_lock);
	k_mutex_unlock(&dispatch_lock);
	return rc;
}

int rzi_lorawan_leave(void)
{
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}

	k_mutex_lock(&dispatch_lock, K_FOREVER);
	k_mutex_lock(&join_lock, K_FOREVER);
	rc = check_context();
	if (rc == 0) {
		rc = leave_network();
	}
	k_mutex_unlock(&join_lock);
	k_mutex_unlock(&dispatch_lock);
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
	if (!joined) {
		return -RZI_ERR_NOT_JOINED;
	}
	return prejoin.requested ? -RZI_ERR_BUSY : 0;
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
	rc = rzi_lorawan_check_thread();
	if (rc != 0) {
		return rc;
	}
	k_mutex_lock(&join_lock, K_FOREVER);
	rc = check_joined();
	if (rc == 0) {
		rc = rzi_lorawan_backend.base.send(port, data, size, type);
	}
	k_mutex_unlock(&join_lock);
	return rc;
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
	rc = rzi_lorawan_check_thread();
	if (rc != 0) {
		return rc;
	}
	k_mutex_lock(&join_lock, K_FOREVER);
	rc = check_joined();
	if (rc == 0) {
		rc = ops->send_empty(with_port, port, type);
	}
	k_mutex_unlock(&join_lock);
	return rc;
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
	if (rzi_lorawan_backend.prejoin_region_rates) {
		return rzi_lorawan_prejoin_set(RZI_LORAWAN_PREJOIN_CLASS, device_class, NULL);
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
	if (get_service_state() == RZI_LORAWAN_PHASE_STOPPED) {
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
	enum rzi_lorawan_phase state;
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (busy == NULL) {
		return -RZI_ERR_INVALID;
	}
	state = get_service_state();
	if (state == RZI_LORAWAN_PHASE_STOPPED) {
		*busy = false;
		return 0;
	}
	if (state == RZI_LORAWAN_PHASE_STARTING) {
		*busy = true;
		return 0;
	}
	return rzi_lorawan_backend.base.is_busy(busy);
}
