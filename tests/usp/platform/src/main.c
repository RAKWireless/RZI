/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/device.h>
#include <zephyr/irq_offload.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/ztest.h>

#include <rzi/err.h>

#include <smtc_rac_api.h>

#include "backend/usp/lorawan_backend_usp_priv.h"
#include "usp_platform.h"

LOG_MODULE_REGISTER(usp, 0);
K_MUTEX_DEFINE(rac_api_mutex);

static bool radio_ready = true;
static bool modem_ready;
static int platform_calls;
static int modem_calls;
static smtc_modem_return_code_t status_result = SMTC_MODEM_RC_OK;
static ral_status_t sleep_result = RAL_STATUS_OK;
static smtc_rac_radio_t radio;

static void lbm_thread(void *unused1, void *unused2, void *unused3)
{
	ARG_UNUSED(unused1);
	ARG_UNUSED(unused2);
	ARG_UNUSED(unused3);

	for (;;) {
		k_sleep(K_FOREVER);
	}
}

K_THREAD_DEFINE(lbm_main_thread_id, 1024, lbm_thread, NULL, NULL, NULL, K_PRIO_PREEMPT(1), 0, 0);

bool rzi_usp_radio_is_ready(const struct device *dev)
{
	ARG_UNUSED(dev);
	return radio_ready;
}

void test_platform_init(void)
{
	platform_calls++;
}

void smtc_rac_init(void)
{
}

smtc_rac_radio_t *smtc_rac_get_radio(void)
{
	return &radio;
}

ral_status_t ral_set_sleep(ral_t *ral, bool retain_config)
{
	zassert_equal(ral, &radio.ral);
	zassert_true(retain_config);
	return sleep_result;
}

void smtc_modem_init(void (*callback)(void))
{
	ARG_UNUSED(callback);
	modem_calls++;
}

bool smtc_is_modem_initialized(void)
{
	return modem_ready;
}

smtc_modem_return_code_t smtc_modem_get_status(uint8_t stack_id, smtc_modem_status_mask_t *status)
{
	zassert_equal(stack_id, 0);
	*status = 0;
	return status_result;
}

smtc_modem_return_code_t smtc_modem_get_event(smtc_modem_event_t *event, uint8_t *pending)
{
	ARG_UNUSED(event);
	*pending = 0;
	return SMTC_MODEM_RC_NO_EVENT;
}

void smtc_modem_hal_wake_up(void)
{
}

ZTEST(rzi_usp_platform, test_initialization_failures_can_be_retried)
{
	radio_ready = false;
	zassert_equal(rzi_usp_init(), -RZI_ERR_NO_DEVICE);
	zassert_equal(platform_calls, 0);
	radio_ready = true;
	zassert_equal(rzi_usp_init(), -RZI_ERR_IO);
	zassert_equal(modem_calls, 1);
	modem_ready = true;
	status_result = SMTC_MODEM_RC_FAIL;
	zassert_equal(rzi_usp_init(), -RZI_ERR_IO);
	zassert_equal(modem_calls, 2);
	status_result = SMTC_MODEM_RC_OK;
	zassert_ok(rzi_usp_init());
	zassert_equal(modem_calls, 3);
	zassert_ok(rzi_usp_init());
	zassert_equal(modem_calls, 3);

	zassert_ok(rzi_usp_acquire());
	zassert_ok(rzi_usp_acquire());
	zassert_ok(rzi_usp_release());
	zassert_ok(rzi_usp_release());
	zassert_equal(rzi_usp_release(), -RZI_ERR_INVALID_STATE);

	zassert_ok(rzi_usp_acquire());
	sleep_result = RAL_STATUS_ERROR;
	zassert_equal(rzi_usp_release(), -RZI_ERR_IO);
	sleep_result = RAL_STATUS_OK;
	zassert_ok(rzi_usp_release());
}

static int isr_result;

static void init_from_isr(const void *unused)
{
	ARG_UNUSED(unused);
	isr_result = rzi_usp_init();
}

ZTEST(rzi_usp_platform, test_isr_initialization_is_rejected)
{
	irq_offload(init_from_isr, NULL);
	zassert_equal(isr_result, -RZI_ERR_ISR);
}

static struct rzi_lorawan_backend_event last_mac_event;
static unsigned int mac_events;
static unsigned int link_reads;
static smtc_modem_return_code_t link_read_result = SMTC_MODEM_RC_OK;
static smtc_modem_return_code_t mac_submit_result;
static unsigned int mac_submissions;
static unsigned int mac_unlocks;
static int mac_join_result;
static int mac_enter_result;

int rzi_lorawan_usp_enter(void)
{
	return mac_enter_result;
}

int rzi_lorawan_usp_require_joined(void)
{
	return mac_join_result;
}

int rzi_lorawan_usp_finish(int rc)
{
	mac_unlocks++;
	return rc;
}

void rzi_lorawan_usp_publish(const struct rzi_lorawan_backend_event *event)
{
	last_mac_event = *event;
	mac_events++;
}

smtc_modem_return_code_t smtc_modem_get_lorawan_link_check_data(uint8_t stack_id, uint8_t *margin,
								uint8_t *gateways)
{
	zassert_equal(stack_id, RZI_LORAWAN_USP_STACK_ID);
	link_reads++;
	if (link_read_result == SMTC_MODEM_RC_OK) {
		*margin = 7;
		*gateways = 2;
	}
	return link_read_result;
}

smtc_modem_return_code_t smtc_modem_get_lorawan_mac_time(uint8_t stack_id, uint32_t *seconds,
							 uint32_t *fractional)
{
	ARG_UNUSED(stack_id);
	ARG_UNUSED(seconds);
	ARG_UNUSED(fractional);
	return SMTC_MODEM_RC_NO_TIME;
}

smtc_modem_return_code_t
smtc_modem_trig_lorawan_mac_request(uint8_t stack_id, smtc_modem_lorawan_mac_request_mask_t request)
{
	zassert_equal(stack_id, RZI_LORAWAN_USP_STACK_ID);
	zassert_equal(request, SMTC_MODEM_LORAWAN_MAC_REQ_PING_SLOT_INFO);
	mac_submissions++;
	return mac_submit_result;
}

ZTEST(rzi_usp_platform, test_link_check_results)
{
	smtc_modem_event_t event = {
		.event_type = SMTC_MODEM_EVENT_LINK_CHECK,
		.event_data.link_check.status = SMTC_MODEM_EVENT_MAC_REQUEST_ANSWERED,
	};

	mac_events = 0;
	link_reads = 0;
	link_read_result = SMTC_MODEM_RC_OK;
	rzi_lorawan_usp_handle_mac_result(&event);
	zassert_equal(mac_events, 1);
	zassert_equal(last_mac_event.type, RZI_LORAWAN_BACKEND_LINK_CHECK);
	zassert_equal(last_mac_event.link_check.demod_margin, 7);
	zassert_equal(last_mac_event.link_check.gateway_count, 2);

	link_read_result = SMTC_MODEM_RC_FAIL;
	rzi_lorawan_usp_handle_mac_result(&event);
	zassert_equal(mac_events, 2);
	zassert_equal(last_mac_event.type, RZI_LORAWAN_BACKEND_LINK_CHECK_INCOMPLETE);
	zassert_equal(last_mac_event.link_check_incomplete,
		      RZI_LORAWAN_LINK_CHECK_DATA_UNAVAILABLE);

	event.event_data.link_check.status = SMTC_MODEM_EVENT_MAC_REQUEST_NOT_ANSWERED;
	rzi_lorawan_usp_handle_mac_result(&event);
	zassert_equal(mac_events, 3);
	zassert_equal(link_reads, 2);
	zassert_equal(last_mac_event.type, RZI_LORAWAN_BACKEND_LINK_CHECK_INCOMPLETE);
	zassert_equal(last_mac_event.link_check_incomplete, RZI_LORAWAN_LINK_CHECK_NO_ANSWER);
}

ZTEST(rzi_usp_platform, test_ping_slot_info_results)
{
	smtc_modem_event_t event = {
		.event_type = SMTC_MODEM_EVENT_CLASS_B_PING_SLOT_INFO,
		.event_data.class_b_ping_slot_info.status = SMTC_MODEM_EVENT_MAC_REQUEST_ANSWERED,
	};

	mac_events = 0;
	rzi_lorawan_usp_handle_mac_result(&event);
	zassert_equal(mac_events, 1);
	zassert_equal(last_mac_event.type, RZI_LORAWAN_BACKEND_CLASS_B_PING_SLOT_INFO);
	zassert_true(last_mac_event.ping_slot_info_answered);

	event.event_data.class_b_ping_slot_info.status = SMTC_MODEM_EVENT_MAC_REQUEST_NOT_ANSWERED;
	rzi_lorawan_usp_handle_mac_result(&event);
	zassert_equal(mac_events, 2);
	zassert_equal(last_mac_event.type, RZI_LORAWAN_BACKEND_CLASS_B_PING_SLOT_INFO);
	zassert_false(last_mac_event.ping_slot_info_answered);
}

ZTEST(rzi_usp_platform, test_explicit_ping_slot_info_request)
{
	mac_events = 0;
	mac_unlocks = 0;
	mac_submissions = 0;
	mac_enter_result = -RZI_ERR_NOT_READY;
	mac_join_result = -RZI_ERR_NOT_JOINED;
	mac_submit_result = SMTC_MODEM_RC_BUSY;

	zassert_equal(usp_mac_ops.request_ping_slot_info(), -RZI_ERR_NOT_READY);
	zassert_equal(mac_unlocks, 0);
	mac_enter_result = 0;
	zassert_equal(usp_mac_ops.request_ping_slot_info(), -RZI_ERR_NOT_JOINED);
	zassert_equal(mac_submissions, 0);
	zassert_equal(mac_unlocks, 1);
	mac_join_result = 0;
	zassert_equal(usp_mac_ops.request_ping_slot_info(), -RZI_ERR_BUSY);
	mac_submit_result = SMTC_MODEM_RC_OK;
	zassert_ok(usp_mac_ops.request_ping_slot_info());
	zassert_equal(mac_submissions, 2);
	zassert_equal(mac_unlocks, 3);
	zassert_equal(mac_events, 0);
}

ZTEST_SUITE(rzi_usp_platform, NULL, NULL, NULL, NULL, NULL);
