/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief USP/LBM MAC-request operations.
 */

#include <zephyr/logging/log.h>

#include "lorawan_backend_usp_priv.h"

LOG_MODULE_DECLARE(rzi_lorawan, LOG_LEVEL_WRN);

void rzi_lorawan_usp_handle_mac_result(const smtc_modem_event_t *source)
{
	struct rzi_lorawan_backend_event event = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
	};
	struct rzi_lorawan_event *result = &event.payload.notification.event;
	enum rzi_lorawan_event_mac_request_status *status;
	smtc_modem_event_mac_request_status_t answer;

	switch (source->event_type) {
	case SMTC_MODEM_EVENT_LINK_CHECK:
		result->type = RZI_LORAWAN_EVENT_LINK_CHECK;
		answer = source->event_data.link_check.status;
		status = &result->link_check.status;
		break;
	case SMTC_MODEM_EVENT_LORAWAN_MAC_TIME:
		result->type = RZI_LORAWAN_EVENT_LORAWAN_MAC_TIME;
		answer = source->event_data.lorawan_mac_time.status;
		status = &result->lorawan_mac_time.status;
		break;
	case SMTC_MODEM_EVENT_CLASS_B_PING_SLOT_INFO:
		result->type = RZI_LORAWAN_EVENT_CLASS_B_PING_SLOT_INFO;
		answer = source->event_data.class_b_ping_slot_info.status;
		status = &result->class_b_ping_slot_info.status;
		break;
	default:
		return;
	}

	switch (answer) {
	case SMTC_MODEM_EVENT_MAC_REQUEST_ANSWERED:
		*status = RZI_LORAWAN_EVENT_MAC_REQUEST_ANSWERED;
		break;
	case SMTC_MODEM_EVENT_MAC_REQUEST_NOT_ANSWERED:
		*status = RZI_LORAWAN_EVENT_MAC_REQUEST_NOT_ANSWERED;
		break;
	default:
		LOG_ERR("Invalid LBM MAC answer %u for event %d", (unsigned int)answer,
			source->event_type);
		return;
	}

	if (result->type == RZI_LORAWAN_EVENT_LINK_CHECK &&
	    *status == RZI_LORAWAN_EVENT_MAC_REQUEST_ANSWERED) {
		smtc_modem_return_code_t rc = smtc_modem_get_lorawan_link_check_data(
			RZI_LORAWAN_USP_STACK_ID, &result->link_check.demod_margin,
			&result->link_check.gateway_count);

		if (rc != SMTC_MODEM_RC_OK) {
			LOG_ERR("LinkCheck answer read failed (%d)", rzi_usp_result(rc));
			return;
		}
	}
	rzi_lorawan_usp_publish(&event);
}

static int usp_link_check_request(void)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	return rzi_lorawan_usp_unlock(rzi_usp_result(smtc_modem_trig_lorawan_mac_request(
		RZI_LORAWAN_USP_STACK_ID, SMTC_MODEM_LORAWAN_MAC_REQ_LINK_CHECK)));
}

static int usp_device_time_request(void)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	return rzi_lorawan_usp_unlock(rzi_usp_result(smtc_modem_trig_lorawan_mac_request(
		RZI_LORAWAN_USP_STACK_ID, SMTC_MODEM_LORAWAN_MAC_REQ_DEVICE_TIME)));
}

#ifdef CONFIG_LORA_BASICS_MODEM_CLASS_B
static int usp_ping_slot_info_request(void)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = rzi_lorawan_usp_require_joined();
	if (rc == 0) {
		rc = rzi_usp_result(smtc_modem_trig_lorawan_mac_request(
			RZI_LORAWAN_USP_STACK_ID, SMTC_MODEM_LORAWAN_MAC_REQ_PING_SLOT_INFO));
	}
	return rzi_lorawan_usp_unlock(rc);
}
#endif

static int usp_get_network_time(struct rzi_lorawan_network_time *time)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_get_lorawan_mac_time(
		RZI_LORAWAN_USP_STACK_ID, &time->gps_seconds, &time->gps_subseconds));
	return rzi_lorawan_usp_unlock(rc);
}

const struct rzi_lorawan_mac_ops usp_mac_ops = {
	.request_link_check = usp_link_check_request,
	.request_device_time = usp_device_time_request,
	.get_network_time = usp_get_network_time,
#ifdef CONFIG_LORA_BASICS_MODEM_CLASS_B
	.request_ping_slot_info = usp_ping_slot_info_request,
#endif
};
