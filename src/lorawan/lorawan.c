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
#include <zephyr/logging/log.h>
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

LOG_MODULE_REGISTER(rzi_lorawan, LOG_LEVEL_WRN);

/* --- Service locks and dispatcher synchronization ------------------------- */

/*
 * Serialize join, leave and uplink submission with session configuration.
 * Also protects the prejoin batch, its result and the last downlink metrics.
 */
K_MUTEX_DEFINE(lorawan_session_lock);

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

/* requested distinguishes an unset option from a zero value. */
static struct {
	uint32_t requested;
	uint8_t values[RZI_LORAWAN_PREJOIN_SETTING_COUNT];
	uint8_t distribution[RZI_LORAWAN_DR_DISTRIBUTION_LENGTH];
} prejoin;

/* A successful leave clears requested without discarding unapplied settings. */
static struct rzi_lorawan_prejoin_result prejoin_result;

/* Publish both measurements before the first DOWNDATA callback. */
static struct {
	bool valid;
	int16_t rssi_dbm;
	int8_t snr_db;
} last_downlink;

/* --- Pending events ------------------------------------------------------ */

#define LAST_PUBLIC_EVENT RZI_LORAWAN_EVENT_NO_DOWNLINK_THRESHOLD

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
		static struct pending_event
			notifications[LAST_PUBLIC_EVENT - RZI_LORAWAN_EVENT_JOINED + 1];
		const enum rzi_lorawan_event_type type = event->payload.notification.event.type;

		return &notifications[type - RZI_LORAWAN_EVENT_JOINED];
	}
#ifdef CONFIG_RZI_LORAWAN_FUOTA
	static struct pending_event ready_event_slot;
	static struct pending_event fuota[RZI_LORAWAN_BACKEND_FUOTA_EXCHANGE_DUE + 1];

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
static struct pending_event *queue_entry(const struct rzi_lorawan_backend_event *event)
{
	struct pending_event *entry = reserved_slot(event);

	if (entry != NULL && !sys_dnode_is_linked(&entry->node)) {
		return entry;
	}
	if (is_public_event(event, RZI_LORAWAN_EVENT_CLASS_B_STATUS) ||
	    is_public_event(event, RZI_LORAWAN_EVENT_REGIONAL_DUTY_CYCLE) ||
	    is_public_event(event, RZI_LORAWAN_EVENT_JOINED)) {
		/* Keep only the latest state or successful activation. */
		sys_dlist_remove(&entry->node);
		return entry;
	}

	/* Repeated request results must keep their own payloads. */
	void *block;

	return k_mem_slab_alloc(&repeat_event_pool, &block, K_NO_WAIT) == 0 ? block : NULL;
}

int rzi_lorawan_service_post(const struct rzi_lorawan_backend_event *event)
{
	k_spinlock_key_t key = k_spin_lock(&lorawan_event_queue_lock);
	struct pending_event *entry = queue_entry(event);

	if (entry != NULL) {
		entry->event = *event;
		sys_dlist_append(&pending_events, &entry->node);
	}
	k_spin_unlock(&lorawan_event_queue_lock, key);

	if (entry == NULL) {
		return -RZI_ERR_BUSY;
	}
	k_sem_give(&lorawan_dispatch_wakeup);
	return 0;
}

/* Copy the event before returning to the backend. Never wait for queue space. */
static void submit_event(const struct rzi_lorawan_backend_event *source)
{
	struct rzi_lorawan_backend_event event = *source;
	const struct rzi_lorawan_event *notification = &event.payload.notification.event;

	if (event.kind != RZI_LORAWAN_BACKEND_STATE_CHANGED && !rzi_radio_services_ready()) {
		return;
	}

	if (event.kind == RZI_LORAWAN_BACKEND_PUBLIC &&
	    (notification->type < RZI_LORAWAN_EVENT_JOINED ||
	     notification->type > LAST_PUBLIC_EVENT)) {
		LOG_ERR("Invalid LoRaWAN event type %d", notification->type);
		return;
	}
	if (is_public_event(&event, RZI_LORAWAN_EVENT_JOINED) ||
	    is_public_event(&event, RZI_LORAWAN_EVENT_JOINFAIL)) {
		event.payload.notification.join_generation = (uint32_t)atomic_get(&join_generation);
	}

	if (rzi_lorawan_service_post(&event) != 0) {
		if (event.kind == RZI_LORAWAN_BACKEND_PUBLIC) {
			LOG_WRN_RATELIMIT("Queue full, dropped LoRaWAN event %d",
					  notification->type);
		} else {
			LOG_WRN_RATELIMIT("Queue full, dropped internal event kind %d", event.kind);
		}
	}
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
 * The caller validates JOINED and holds lorawan_session_lock for the entire batch.
 * NbTrans depends on the uplink policy, and Class B depends on the ping-slot setting.
 * A failed prerequisite skips only the dependent operation.
 */
static void finish_prejoin_locked(void)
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

	for (size_t i = 0; i < ARRAY_SIZE(order); ++i) {
		enum rzi_lorawan_prejoin_setting setting = order[i];
		uint8_t value = prejoin.values[setting];
		int rc;

		if (!(result.requested & BIT(setting))) {
			continue;
		}
		if ((setting == RZI_LORAWAN_PREJOIN_NB_TRANS && policy_failed) ||
		    (setting == RZI_LORAWAN_PREJOIN_CLASS && value == RZI_LORAWAN_CLASS_B &&
		     result.errors[RZI_LORAWAN_PREJOIN_PING_SLOT_PERIODICITY] != 0)) {
			result.errors[setting] = -RZI_ERR_INVALID_STATE;
			continue;
		}
		rc = validate_prejoin_rate(setting, value, prejoin.distribution, false);
		if (rc == 0) {
			result.attempted |= BIT(setting);
			rc = apply_setting(setting, value, prejoin.distribution);
		}
		result.errors[setting] = rc;
		if (BIT(setting) & UPLINK_POLICY) {
			policy_failed = rc != 0;
		}
	}
	prejoin.requested = 0;
	prejoin_result = result;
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
			   get_service_state() != RZI_LORAWAN_PHASE_JOINED) {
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
	enum rzi_lorawan_phase phase;
	bool joined = false;
	bool current;

	k_mutex_lock(&lorawan_session_lock, K_FOREVER);
	phase = get_service_state();
	/* In test mode, a failed session query does not invalidate a JOINED event. */
	current = phase != RZI_LORAWAN_PHASE_STARTING &&
		  notification->join_generation == (uint32_t)atomic_get(&join_generation) &&
		  (!prejoin.requested || phase == RZI_LORAWAN_PHASE_JOINING) &&
		  (rzi_lorawan_backend.base.is_joined(&joined) != 0 || joined);
	if (current) {
		if (prejoin.requested) {
			finish_prejoin_locked();
		}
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

	if (rzi_lorawan_backend.base.get_downlink == NULL) {
		LOG_ERR("Backend signaled DOWNDATA without get_downlink");
		return;
	}
	do {
		int rc = rzi_lorawan_backend.base.get_downlink(&result->downlink, data, &remaining);

		if (rc != 0) {
			LOG_ERR("Downlink FIFO read failed (%d)", rc);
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
		while (take_event(&event)) {
			if (is_public_event(&event, RZI_LORAWAN_EVENT_DOWNDATA)) {
				dispatch_downlinks(&event);
			} else {
				dispatch(&event);
			}
		}
	}
}

K_THREAD_DEFINE(rzi_lorawan_dispatcher, CONFIG_RZI_LORAWAN_DISPATCHER_STACK_SIZE, dispatcher, NULL,
		NULL, NULL, CONFIG_RZI_LORAWAN_DISPATCHER_PRIORITY, 0, 0);

/* --- Thread context and service readiness --------------------------------- */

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

bool rzi_lorawan_service_joined(void)
{
	return rzi_radio_services_ready() && get_service_state() == RZI_LORAWAN_PHASE_JOINED;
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
	rc = rzi_lorawan_check_region(region);
	if (rc != 0) {
		return rc;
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
		/* LBM selects the public sync word whenever it applies a region. */
		rc = rzi_lorawan_restore_public_network();
		if (rc == 0) {
			rc = rzi_lorawan_config_set_region(region);
		}
		if (rc == 0) {
			configured_region = region;
			region_config_valid = true;
		} else if (base->set_region(configured_region) != 0 ||
			   rzi_lorawan_restore_public_network() != 0) {
			/* Fail closed until a later set_region reconciles both values. */
			region_config_valid = false;
			rc = -RZI_ERR_IO;
		}
	}
	k_mutex_unlock(&lorawan_session_lock);
	return rc;
}

static __maybe_unused bool capability_matches(uint32_t capability, const void *ops)
{
	return ((rzi_lorawan_backend.capabilities & capability) != 0U) == (ops != NULL);
}

static void check_backend_contract(void)
{
	const struct rzi_lorawan_prejoin_ops *prejoin __maybe_unused = rzi_lorawan_backend.prejoin;
	const struct rzi_lorawan_network_ops *net __maybe_unused = rzi_lorawan_backend.network;
	const struct rzi_lorawan_credentials_ops *creds __maybe_unused =
		rzi_lorawan_backend.credentials;

	__ASSERT(creds == NULL || creds->clear_credentials == NULL ||
			 creds->set_otaa_credentials != NULL,
		 "clearing credentials requires OTAA rollback support");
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
	if (rc == 0 && !joined) {
		rc = rzi_lorawan_credentials_restore();
	}
	if (rc == 0) {
		rc = rzi_lorawan_restore_network_settings();
	}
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
	if (rc == 0 && (!region_config_valid || !rzi_lorawan_network_settings_valid())) {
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
			prejoin_result.requested = 0;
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
	if (!rzi_lorawan_network_settings_valid()) {
		return -RZI_ERR_NOT_READY;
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

static int send_request(uint8_t port, const uint8_t *data, size_t size,
			enum rzi_lorawan_message_type type, uint32_t *id)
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
	if (rc == 0 && id == NULL) {
		rc = rzi_lorawan_backend.base.send(port, data, size, type);
	} else if (rc == 0 && rzi_lorawan_backend.base.send_tracked == NULL) {
		rc = -RZI_ERR_NOT_SUPPORTED;
	} else if (rc == 0) {
		/* Serialized by lorawan_session_lock. Zero denotes an untracked uplink. */
		static uint32_t sequence;

		if (++sequence == 0U) {
			++sequence;
		}
		rc = rzi_lorawan_backend.base.send_tracked(port, data, size, type, sequence);
		if (rc == 0) {
			*id = sequence;
		}
	}
	k_mutex_unlock(&lorawan_session_lock);
	return rc;
}

int rzi_lorawan_send(uint8_t port, const uint8_t *data, size_t size,
		     enum rzi_lorawan_message_type type)
{
	return send_request(port, data, size, type, NULL);
}

int rzi_lorawan_send_tracked(uint8_t port, const uint8_t *data, size_t size,
			     enum rzi_lorawan_message_type type, uint32_t *id)
{
	return id ? send_request(port, data, size, type, id) : -RZI_ERR_INVALID;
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
	enum rzi_lorawan_region actual;
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (region == NULL) {
		return -RZI_ERR_INVALID;
	}
	k_mutex_lock(&lorawan_session_lock, K_FOREVER);
	if (get_service_state() == RZI_LORAWAN_PHASE_STOPPED) {
		rc = rzi_lorawan_config_get_region(&actual);
	} else if (!region_config_valid || get_service_state() == RZI_LORAWAN_PHASE_STARTING) {
		rc = -RZI_ERR_NOT_READY;
	} else if (rzi_lorawan_backend.base.get_region != NULL) {
		rc = rzi_lorawan_backend.base.get_region(&actual);
	} else {
		actual = configured_region;
	}
	if (rc == 0) {
		*region = actual;
	}
	k_mutex_unlock(&lorawan_session_lock);
	return rc;
}

int rzi_lorawan_get_class(enum rzi_lorawan_class *device_class)
{
	enum rzi_lorawan_class current;
	int rc = rzi_lorawan_check_ready();

	if (rc != 0) {
		return rc;
	}
	if (device_class == NULL) {
		return -RZI_ERR_INVALID;
	}

	k_mutex_lock(&lorawan_session_lock, K_FOREVER);
	if (rzi_lorawan_backend.prejoin && get_service_state() != RZI_LORAWAN_PHASE_JOINED) {
		/* Reading a staged class must not apply it or take the Class C power lock. */
		*device_class = (prejoin.requested & BIT(RZI_LORAWAN_PREJOIN_CLASS))
					? prejoin.values[RZI_LORAWAN_PREJOIN_CLASS]
					: RZI_LORAWAN_CLASS_A;
	} else if (rzi_lorawan_backend.base.get_class == NULL) {
		*device_class = configured_class;
	} else {
		rc = rzi_lorawan_backend.base.get_class(&current);
		if (rc == 0) {
			note_class_locked(current);
			*device_class = current;
		} else if (rc == -RZI_ERR_NOT_SUPPORTED) {
			*device_class = configured_class;
			rc = 0;
		}
	}
	k_mutex_unlock(&lorawan_session_lock);
	return rc;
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
