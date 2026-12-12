/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief USP/LBM device-class and Class B operations.
 */

#include "lorawan_backend_usp_priv.h"

/* Class B selection and beacon readiness are distinct states. */
enum rzi_lorawan_usp_class_b_status {
	RZI_LORAWAN_USP_CLASS_B_NOT_SELECTED,
	RZI_LORAWAN_USP_CLASS_B_NOT_READY,
	RZI_LORAWAN_USP_CLASS_B_READY,
};
static enum rzi_lorawan_usp_class_b_status class_b_status;

/* Starting or leaving a session clears readiness without a Class B notification. */
void rzi_lorawan_usp_reset_class(void)
{
	class_b_status = RZI_LORAWAN_USP_CLASS_B_NOT_SELECTED;
}

static enum rzi_lorawan_class_b_state class_b_state(void)
{
	return class_b_status == RZI_LORAWAN_USP_CLASS_B_READY ? RZI_LORAWAN_CLASS_B_ACTIVE
							       : RZI_LORAWAN_CLASS_B_IDLE;
}

/* Class B stays IDLE until the modem reports readiness. Publish only transitions. */
static void update_class_b_status(enum rzi_lorawan_usp_class_b_status status, uint8_t missed_events)
{
	const bool was_ready = class_b_status == RZI_LORAWAN_USP_CLASS_B_READY;
	const bool is_ready = status == RZI_LORAWAN_USP_CLASS_B_READY;

	class_b_status = status;
	if (was_ready == is_ready) {
		return;
	}

	const struct rzi_lorawan_backend_event event = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_CLASS_B_STATUS,
		.payload.notification.event.missed_events = missed_events,
		.payload.notification.event.class_b_status.status = class_b_state(),
	};

	rzi_lorawan_usp_publish(&event);
}

void rzi_lorawan_usp_handle_class_b_status(const smtc_modem_event_t *source)
{
	if (class_b_status == RZI_LORAWAN_USP_CLASS_B_NOT_SELECTED) {
		return;
	}
	switch (source->event_data.class_b_status.status) {
	case SMTC_MODEM_EVENT_CLASS_B_READY:
		update_class_b_status(RZI_LORAWAN_USP_CLASS_B_READY, source->missed_events);
		break;
	case SMTC_MODEM_EVENT_CLASS_B_NOT_READY:
		update_class_b_status(RZI_LORAWAN_USP_CLASS_B_NOT_READY, source->missed_events);
		break;
	default:
		rzi_lorawan_usp_on_error(-RZI_ERR_BAD_MESSAGE);
		break;
	}
}

/* --- Device class selection ----------------------------------------------- */

int usp_get_class(enum rzi_lorawan_class *device_class)
{
	smtc_modem_class_t mapped;
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_get_class(RZI_LORAWAN_USP_STACK_ID, &mapped));
	if (rc == 0) {
		switch (mapped) {
		case SMTC_MODEM_CLASS_A:
			*device_class = RZI_LORAWAN_CLASS_A;
			break;
		case SMTC_MODEM_CLASS_B:
			*device_class = RZI_LORAWAN_CLASS_B;
			break;
		case SMTC_MODEM_CLASS_C:
			*device_class = RZI_LORAWAN_CLASS_C;
			break;
		default:
			rc = -RZI_ERR_INVALID;
			break;
		}
	}
	return rzi_lorawan_usp_unlock(rc);
}

/* Re-selecting Class B preserves readiness if the modem is already synchronized. */
int usp_set_class(enum rzi_lorawan_class device_class)
{
	smtc_modem_class_t mapped;
	int rc;

	switch (device_class) {
	case RZI_LORAWAN_CLASS_A:
		mapped = SMTC_MODEM_CLASS_A;
		break;
	case RZI_LORAWAN_CLASS_B:
		mapped = SMTC_MODEM_CLASS_B;
		break;
	case RZI_LORAWAN_CLASS_C:
		mapped = SMTC_MODEM_CLASS_C;
		break;
	default:
		return -RZI_ERR_INVALID;
	}

	rc = rzi_lorawan_usp_lock();
	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_set_class(RZI_LORAWAN_USP_STACK_ID, mapped));
	if (rc == 0) {
		if (device_class != RZI_LORAWAN_CLASS_B) {
			update_class_b_status(RZI_LORAWAN_USP_CLASS_B_NOT_SELECTED, 0);
		} else if (class_b_status == RZI_LORAWAN_USP_CLASS_B_NOT_SELECTED) {
			update_class_b_status(RZI_LORAWAN_USP_CLASS_B_NOT_READY, 0);
		}
	}
	return rzi_lorawan_usp_unlock(rc);
}

/* --- Class B ping slots and readiness ------------------------------------- */

static int usp_get_ping_slot(uint8_t *periodicity)
{
	smtc_modem_class_b_ping_slot_periodicity_t mapped;
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(
		smtc_modem_class_b_get_ping_slot_periodicity(RZI_LORAWAN_USP_STACK_ID, &mapped));
	if (rc == 0) {
		*periodicity = (uint8_t)mapped;
	}
	return rzi_lorawan_usp_unlock(rc);
}

static int usp_set_ping_slot(uint8_t periodicity)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	return rzi_lorawan_usp_unlock(rzi_usp_result(smtc_modem_class_b_set_ping_slot_periodicity(
		RZI_LORAWAN_USP_STACK_ID,
		(smtc_modem_class_b_ping_slot_periodicity_t)periodicity)));
}

static int usp_get_class_b_state(enum rzi_lorawan_class_b_state *state)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	*state = class_b_state();
	return rzi_lorawan_usp_unlock(0);
}

static int usp_stop_class_b(void)
{
	return usp_set_class(RZI_LORAWAN_CLASS_A);
}

const struct rzi_lorawan_class_b_ops usp_class_b_ops = {
	.get_ping_slot_periodicity = usp_get_ping_slot,
	.set_ping_slot_periodicity = usp_set_ping_slot,
	.get_state = usp_get_class_b_state,
	.stop = usp_stop_class_b,
};
