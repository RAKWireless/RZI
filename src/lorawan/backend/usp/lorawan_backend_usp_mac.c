/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief USP/LBM MAC-request operations.
 */

#include "lorawan_backend_usp_priv.h"

void rzi_lorawan_usp_handle_mac_result(const smtc_modem_event_t *source)
{
	struct rzi_lorawan_backend_event event = {0};

	switch (source->event_type) {
	case SMTC_MODEM_EVENT_LINK_CHECK:
		if (source->event_data.link_check.status == SMTC_MODEM_EVENT_MAC_REQUEST_ANSWERED) {
			uint8_t margin = 0;
			uint8_t gateways = 0;
			smtc_modem_return_code_t rc = smtc_modem_get_lorawan_link_check_data(
				RZI_LORAWAN_USP_STACK_ID, &margin, &gateways);

			if (rc == SMTC_MODEM_RC_OK) {
				event.type = RZI_LORAWAN_BACKEND_LINK_CHECK;
				event.link_check.status = RZI_LORAWAN_EVENT_MAC_REQUEST_ANSWERED;
				event.link_check.demod_margin = margin;
				event.link_check.gateway_count = gateways;
			} else {
				/* The answer is unusable, so report the read failure. */
				event.type = RZI_LORAWAN_BACKEND_ERROR;
				event.error = rzi_usp_result(rc);
			}
		} else if (source->event_data.link_check.status ==
			   SMTC_MODEM_EVENT_MAC_REQUEST_NOT_ANSWERED) {
			event.type = RZI_LORAWAN_BACKEND_LINK_CHECK;
			event.link_check.status = RZI_LORAWAN_EVENT_MAC_REQUEST_NOT_ANSWERED;
		} else {
			return;
		}
		break;
	case SMTC_MODEM_EVENT_CLASS_B_PING_SLOT_INFO:
		switch (source->event_data.class_b_ping_slot_info.status) {
		case SMTC_MODEM_EVENT_MAC_REQUEST_ANSWERED:
			event.class_b_ping_slot_info.status =
				RZI_LORAWAN_EVENT_MAC_REQUEST_ANSWERED;
			break;
		case SMTC_MODEM_EVENT_MAC_REQUEST_NOT_ANSWERED:
			event.class_b_ping_slot_info.status =
				RZI_LORAWAN_EVENT_MAC_REQUEST_NOT_ANSWERED;
			break;
		default:
			return;
		}
		event.type = RZI_LORAWAN_BACKEND_CLASS_B_PING_SLOT_INFO;
		break;
	default:
		return;
	}

	rzi_lorawan_usp_publish(&event);
}

static int usp_link_check_request(void)
{
	int rc = rzi_lorawan_usp_enter();

	if (rc != 0) {
		return rc;
	}
	return rzi_lorawan_usp_finish(rzi_usp_result(smtc_modem_trig_lorawan_mac_request(
		RZI_LORAWAN_USP_STACK_ID, SMTC_MODEM_LORAWAN_MAC_REQ_LINK_CHECK)));
}

static int usp_device_time_request(void)
{
	int rc = rzi_lorawan_usp_enter();

	if (rc != 0) {
		return rc;
	}
	return rzi_lorawan_usp_finish(rzi_usp_result(smtc_modem_trig_lorawan_mac_request(
		RZI_LORAWAN_USP_STACK_ID, SMTC_MODEM_LORAWAN_MAC_REQ_DEVICE_TIME)));
}

#ifdef CONFIG_LORA_BASICS_MODEM_CLASS_B
static int usp_ping_slot_info_request(void)
{
	int rc = rzi_lorawan_usp_enter();

	if (rc != 0) {
		return rc;
	}
	rc = rzi_lorawan_usp_require_joined();
	if (rc == 0) {
		rc = rzi_usp_result(smtc_modem_trig_lorawan_mac_request(
			RZI_LORAWAN_USP_STACK_ID, SMTC_MODEM_LORAWAN_MAC_REQ_PING_SLOT_INFO));
	}
	return rzi_lorawan_usp_finish(rc);
}
#endif

static int usp_get_network_time(struct rzi_lorawan_network_time *time)
{
	int rc = rzi_lorawan_usp_enter();

	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_get_lorawan_mac_time(
		RZI_LORAWAN_USP_STACK_ID, &time->gps_seconds, &time->gps_subseconds));
	return rzi_lorawan_usp_finish(rc);
}

const struct rzi_lorawan_mac_ops usp_mac_ops = {
	.request_link_check = usp_link_check_request,
	.request_device_time = usp_device_time_request,
	.get_network_time = usp_get_network_time,
#ifdef CONFIG_LORA_BASICS_MODEM_CLASS_B
	.request_ping_slot_info = usp_ping_slot_info_request,
#endif
};
