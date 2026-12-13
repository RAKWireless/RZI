/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief LoRaWAN service lifecycle, session control and event delivery.
 *
 * The backend queues notifications through submit_event(). The dispatcher
 * applies pending settings before delivering JOINED and reads downlink
 * payloads from the backend FIFO before calling subscribers.
 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/dlist.h>
#include <zephyr/sys/util.h>
#include <rzi/lorawan/lorawan.h>

#include "../power/power_priv.h"
#include "backend/lorawan_backend.h"
#include "lorawan_callbacks.h"
#include "lorawan_priv.h"
#include "lorawan_service.h"
#include "../common/radio_services.h"

/* --- Service locks and dispatcher synchronization ------------------------- */

/*
 * Serialize join, leave and uplink submission with session configuration.
 * Also protects the prejoin batch, its result and the last downlink metrics.
 */
static K_MUTEX_DEFINE(lorawan_session_lock);

/* One wakeup lets the dispatcher drain all queued events. */
static K_SEM_DEFINE(lorawan_dispatch_wakeup, 0, 1);

/* --- Service phase and session state -------------------------------------- */

static atomic_t lorawan_phase = ATOMIC_INIT(RZI_LORAWAN_PHASE_STOPPED);

/* Region and device class shared by the application and dispatcher. */
static bool region_config_valid;
static enum rzi_lorawan_region configured_region = RZI_LORAWAN_REGION_EU_868;
static enum rzi_lorawan_class configured_class = RZI_LORAWAN_CLASS_A;

/*
 * The event sink reads join_generation without taking lorawan_session_lock.
 * A successful leave advances it so queued results from the old session expire.
 */
static atomic_t join_generation;
static uint32_t active_join_generation;

/* requested distinguishes an unset option from a zero value. */
static struct {
	uint32_t requested;
	uint8_t values[RZI_LORAWAN_PREJOIN_SETTING_COUNT];
	uint8_t distribution[RZI_LORAWAN_DR_DISTRIBUTION_LENGTH];
} prejoin;

/* Expose the result only for the matching join. */
static struct rzi_lorawan_prejoin_result prejoin_result;
static uint32_t prejoin_result_generation;

/* Publish both measurements before the first DOWNDATA callback. */
static struct {
	bool valid;
	int16_t rssi_dbm;
	int8_t snr_db;
} last_downlink;

/* --- Pending events and loss accounting ----------------------------------- */

/* Bit 31 also signals a dropped internal event with no public type bit. */
#define OVERFLOW_PENDING BIT(31)

BUILD_ASSERT(RZI_LORAWAN_EVENT_ERROR < 31, "public event types must fit in the overflow mask");

/* The dispatcher moves pending overflow bits to the mask read by the application. */
static atomic_t pending_overflow_mask;
static atomic_t dropped_event_mask;

/* These counters accumulate independently of reads of the event mask. */
static atomic_t event_queue_drop_count;
static atomic_t modem_missed_events;
static atomic_t modem_missing_frames;

/*
 * One FIFO preserves order across event types. Reserved entries keep the first
 * notification of each public type independent of the shared slab for repeats.
 */
struct pending_event {
	sys_dnode_t node;
	struct rzi_lorawan_backend_event event;
};

static struct k_spinlock lorawan_event_queue_lock;
static sys_dlist_t pending_events = SYS_DLIST_STATIC_INIT(&pending_events);
K_MEM_SLAB_DEFINE_STATIC_TYPE(repeat_event_pool, struct pending_event,
			      CONFIG_RZI_LORAWAN_EVENT_QUEUE_SIZE);

static bool is_public_event(const struct rzi_lorawan_backend_event *event,
			    enum rzi_lorawan_event_type type)
{
	return event->kind == RZI_LORAWAN_BACKEND_PUBLIC &&
	       event->payload.notification.event.type == type;
}

static struct pending_event *reserved_slot(const struct rzi_lorawan_backend_event *event)
{
	if (event->kind == RZI_LORAWAN_BACKEND_PUBLIC) {
		static struct pending_event notifications[RZI_LORAWAN_EVENT_ERROR + 1];

		return &notifications[event->payload.notification.event.type];
	}
#ifdef CONFIG_RZI_LORAWAN_FUOTA
	static struct pending_event ready_event_slot;
	static struct pending_event fuota[RZI_LORAWAN_BACKEND_FUOTA_REBOOT_REQUESTED + 1];

	if (event->kind == RZI_LORAWAN_BACKEND_FUOTA &&
	    (unsigned int)event->payload.fuota.kind < ARRAY_SIZE(fuota)) {
		return &fuota[event->payload.fuota.kind];
	}
	if (event->kind == RZI_LORAWAN_BACKEND_STATE_CHANGED &&
	    event->payload.state == RZI_LORAWAN_PHASE_READY) {
		return &ready_event_slot;
	}
#endif
	return NULL;
}

/* With lorawan_event_queue_lock held, move a superseded event to the tail on resubmission. */
static struct pending_event *queue_entry(struct rzi_lorawan_backend_event *event)
{
	struct pending_event *entry = reserved_slot(event);

	if (entry != NULL && !sys_dnode_is_linked(&entry->node)) {
		return entry;
	}
	if (is_public_event(event, RZI_LORAWAN_EVENT_CLASS_B_STATUS) ||
	    is_public_event(event, RZI_LORAWAN_EVENT_REGIONAL_DUTY_CYCLE)) {
		struct rzi_lorawan_event *latest = &event->payload.notification.event;
		const uint8_t previous = entry->event.payload.notification.event.missed_events;

		/* Count the replaced update as well as losses reported by the backend. */
		latest->missed_events = MIN(UINT8_MAX, previous + 1 + latest->missed_events);
		sys_dlist_remove(&entry->node);
		return entry;
	}
	if (is_public_event(event, RZI_LORAWAN_EVENT_JOINED)) {
		/* Only the latest activation can still complete. */
		sys_dlist_remove(&entry->node);
		return entry;
	}

	/* Repeated request results and errors must keep their own payloads. */
	void *block;

	return k_mem_slab_alloc(&repeat_event_pool, &block, K_NO_WAIT) == 0 ? block : NULL;
}

/* Copy the event before returning to the backend. Never wait for queue space. */
static void submit_event(const struct rzi_lorawan_backend_event *source)
{
	struct rzi_lorawan_backend_event event = *source;
	struct rzi_lorawan_event *notification = &event.payload.notification.event;

	if (event.kind != RZI_LORAWAN_BACKEND_STATE_CHANGED && !rzi_radio_services_ready()) {
		return;
	}

	if (event.kind == RZI_LORAWAN_BACKEND_PUBLIC &&
	    (unsigned int)notification->type > RZI_LORAWAN_EVENT_ERROR) {
		notification->type = RZI_LORAWAN_EVENT_ERROR;
		notification->error = -RZI_ERR_BAD_MESSAGE;
	} else if (is_public_event(&event, RZI_LORAWAN_EVENT_JOINED) ||
		   is_public_event(&event, RZI_LORAWAN_EVENT_JOINFAIL)) {
		event.payload.notification.join_generation = (uint32_t)atomic_get(&join_generation);
	}

	k_spinlock_key_t key = k_spin_lock(&lorawan_event_queue_lock);
	struct pending_event *entry = queue_entry(&event);

	if (entry != NULL) {
		entry->event = event;
		sys_dlist_append(&pending_events, &entry->node);
	} else {
		atomic_or(&pending_overflow_mask,
			  OVERFLOW_PENDING | (event.kind == RZI_LORAWAN_BACKEND_PUBLIC
						      ? BIT(notification->type)
						      : 0U));
		atomic_inc(&event_queue_drop_count);
	}
	k_spin_unlock(&lorawan_event_queue_lock, key);
	k_sem_give(&lorawan_dispatch_wakeup);
}

static bool take_event(struct rzi_lorawan_backend_event *event)
{
	k_spinlock_key_t key = k_spin_lock(&lorawan_event_queue_lock);
	sys_dnode_t *node = sys_dlist_get(&pending_events);

	if (node == NULL) {
		k_spin_unlock(&lorawan_event_queue_lock, key);
		return false;
	}
	struct pending_event *entry = CONTAINER_OF(node, struct pending_event, node);

	/* Copy before unlocking so producers can immediately reuse the slot. */
	*event = entry->event;
	if (entry != reserved_slot(event)) {
		k_mem_slab_free(&repeat_event_pool, entry);
	}
	k_spin_unlock(&lorawan_event_queue_lock, key);
	return true;
}

/* --- Internal service transitions ----------------------------------------- */

/* Internal services receive phase changes in queue order, after the atomic state changes. */
static void publish_state(enum rzi_lorawan_phase state)
{
	const struct rzi_lorawan_backend_event event = {
		.kind = RZI_LORAWAN_BACKEND_STATE_CHANGED,
		.payload.state = state,
	};

	submit_event(&event);
}

static enum rzi_lorawan_phase get_service_state(void)
{
	return (enum rzi_lorawan_phase)atomic_get(&lorawan_phase);
}

bool rzi_lorawan_owns_session(void)
{
	enum rzi_lorawan_phase phase = get_service_state();

	return phase == RZI_LORAWAN_PHASE_JOINING || phase == RZI_LORAWAN_PHASE_JOINED;
}

bool rzi_lorawan_session_is_current(uint32_t generation)
{
	return get_service_state() == RZI_LORAWAN_PHASE_JOINED &&
	       generation == (uint32_t)atomic_get(&join_generation);
}

bool rzi_lorawan_session_acquire(uint32_t generation)
{
	k_mutex_lock(&lorawan_session_lock, K_FOREVER);
	if (!rzi_lorawan_session_is_current(generation)) {
		k_mutex_unlock(&lorawan_session_lock);
		return false;
	}
	return true;
}

void rzi_lorawan_session_release(void)
{
	k_mutex_unlock(&lorawan_session_lock);
}

static void transition_state(enum rzi_lorawan_phase next)
{
	enum rzi_lorawan_phase previous =
		(enum rzi_lorawan_phase)atomic_set(&lorawan_phase, (atomic_val_t)next);

	if (previous != next) {
		publish_state(next);
	}
}

/* --- Settings staged before join ------------------------------------------ */

/* ADR, an ADR profile and a fixed data rate compete for the same uplink policy. */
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
	/* Staging uses regional limits. Applying the batch uses currently enabled rates. */
	rc = staging ? rzi_lorawan_backend.prejoin->get_region_data_rates(&mask)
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

static void note_class_locked(enum rzi_lorawan_class device_class)
{
	configured_class = device_class;
	rzi_power_set_class_c_active(device_class == RZI_LORAWAN_CLASS_C);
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
			note_class_locked(value);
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
	k_mutex_lock(&lorawan_session_lock, K_FOREVER);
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
	/* The most recent uplink policy wins. Keep independent settings in the batch. */
	if (BIT(setting) & UPLINK_POLICY) {
		prejoin.requested &= ~UPLINK_POLICY;
	}
	prejoin.requested |= BIT(setting);
	prejoin.values[setting] = value;
	if (setting == RZI_LORAWAN_PREJOIN_ADR_PROFILE && value == RZI_LORAWAN_ADR_CUSTOM) {
		memcpy(prejoin.distribution, distribution, sizeof(prejoin.distribution));
	}
out:
	k_mutex_unlock(&lorawan_session_lock);
	return rc;
}

/*
 * Apply the batch once under lorawan_session_lock, before publishing JOINED. NbTrans
 * depends on the uplink policy, and Class B depends on the ping-slot setting.
 * A failed prerequisite skips only the dependent operation.
 */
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
		prejoin_result_generation = generation;
	}
}

int rzi_lorawan_get_prejoin_result(struct rzi_lorawan_prejoin_result *result)
{
	int rc = rzi_lorawan_check_thread();

	if (rc != 0 || result == NULL) {
		return rc != 0 ? rc : -RZI_ERR_INVALID;
	}
	k_mutex_lock(&lorawan_session_lock, K_FOREVER);
	rc = rzi_lorawan_check_ready();
	if (rc == 0) {
		if (!rzi_lorawan_backend.prejoin) {
			rc = -RZI_ERR_NOT_SUPPORTED;
		} else if (!prejoin_result.requested ||
			   get_service_state() != RZI_LORAWAN_PHASE_JOINED ||
			   prejoin_result_generation != (uint32_t)atomic_get(&join_generation)) {
			rc = -RZI_ERR_NO_DATA;
		} else {
			*result = prejoin_result;
		}
	}
	k_mutex_unlock(&lorawan_session_lock);
	return rc;
}

/* --- Join completion and event delivery ----------------------------------- */

static bool apply_joined(const struct rzi_lorawan_backend_notification *notification)
{
	bool joined = false;
	bool current;

	k_mutex_lock(&lorawan_session_lock, K_FOREVER);
	/* In test mode, a failed session query does not invalidate a JOINED event. */
	current = get_service_state() != RZI_LORAWAN_PHASE_STARTING &&
		  (rzi_lorawan_backend.base.is_joined(&joined) != 0 || joined) &&
		  notification->join_generation == (uint32_t)atomic_get(&join_generation);
	if (current && prejoin.requested) {
		/* Only the join that owns this batch may apply it. */
		current = get_service_state() == RZI_LORAWAN_PHASE_JOINING &&
			  active_join_generation == notification->join_generation;
	}
	if (current && prejoin.requested) {
		finish_prejoin(notification->join_generation);
		current = notification->join_generation == (uint32_t)atomic_get(&join_generation);
	}
	if (current) {
		rzi_lorawan_credentials_set_join_active(false);
		transition_state(RZI_LORAWAN_PHASE_JOINED);
	}
	k_mutex_unlock(&lorawan_session_lock);
	return current;
}

static bool notification_is_current(const struct rzi_lorawan_backend_notification *notification)
{
	return (notification->event.type != RZI_LORAWAN_EVENT_JOINED &&
		notification->event.type != RZI_LORAWAN_EVENT_JOINFAIL) ||
	       notification->join_generation == (uint32_t)atomic_get(&join_generation);
}

static void notify_services(const struct rzi_lorawan_backend_event *event)
{
	STRUCT_SECTION_FOREACH(rzi_lorawan_service, service) {
		if (service->on_event != NULL) {
			service->on_event(event);
		}
	}
}

/* One dispatcher preserves event order. Leave can run during any callback. */
static void dispatch(const struct rzi_lorawan_backend_event *event)
{
	const struct rzi_lorawan_backend_notification *notification = &event->payload.notification;
	struct rzi_lorawan_subscribers subscribers;
	const struct rzi_lorawan_event *result = &notification->event;

	if (event->kind != RZI_LORAWAN_BACKEND_PUBLIC) {
		notify_services(event);
		return;
	}

	rzi_lorawan_callbacks_snapshot(&subscribers);
	if (result->type == RZI_LORAWAN_EVENT_JOINED && !apply_joined(notification)) {
		return;
	}
	if (result->type == RZI_LORAWAN_EVENT_DOWNDATA) {
		k_mutex_lock(&lorawan_session_lock, K_FOREVER);
		last_downlink.rssi_dbm = result->downlink.rssi_dbm;
		last_downlink.snr_db = result->downlink.snr_db;
		last_downlink.valid = true;
		k_mutex_unlock(&lorawan_session_lock);
	}

	/* A subscriber can leave, invalidating this join for later subscribers. */
	for (size_t i = 0; i < subscribers.count && notification_is_current(notification); i++) {
		const struct rzi_lorawan_callbacks *subscriber = &subscribers.entries[i];

		subscriber->on_event(result, subscriber->user_data);
	}
	if (notification_is_current(notification)) {
		notify_services(event);
	}
}

/*
 * One DOWNDATA notification can cover several frames. The backend releases
 * its lock before dispatch. Reuse the buffer only after all callbacks return.
 */
static void dispatch_downlinks(struct rzi_lorawan_backend_event *event)
{
	struct rzi_lorawan_event *result = &event->payload.notification.event;
	uint8_t data[RZI_LORAWAN_MAX_PAYLOAD];
	uint8_t remaining;

	do {
		int rc = rzi_lorawan_backend.base.get_downlink(&result->downlink, data, &remaining);

		if (rc != 0) {
			result->type = RZI_LORAWAN_EVENT_ERROR;
			result->error = rc;
			dispatch(event);
			return;
		}
		dispatch(event);
	} while (remaining != 0);
}

static void dispatcher(void *unused1, void *unused2, void *unused3)
{
	struct rzi_lorawan_backend_event event;

	ARG_UNUSED(unused1);
	ARG_UNUSED(unused2);
	ARG_UNUSED(unused3);

	for (;;) {
		k_sem_take(&lorawan_dispatch_wakeup, K_FOREVER);
		bool received;

		do {
			received = take_event(&event);
			if (received && is_public_event(&event, RZI_LORAWAN_EVENT_DOWNDATA)) {
				dispatch_downlinks(&event);
			} else if (received) {
				dispatch(&event);
			}
			/* A burst of losses must not starve queued completions. */
			atomic_val_t lost = atomic_clear(&pending_overflow_mask);

			if (lost) {
				atomic_or(&dropped_event_mask, lost & ~OVERFLOW_PENDING);
				dispatch(&(struct rzi_lorawan_backend_event){
					.kind = RZI_LORAWAN_BACKEND_PUBLIC,
					.payload.notification.event.type = RZI_LORAWAN_EVENT_ERROR,
					.payload.notification.event.error = -RZI_ERR_OVERFLOW,
				});
			}
		} while (received);
	}
}

K_THREAD_DEFINE(rzi_lorawan_dispatcher, CONFIG_RZI_LORAWAN_DISPATCHER_STACK_SIZE, dispatcher, NULL,
		NULL, NULL, CONFIG_RZI_LORAWAN_DISPATCHER_PRIORITY, 0, 0);

/* --- Thread context and public service state ------------------------------ */

int rzi_lorawan_check_thread(void)
{
	return k_is_in_isr() ? -RZI_ERR_ISR : 0;
}

int rzi_lorawan_check_ready(void)
{
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	return rzi_radio_services_ready() ? 0 : -RZI_ERR_NOT_READY;
}

int rzi_lorawan_get_state(enum rzi_lorawan_state *state)
{
	if (state == NULL) {
		return -RZI_ERR_INVALID;
	}
	if (!rzi_radio_services_ready()) {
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

/* --- Event loss statistics ------------------------------------------------ */

void rzi_lorawan_note_modem_loss(unsigned int count, bool downlink)
{
	atomic_add(downlink ? &modem_missing_frames : &modem_missed_events, count);
}

int rzi_lorawan_get_event_stats(struct rzi_lorawan_event_stats *stats)
{
	if (stats == NULL) {
		return -RZI_ERR_INVALID;
	}
	stats->modem_missed_events = (uint32_t)atomic_get(&modem_missed_events);
	stats->modem_missing_frames = (uint32_t)atomic_get(&modem_missing_frames);
	stats->queue_drops = (uint32_t)atomic_get(&event_queue_drop_count);
	return 0;
}

int rzi_lorawan_get_dropped_event_mask(uint32_t *mask)
{
	if (mask == NULL) {
		return -RZI_ERR_INVALID;
	}
	*mask = (uint32_t)atomic_set(&dropped_event_mask, 0);
	return 0;
}

/* --- Configuration and backend requirements ------------------------------- */

void rzi_lorawan_note_class(enum rzi_lorawan_class device_class)
{
	k_mutex_lock(&lorawan_session_lock, K_FOREVER);
	note_class_locked(device_class);
	k_mutex_unlock(&lorawan_session_lock);
}

int rzi_lorawan_set_region(enum rzi_lorawan_region region)
{
	const struct rzi_lorawan_base_ops *base = &rzi_lorawan_backend.base;
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if ((unsigned int)region > RZI_LORAWAN_REGION_RU_864) {
		return -RZI_ERR_INVALID;
	}

	k_mutex_lock(&lorawan_session_lock, K_FOREVER);
	if (!rzi_radio_services_ready()) {
		rc = -RZI_ERR_NOT_READY;
	} else if (get_service_state() != RZI_LORAWAN_PHASE_READY) {
		/* Also covers the interval before LBM starts its first JOIN task. */
		rc = -RZI_ERR_BUSY;
	} else if (base->set_region == NULL) {
		rc = -RZI_ERR_NOT_SUPPORTED;
	} else {
		rc = base->set_region(region);
	}
	if (rc == 0) {
		rc = rzi_lorawan_config_set_region(region);
		if (rc == 0) {
			configured_region = region;
			region_config_valid = true;
		} else if (base->set_region(configured_region) != 0) {
			/* Fail closed until a later set_region reconciles both values. */
			region_config_valid = false;
			rc = -RZI_ERR_IO;
		}
	}
	k_mutex_unlock(&lorawan_session_lock);
	return rc;
}

int rzi_lorawan_set_join_backoff_bypass(bool enabled)
{
	int rc = rzi_lorawan_check_ready();

	if (rc != 0) {
		return rc;
	}
	if (!rzi_lorawan_backend.base.set_join_backoff_bypass) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	return rzi_lorawan_backend.base.set_join_backoff_bypass(enabled);
}

static __maybe_unused bool capability_matches(uint32_t capability, const void *ops)
{
	return ((rzi_lorawan_backend.capabilities & capability) != 0U) == (ops != NULL);
}

static void check_backend_contract(void)
{
	const struct rzi_lorawan_prejoin_ops *prejoin __maybe_unused = rzi_lorawan_backend.prejoin;
	const struct rzi_lorawan_network_ops *net __maybe_unused = rzi_lorawan_backend.network;

	__ASSERT(prejoin == NULL || prejoin->get_region_data_rates != NULL,
		 "prejoin ops must provide regional data rates");
	__ASSERT(prejoin == NULL || net == NULL || net->get_enabled_data_rates != NULL ||
			 (net->set_data_rate == NULL && net->set_adr_profile == NULL),
		 "staged data rate settings require enabled data rates");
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

/* --- One-time attachment from rzi_init() ---------------------------------- */

int rzi_lorawan_prepare(void)
{
	enum rzi_lorawan_region region;
	bool joined = false;
	int rc;

	check_backend_contract();
	rc = rzi_lorawan_config_get_region(&region);
	if (rc != 0) {
		return rc;
	}

	transition_state(RZI_LORAWAN_PHASE_STARTING);
	rc = rzi_lorawan_backend.base.init(region, submit_event);
	if (rc != 0) {
		transition_state(RZI_LORAWAN_PHASE_STOPPED);
		return rc;
	}

	k_mutex_lock(&lorawan_session_lock, K_FOREVER);
	configured_region = region;
	region_config_valid = true;
	rc = rzi_lorawan_backend.base.is_joined(&joined);
	if (rc != 0) {
		transition_state(RZI_LORAWAN_PHASE_STOPPED);
		k_mutex_unlock(&lorawan_session_lock);
		return rc;
	}
	transition_state(joined ? RZI_LORAWAN_PHASE_JOINED : RZI_LORAWAN_PHASE_READY);
	k_mutex_unlock(&lorawan_session_lock);

	/* Attach internal consumers before the public startup gate opens. */
	STRUCT_SECTION_FOREACH(rzi_lorawan_service, service) {
		if (service->on_initialized != NULL) {
			service->on_initialized();
		}
	}
	return 0;
}

/* --- Join and leave ------------------------------------------------------- */

int rzi_lorawan_join(void)
{
	struct rzi_lorawan_join_config config;
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}

	k_mutex_lock(&lorawan_session_lock, K_FOREVER);
	rc = rzi_lorawan_check_ready();
	if (rc == 0 && !region_config_valid) {
		rc = -RZI_ERR_NOT_READY;
	}
	if (rc == 0 && get_service_state() != RZI_LORAWAN_PHASE_READY) {
		rc = -RZI_ERR_BUSY;
	}
	if (rc == 0) {
		rzi_lorawan_credentials_set_join_active(true);
		rc = rzi_lorawan_credentials_build_config(configured_region, &config);
		if (rc == 0) {
			/* The backend may submit JOINED before its join call returns. */
			atomic_val_t previous_generation = atomic_inc(&join_generation);
			atomic_val_t request_generation =
				(atomic_val_t)((uintptr_t)previous_generation + 1U);

			active_join_generation = (uint32_t)request_generation;
			transition_state(RZI_LORAWAN_PHASE_JOINING);
			rc = rzi_lorawan_backend.base.join(&config);
			if (rc != 0) {
				/* A rejected request does not start a new generation. */
				(void)atomic_cas(&join_generation, request_generation,
						 previous_generation);
				transition_state(RZI_LORAWAN_PHASE_READY);
			}
		}
		if (rc != 0) {
			rzi_lorawan_credentials_set_join_active(false);
		}
	}
	k_mutex_unlock(&lorawan_session_lock);
	return rc;
}

int rzi_lorawan_leave(void)
{
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}

	k_mutex_lock(&lorawan_session_lock, K_FOREVER);
	rc = rzi_lorawan_check_ready();
	if (rc == 0 && rzi_lorawan_owns_session()) {
		/* Leave cancels pending activation or ends an established session. */
		rc = rzi_lorawan_backend.base.leave();
		if (rc == 0) {
			atomic_inc(&join_generation);
			rzi_lorawan_credentials_set_join_active(false);
			note_class_locked(RZI_LORAWAN_CLASS_A);
			transition_state(RZI_LORAWAN_PHASE_READY);
		}
	}
	k_mutex_unlock(&lorawan_session_lock);
	return rc;
}

/* --- Uplink validation and submission ------------------------------------- */

static bool message_type_valid(enum rzi_lorawan_message_type type)
{
	return type == RZI_LORAWAN_MSG_UNCONFIRMED || type == RZI_LORAWAN_MSG_CONFIRMED;
}

static int check_joined(void)
{
	bool joined = false;
	int rc = rzi_lorawan_check_ready();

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
	/* The modem may already be joined while the dispatcher still has settings to apply. */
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
	k_mutex_lock(&lorawan_session_lock, K_FOREVER);
	rc = check_joined();
	if (rc == 0) {
		rc = rzi_lorawan_backend.base.send(port, data, size, type);
	}
	k_mutex_unlock(&lorawan_session_lock);
	return rc;
}

int rzi_lorawan_send_empty(bool with_port, uint8_t port, enum rzi_lorawan_message_type type)
{
	const struct rzi_lorawan_network_ops *ops = rzi_lorawan_backend.network;
	int rc;

	if ((with_port && (port == 0 || port > 223)) || !message_type_valid(type)) {
		return -RZI_ERR_INVALID;
	}
	rc = rzi_lorawan_check_ready();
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
	k_mutex_lock(&lorawan_session_lock, K_FOREVER);
	rc = check_joined();
	if (rc == 0) {
		rc = ops->send_empty(with_port, port, type);
	}
	k_mutex_unlock(&lorawan_session_lock);
	return rc;
}

/* --- Device class and session queries ------------------------------------- */

int rzi_lorawan_set_class(enum rzi_lorawan_class device_class)
{
	int rc;

	if ((unsigned int)device_class > RZI_LORAWAN_CLASS_C) {
		return -RZI_ERR_INVALID;
	}
	rc = rzi_lorawan_check_ready();
	if (rc != 0) {
		return rc;
	}
	if ((device_class == RZI_LORAWAN_CLASS_B &&
	     (rzi_lorawan_backend.capabilities & RZI_LORAWAN_CAP_CLASS_B) == 0U) ||
	    (device_class == RZI_LORAWAN_CLASS_C &&
	     (rzi_lorawan_backend.capabilities & RZI_LORAWAN_CAP_CLASS_C) == 0U)) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	if (rzi_lorawan_backend.prejoin) {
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
	rc = rzi_lorawan_check_ready();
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
	k_mutex_lock(&lorawan_session_lock, K_FOREVER);
	if (get_service_state() == RZI_LORAWAN_PHASE_STOPPED) {
		rc = rzi_lorawan_config_get_region(&configured_region);
	} else if (!region_config_valid) {
		rc = -RZI_ERR_NOT_READY;
	}
	if (rc == 0) {
		*region = configured_region;
	}
	k_mutex_unlock(&lorawan_session_lock);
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
	k_mutex_lock(&lorawan_session_lock, K_FOREVER);
	*device_class = configured_class;
	k_mutex_unlock(&lorawan_session_lock);
	return 0;
}

/* --- Last downlink measurements ------------------------------------------- */

int rzi_lorawan_get_last_rssi(int16_t *rssi_dbm)
{
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (rssi_dbm == NULL) {
		return -RZI_ERR_INVALID;
	}
	k_mutex_lock(&lorawan_session_lock, K_FOREVER);
	if (last_downlink.valid) {
		*rssi_dbm = last_downlink.rssi_dbm;
	} else {
		rc = -RZI_ERR_NO_DATA;
	}
	k_mutex_unlock(&lorawan_session_lock);
	return rc;
}

int rzi_lorawan_get_last_snr(int8_t *snr_db)
{
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (snr_db == NULL) {
		return -RZI_ERR_INVALID;
	}
	k_mutex_lock(&lorawan_session_lock, K_FOREVER);
	if (last_downlink.valid) {
		*snr_db = last_downlink.snr_db;
	} else {
		rc = -RZI_ERR_NO_DATA;
	}
	k_mutex_unlock(&lorawan_session_lock);
	return rc;
}

/* --- Backend version and activity ----------------------------------------- */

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
