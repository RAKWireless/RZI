/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief USP/LBM multicast-session operations.
 */

#include <zephyr/sys/util.h>

#include "lorawan_backend_usp_priv.h"

#define STACK_ID RZI_LORAWAN_USP_STACK_ID

/* Temporary metadata only. The modem owns the slots, including package-created sessions. */
struct multicast_group {
	uint32_t addr;
	uint32_t hz;
	uint8_t dr;
	uint8_t periodicity;
	bool used;
	bool waiting;
};

struct multicast_snapshot {
	enum rzi_lorawan_class device_class;
	size_t count;
	struct multicast_group groups[RZI_LORAWAN_MAX_MULTICAST_SESSIONS];
};

static int read_group(enum rzi_lorawan_class device_class, smtc_modem_mc_grp_id_t id,
		      struct multicast_group *group)
{
	bool started;
	int rc;

	if (device_class == RZI_LORAWAN_CLASS_B) {
		smtc_modem_class_b_ping_slot_periodicity_t period;

		rc = rzi_usp_result(smtc_modem_multicast_class_b_get_session_status(
			STACK_ID, id, &started, &group->waiting, &group->hz, &group->dr, &period));
		if (rc == 0) {
			group->periodicity = period;
		}
	} else {
		rc = rzi_usp_result(smtc_modem_multicast_class_c_get_session_status(
			STACK_ID, id, &started, &group->hz, &group->dr));
	}
	if (rc != 0 || (!started && !group->waiting)) {
		return rc;
	}
	group->used = true;
	return rzi_usp_result(smtc_modem_multicast_get_grp_config(STACK_ID, id, &group->addr));
}

/* Hold the USP lock across the entire scan. Class B and C share the same LBM slots. */
static int read_groups(struct multicast_snapshot *snapshot)
{
	smtc_modem_class_t current;
	int rc = rzi_lorawan_usp_require_joined();

	*snapshot = (struct multicast_snapshot){.device_class = RZI_LORAWAN_CLASS_A};
	if (rc == -RZI_ERR_NOT_JOINED) {
		return 0;
	}
	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_get_class(STACK_ID, &current));
	if (rc != 0 || current == SMTC_MODEM_CLASS_A) {
		return rc;
	}
	if (current != SMTC_MODEM_CLASS_B && current != SMTC_MODEM_CLASS_C) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	snapshot->device_class =
		current == SMTC_MODEM_CLASS_B ? RZI_LORAWAN_CLASS_B : RZI_LORAWAN_CLASS_C;
	for (size_t i = 0; i < ARRAY_SIZE(snapshot->groups); ++i) {
		rc = read_group(snapshot->device_class, i, &snapshot->groups[i]);
		if (rc != 0) {
			return rc;
		}
		snapshot->count += snapshot->groups[i].used;
	}
	return 0;
}

static int usp_multicast_add(const struct rzi_lorawan_multicast_session *session)
{
	struct multicast_snapshot snapshot;
	int group = -1;
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = read_groups(&snapshot);
	if (rc != 0) {
		return rzi_lorawan_usp_unlock(rc);
	}
	if (session->device_class != snapshot.device_class) {
		return rzi_lorawan_usp_unlock(-RZI_ERR_NOT_READY);
	}
	for (int i = 0; i < RZI_LORAWAN_MAX_MULTICAST_SESSIONS; ++i) {
		const struct multicast_group *slot = &snapshot.groups[i];

		if (slot->used && slot->addr == session->dev_addr) {
			return rzi_lorawan_usp_unlock(-RZI_ERR_ALREADY);
		}
		if (!slot->used && group < 0 && (session->group_id < 0 || session->group_id == i)) {
			group = i;
		}
	}
	if (group < 0) {
		return rzi_lorawan_usp_unlock(-RZI_ERR_NO_RESOURCE);
	}
	rc = rzi_usp_result(smtc_modem_multicast_set_grp_config(STACK_ID, group, session->dev_addr,
								session->network_session_key,
								session->application_session_key));
	if (rc == 0 && session->device_class == RZI_LORAWAN_CLASS_C) {
		rc = rzi_usp_result(smtc_modem_multicast_class_c_start_session(
			STACK_ID, group, session->frequency_hz, (uint8_t)session->data_rate));
	} else if (rc == 0) {
		smtc_modem_class_b_ping_slot_periodicity_t periodicity =
			(smtc_modem_class_b_ping_slot_periodicity_t)session->periodicity;

		rc = rzi_usp_result(smtc_modem_multicast_class_b_start_session(
			STACK_ID, group, session->frequency_hz, (uint8_t)session->data_rate,
			periodicity));
	}
	return rzi_lorawan_usp_unlock(rc);
}

static int usp_multicast_remove(uint32_t dev_addr)
{
	struct multicast_snapshot snapshot;
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = read_groups(&snapshot);
	if (rc != 0) {
		return rzi_lorawan_usp_unlock(rc);
	}
	for (size_t i = 0; i < ARRAY_SIZE(snapshot.groups); ++i) {
		if (!snapshot.groups[i].used || snapshot.groups[i].addr != dev_addr) {
			continue;
		}
		if (snapshot.device_class == RZI_LORAWAN_CLASS_C) {
			rc = rzi_usp_result(smtc_modem_multicast_class_c_stop_session(STACK_ID, i));
		} else {
			rc = rzi_usp_result(smtc_modem_multicast_class_b_stop_session(STACK_ID, i));
		}
		return rzi_lorawan_usp_unlock(rc);
	}
	return rzi_lorawan_usp_unlock(-RZI_ERR_NOT_FOUND);
}

static int usp_multicast_count(size_t *count)
{
	struct multicast_snapshot snapshot;
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = read_groups(&snapshot);
	if (rc == 0) {
		*count = snapshot.count;
	}
	return rzi_lorawan_usp_unlock(rc);
}

static int usp_multicast_get(size_t index, struct rzi_lorawan_multicast_session *session)
{
	struct multicast_snapshot snapshot;
	size_t n = 0;
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = read_groups(&snapshot);
	if (rc != 0) {
		return rzi_lorawan_usp_unlock(rc);
	}
	for (size_t i = 0; i < ARRAY_SIZE(snapshot.groups); ++i) {
		const struct multicast_group *slot = &snapshot.groups[i];

		if (!slot->used || n++ != index) {
			continue;
		}
		*session = (struct rzi_lorawan_multicast_session){
			.device_class = snapshot.device_class,
			.group_id = i,
			.dev_addr = slot->addr,
			.frequency_hz = slot->hz,
			.data_rate = slot->dr,
			.periodicity = slot->periodicity,
		};
		return rzi_lorawan_usp_unlock(0);
	}
	return rzi_lorawan_usp_unlock(-RZI_ERR_INVALID);
}

static int usp_multicast_list(struct rzi_lorawan_multicast_info *sessions, size_t capacity,
			      size_t *count)
{
	struct multicast_snapshot snapshot;
	size_t n = 0;
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = read_groups(&snapshot);
	rzi_lorawan_usp_unlock(rc);
	if (rc != 0) {
		return rc;
	}

	/* Validate the complete snapshot before writing any caller-owned entry. */
	*count = snapshot.count;
	if (capacity < snapshot.count) {
		return -RZI_ERR_NO_RESOURCE;
	}
	for (size_t i = 0; i < ARRAY_SIZE(snapshot.groups); ++i) {
		const struct multicast_group *slot = &snapshot.groups[i];

		if (!slot->used) {
			continue;
		}
		sessions[n++] = (struct rzi_lorawan_multicast_info){
			.group_id = i,
			.device_class = snapshot.device_class,
			.dev_addr = slot->addr,
			.frequency_hz = slot->hz,
			.data_rate = slot->dr,
			.periodicity = slot->periodicity,
			.state = slot->waiting ? RZI_LORAWAN_MULTICAST_WAITING_BEACON
					       : RZI_LORAWAN_MULTICAST_RUNNING,
		};
	}
	return 0;
}

static int usp_multicast_clear(void)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	if (IS_ENABLED(CONFIG_LORA_BASICS_MODEM_CLASS_C)) {
		rc = rzi_usp_result(smtc_modem_multicast_class_c_stop_all_sessions(STACK_ID));
	}
	if (rc == 0 && IS_ENABLED(CONFIG_LORA_BASICS_MODEM_CLASS_B)) {
		rc = rzi_usp_result(smtc_modem_multicast_class_b_stop_all_sessions(STACK_ID));
	}
	return rzi_lorawan_usp_unlock(rc);
}

const struct rzi_lorawan_multicast_ops usp_multicast_ops = {
	.add = usp_multicast_add,
	.remove = usp_multicast_remove,
	.get_count = usp_multicast_count,
	.get = usp_multicast_get,
	.list = usp_multicast_list,
	.clear = usp_multicast_clear,
};
