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
static void (*modem_event_callback)(void);
static bool event_pending;
static smtc_modem_event_t modem_event;
static smtc_modem_status_mask_t modem_status;
static smtc_modem_return_code_t region_result = SMTC_MODEM_RC_OK;
static unsigned int region_sets;
static smtc_modem_class_t modem_class;
static unsigned int reset_callbacks;
static uint16_t observed_reset_count;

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
	modem_event_callback = callback;
	modem_calls++;
}

bool smtc_is_modem_initialized(void)
{
	return modem_ready;
}

smtc_modem_return_code_t smtc_modem_get_status(uint8_t stack_id, smtc_modem_status_mask_t *status)
{
	zassert_equal(stack_id, 0);
	*status = modem_status;
	return status_result;
}

smtc_modem_return_code_t smtc_modem_get_event(smtc_modem_event_t *event, uint8_t *pending)
{
	*pending = 0;
	if (event_pending) {
		event_pending = false;
		*event = modem_event;
		return SMTC_MODEM_RC_OK;
	}
	return SMTC_MODEM_RC_NO_EVENT;
}

void smtc_modem_hal_wake_up(void)
{
}

static void inject_modem_event(smtc_modem_event_t event)
{
	rzi_usp_lock();
	modem_event = event;
	event_pending = true;
	modem_event_callback();
	rzi_usp_unlock();
}

static void inject_reset(void)
{
	inject_modem_event((smtc_modem_event_t){
		.event_type = SMTC_MODEM_EVENT_RESET,
		.event_data.reset.count = 0x1234,
	});
}

smtc_modem_return_code_t smtc_modem_get_list_region(uint8_t stack, uint8_t *list, uint8_t *count)
{
	zassert_equal(stack, RZI_LORAWAN_USP_STACK_ID);
	list[0] = SMTC_MODEM_REGION_EU_868;
	*count = 1;
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_set_region(uint8_t stack, smtc_modem_region_t region)
{
	zassert_equal(stack, RZI_LORAWAN_USP_STACK_ID);
	zassert_equal(region, SMTC_MODEM_REGION_EU_868);
	region_sets++;
	return region_result;
}

smtc_modem_return_code_t smtc_modem_set_class(uint8_t stack, smtc_modem_class_t device_class)
{
	zassert_equal(stack, RZI_LORAWAN_USP_STACK_ID);
	modem_class = device_class;
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_get_class(uint8_t stack, smtc_modem_class_t *device_class)
{
	zassert_equal(stack, RZI_LORAWAN_USP_STACK_ID);
	*device_class = modem_class;
	return SMTC_MODEM_RC_OK;
}

static struct rzi_lorawan_backend_event last_mac_event;
static unsigned int mac_events;

static void capture_backend_event(const struct rzi_lorawan_backend_event *event)
{
	last_mac_event = *event;
	mac_events++;
}

static int start_backend(void)
{
	return rzi_lorawan_backend.base.init(RZI_LORAWAN_REGION_EU_868, false,
					     capture_backend_event);
}

static void stop_backend(void)
{
	zassert_ok(rzi_lorawan_backend.base.stop());
	zassert_ok(rzi_lorawan_backend.base.deinit());
}

static void record_reset(const smtc_modem_event_t *event, int error)
{
	zassert_ok(error);
	zassert_not_null(event);
	zassert_equal(event->event_type, SMTC_MODEM_EVENT_RESET);
	observed_reset_count = event->event_data.reset.count;
	reset_callbacks++;
}

ZTEST(rzi_usp_platform, test_backend_initialization_failures_can_be_retried)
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

	/* The initial wait times out before the modem has reported any RESET. */
	zassert_equal(start_backend(), -RZI_ERR_TIMEOUT);
	zassert_equal(rzi_usp_release(), -RZI_ERR_INVALID_STATE);

	inject_reset();
	rzi_usp_lock();
	zassert_false(rzi_usp_set_event_handler(record_reset));
	zassert_equal(reset_callbacks, 1);
	zassert_equal(observed_reset_count, 0x1234);
	zassert_false(rzi_usp_set_event_handler(NULL));
	zassert_true(rzi_usp_set_event_handler(record_reset));
	zassert_equal(reset_callbacks, 1);
	zassert_false(rzi_usp_set_event_handler(NULL));
	rzi_usp_unlock();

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

	/* A failed first RESET must detach and release only the LoRaWAN reference. */
	zassert_ok(rzi_usp_acquire());
	inject_reset();
	region_result = SMTC_MODEM_RC_FAIL;
	zassert_equal(start_backend(), -RZI_ERR_IO);
	zassert_equal(mac_events, 0);
	zassert_equal(region_sets, 1);
	inject_reset();
	zassert_equal(region_sets, 1);
	zassert_ok(rzi_usp_release());
	zassert_equal(rzi_usp_release(), -RZI_ERR_INVALID_STATE);

	region_result = SMTC_MODEM_RC_OK;
	zassert_ok(start_backend());
	zassert_equal(mac_events, 1);
	zassert_equal(last_mac_event.type, RZI_LORAWAN_BACKEND_RESET);
	zassert_equal(last_mac_event.modem_reset_count, 0x1234);
	stop_backend();

	/* Reattaching after a previously delivered RESET can fail synchronously. */
	region_result = SMTC_MODEM_RC_FAIL;
	zassert_equal(start_backend(), -RZI_ERR_IO);
	zassert_equal(rzi_usp_release(), -RZI_ERR_INVALID_STATE);
	region_result = SMTC_MODEM_RC_OK;
	zassert_ok(start_backend());
	zassert_equal(mac_events, 1);
	stop_backend();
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

static unsigned int link_reads;
static smtc_modem_return_code_t link_read_result = SMTC_MODEM_RC_OK;
static smtc_modem_return_code_t mac_submit_result;
static unsigned int mac_submissions;
static smtc_modem_lorawan_mac_request_mask_t last_mac_request;
static smtc_modem_return_code_t uplink_submit_result;
static uint8_t downlink_frames;
static smtc_modem_return_code_t downlink_read_result;

int rzi_lorawan_check_ready(void)
{
	int rc = rzi_lorawan_usp_enter();

	return rc == 0 ? rzi_lorawan_usp_finish(0) : rc;
}

smtc_modem_return_code_t smtc_modem_request_uplink(uint8_t stack_id, uint8_t port, bool confirmed,
						   const uint8_t *data, uint8_t size)
{
	ARG_UNUSED(port);
	ARG_UNUSED(confirmed);
	ARG_UNUSED(data);
	ARG_UNUSED(size);
	zassert_equal(stack_id, RZI_LORAWAN_USP_STACK_ID);
	return uplink_submit_result;
}

smtc_modem_return_code_t
smtc_modem_get_downlink_data(uint8_t data[SMTC_MODEM_MAX_LORAWAN_PAYLOAD_LENGTH], uint8_t *size,
			     smtc_modem_dl_metadata_t *metadata, uint8_t *remaining)
{
	if (downlink_read_result != SMTC_MODEM_RC_OK) {
		return downlink_read_result;
	}
	zassert_not_equal(downlink_frames, 0);
	data[0] = downlink_frames;
	*size = 1;
	*metadata = (smtc_modem_dl_metadata_t){.fport = 2, .window = SMTC_MODEM_DL_WINDOW_RX1};
	*remaining = --downlink_frames;
	return SMTC_MODEM_RC_OK;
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
	last_mac_request = request;
	mac_submissions++;
	return mac_submit_result;
}

ZTEST(rzi_usp_platform, test_mac_requests_follow_only_accepted_uplinks)
{
	const uint8_t payload[] = {1};
	const smtc_modem_event_t txdone = {
		.event_type = SMTC_MODEM_EVENT_TXDONE,
		.event_data.txdone.status = SMTC_MODEM_EVENT_TXDONE_SENT,
	};

	zassert_ok(start_backend());
	mac_submissions = 0;
	zassert_ok(rzi_lorawan_request_link_check(RZI_LORAWAN_LINK_CHECK_EVERY_UPLINK));
	zassert_equal(last_mac_request, SMTC_MODEM_LORAWAN_MAC_REQ_LINK_CHECK);
	zassert_ok(rzi_lorawan_request_device_time(true));
	zassert_equal(last_mac_request, SMTC_MODEM_LORAWAN_MAC_REQ_DEVICE_TIME);
	zassert_equal(mac_submissions, 2);

	uplink_submit_result = SMTC_MODEM_RC_BUSY;
	zassert_equal(rzi_lorawan_backend.base.send(1, payload, sizeof(payload),
						    RZI_LORAWAN_MSG_UNCONFIRMED),
		      -RZI_ERR_BUSY);
	zassert_equal(mac_submissions, 2);
	uplink_submit_result = SMTC_MODEM_RC_OK;
	zassert_ok(rzi_lorawan_backend.base.send(1, payload, sizeof(payload),
						 RZI_LORAWAN_MSG_UNCONFIRMED));
	zassert_equal(mac_submissions, 3);
	zassert_equal(last_mac_request, SMTC_MODEM_LORAWAN_MAC_REQ_LINK_CHECK |
						SMTC_MODEM_LORAWAN_MAC_REQ_DEVICE_TIME);
	zassert_equal(rzi_lorawan_backend.base.send(1, payload, sizeof(payload),
						    RZI_LORAWAN_MSG_UNCONFIRMED),
		      -RZI_ERR_BUSY);
	zassert_equal(mac_submissions, 3);
	inject_modem_event(txdone);

	zassert_ok(rzi_lorawan_request_device_time(false));
	zassert_ok(rzi_lorawan_request_link_check(RZI_LORAWAN_LINK_CHECK_ONCE));
	zassert_equal(mac_submissions, 4);
	zassert_ok(rzi_lorawan_backend.base.send(1, payload, sizeof(payload),
						 RZI_LORAWAN_MSG_UNCONFIRMED));
	zassert_equal(mac_submissions, 4);
	inject_modem_event(txdone);
	stop_backend();
}

ZTEST(rzi_usp_platform, test_coalesced_downlink_notifications)
{
	const smtc_modem_event_t event = {
		.event_type = SMTC_MODEM_EVENT_DOWNDATA,
		.missed_events = 1,
	};

	zassert_ok(start_backend());
	mac_events = 0;
	downlink_frames = 2;
	inject_modem_event(event);
	zassert_equal(mac_events, 2);
	zassert_equal(last_mac_event.type, RZI_LORAWAN_BACKEND_DOWNDATA);
	zassert_equal(last_mac_event.downlink.data[0], 1);

	mac_events = 0;
	downlink_frames = 1;
	inject_modem_event(event);
	zassert_equal(mac_events, 2);
	zassert_equal(last_mac_event.type, RZI_LORAWAN_BACKEND_ERROR);
	zassert_equal(last_mac_event.error, -RZI_ERR_OVERFLOW);

	mac_events = 0;
	downlink_read_result = SMTC_MODEM_RC_FAIL;
	inject_modem_event(event);
	downlink_read_result = SMTC_MODEM_RC_OK;
	zassert_equal(mac_events, 1);
	zassert_equal(last_mac_event.type, RZI_LORAWAN_BACKEND_ERROR);
	zassert_equal(last_mac_event.error, -RZI_ERR_IO);
	stop_backend();
}

ZTEST(rzi_usp_platform, test_link_check_results)
{
	smtc_modem_event_t event = {
		.event_type = SMTC_MODEM_EVENT_LINK_CHECK,
		.event_data.link_check.status = SMTC_MODEM_EVENT_MAC_REQUEST_ANSWERED,
	};

	zassert_ok(start_backend());
	mac_events = 0;
	link_reads = 0;
	link_read_result = SMTC_MODEM_RC_OK;
	rzi_lorawan_usp_handle_mac_result(&event);
	zassert_equal(mac_events, 1);
	zassert_equal(last_mac_event.type, RZI_LORAWAN_BACKEND_LINK_CHECK);
	zassert_equal(last_mac_event.link_check.status, RZI_LORAWAN_EVENT_MAC_REQUEST_ANSWERED);
	zassert_equal(last_mac_event.link_check.demod_margin, 7);
	zassert_equal(last_mac_event.link_check.gateway_count, 2);

	link_read_result = SMTC_MODEM_RC_FAIL;
	rzi_lorawan_usp_handle_mac_result(&event);
	zassert_equal(mac_events, 2);
	zassert_equal(last_mac_event.type, RZI_LORAWAN_BACKEND_ERROR);
	zassert_not_equal(last_mac_event.error, 0);

	event.event_data.link_check.status = SMTC_MODEM_EVENT_MAC_REQUEST_NOT_ANSWERED;
	rzi_lorawan_usp_handle_mac_result(&event);
	zassert_equal(mac_events, 3);
	zassert_equal(link_reads, 2);
	zassert_equal(last_mac_event.type, RZI_LORAWAN_BACKEND_LINK_CHECK);
	zassert_equal(last_mac_event.link_check.status, RZI_LORAWAN_EVENT_MAC_REQUEST_NOT_ANSWERED);
	stop_backend();
}

ZTEST(rzi_usp_platform, test_ping_slot_info_results)
{
	smtc_modem_event_t event = {
		.event_type = SMTC_MODEM_EVENT_CLASS_B_PING_SLOT_INFO,
		.event_data.class_b_ping_slot_info.status = SMTC_MODEM_EVENT_MAC_REQUEST_ANSWERED,
	};

	zassert_ok(start_backend());
	mac_events = 0;
	rzi_lorawan_usp_handle_mac_result(&event);
	zassert_equal(mac_events, 1);
	zassert_equal(last_mac_event.type, RZI_LORAWAN_BACKEND_CLASS_B_PING_SLOT_INFO);
	zassert_equal(last_mac_event.class_b_ping_slot_info.status,
		      RZI_LORAWAN_EVENT_MAC_REQUEST_ANSWERED);

	event.event_data.class_b_ping_slot_info.status = SMTC_MODEM_EVENT_MAC_REQUEST_NOT_ANSWERED;
	rzi_lorawan_usp_handle_mac_result(&event);
	zassert_equal(mac_events, 2);
	zassert_equal(last_mac_event.type, RZI_LORAWAN_BACKEND_CLASS_B_PING_SLOT_INFO);
	zassert_equal(last_mac_event.class_b_ping_slot_info.status,
		      RZI_LORAWAN_EVENT_MAC_REQUEST_NOT_ANSWERED);
	stop_backend();
}

ZTEST(rzi_usp_platform, test_explicit_ping_slot_info_request)
{
	mac_events = 0;
	mac_submissions = 0;
	mac_submit_result = SMTC_MODEM_RC_BUSY;

	zassert_equal(usp_mac_ops.request_ping_slot_info(), -RZI_ERR_NOT_READY);
	zassert_ok(start_backend());
	zassert_equal(usp_mac_ops.request_ping_slot_info(), -RZI_ERR_NOT_JOINED);
	zassert_equal(mac_submissions, 0);
	modem_status = SMTC_MODEM_STATUS_JOINED;
	zassert_equal(usp_mac_ops.request_ping_slot_info(), -RZI_ERR_BUSY);
	mac_submit_result = SMTC_MODEM_RC_OK;
	zassert_ok(usp_mac_ops.request_ping_slot_info());
	zassert_equal(mac_submissions, 2);
	zassert_equal(last_mac_request, SMTC_MODEM_LORAWAN_MAC_REQ_PING_SLOT_INFO);
	zassert_equal(mac_events, 0);
	modem_status = 0;
	stop_backend();
}

ZTEST(rzi_usp_platform, test_runtime_reset_ends_uplink_and_reports_reconfiguration)
{
	const uint8_t payload[] = {1};
	const smtc_modem_event_t txdone = {
		.event_type = SMTC_MODEM_EVENT_TXDONE,
		.event_data.txdone.status = SMTC_MODEM_EVENT_TXDONE_SENT,
	};

	zassert_ok(start_backend());
	mac_events = 0;
	zassert_ok(rzi_lorawan_backend.base.send(1, payload, sizeof(payload),
						 RZI_LORAWAN_MSG_UNCONFIRMED));
	region_result = SMTC_MODEM_RC_FAIL;
	inject_reset();
	zassert_equal(mac_events, 1);
	zassert_equal(last_mac_event.type, RZI_LORAWAN_BACKEND_RESET);
	zassert_equal(last_mac_event.error, -RZI_ERR_IO);
	zassert_true(last_mac_event.reset_aborted_uplink);
	zassert_equal(rzi_lorawan_usp_enter(), -RZI_ERR_NOT_READY);

	inject_modem_event(txdone);
	zassert_equal(mac_events, 1);
	region_result = SMTC_MODEM_RC_OK;
	inject_reset();
	zassert_equal(mac_events, 2);
	zassert_equal(last_mac_event.type, RZI_LORAWAN_BACKEND_RESET);
	zassert_ok(last_mac_event.error);
	zassert_false(last_mac_event.reset_aborted_uplink);

	zassert_ok(rzi_lorawan_backend.base.send(1, payload, sizeof(payload),
						 RZI_LORAWAN_MSG_UNCONFIRMED));
	inject_modem_event(txdone);
	zassert_equal(mac_events, 3);
	zassert_equal(last_mac_event.type, RZI_LORAWAN_BACKEND_TXDONE);
	zassert_equal(last_mac_event.tx_status, RZI_LORAWAN_EVENT_TXDONE_SENT);
	stop_backend();
}

ZTEST(rzi_usp_platform, test_class_b_reports_readiness_changes)
{
	enum rzi_lorawan_class_b_state state;
	smtc_modem_event_t status = {
		.event_type = SMTC_MODEM_EVENT_CLASS_B_STATUS,
		.event_data.class_b_status.status = SMTC_MODEM_EVENT_CLASS_B_READY,
	};

	zassert_ok(start_backend());
	mac_events = 0;
	zassert_ok(rzi_lorawan_backend.base.set_class(RZI_LORAWAN_CLASS_B));
	zassert_equal(mac_events, 0);
	zassert_ok(usp_class_b_ops.get_state(&state));
	zassert_equal(state, RZI_LORAWAN_CLASS_B_IDLE);

	inject_modem_event(status);
	zassert_equal(mac_events, 1);
	zassert_equal(last_mac_event.type, RZI_LORAWAN_BACKEND_CLASS_B_STATUS);
	zassert_equal(last_mac_event.class_b, RZI_LORAWAN_CLASS_B_ACTIVE);
	inject_modem_event(status);
	zassert_ok(rzi_lorawan_backend.base.set_class(RZI_LORAWAN_CLASS_B));
	zassert_equal(mac_events, 1);
	zassert_ok(usp_class_b_ops.get_state(&state));
	zassert_equal(state, RZI_LORAWAN_CLASS_B_ACTIVE);

	status.event_data.class_b_status.status = SMTC_MODEM_EVENT_CLASS_B_NOT_READY;
	inject_modem_event(status);
	zassert_equal(mac_events, 2);
	zassert_equal(last_mac_event.class_b, RZI_LORAWAN_CLASS_B_IDLE);
	inject_modem_event(status);
	zassert_ok(rzi_lorawan_backend.base.set_class(RZI_LORAWAN_CLASS_B));
	zassert_equal(mac_events, 2);
	zassert_ok(usp_class_b_ops.get_state(&state));
	zassert_equal(state, RZI_LORAWAN_CLASS_B_IDLE);

	status.event_data.class_b_status.status = SMTC_MODEM_EVENT_CLASS_B_READY;
	inject_modem_event(status);
	zassert_equal(mac_events, 3);
	zassert_ok(rzi_lorawan_backend.base.set_class(RZI_LORAWAN_CLASS_C));
	zassert_equal(mac_events, 4);
	zassert_equal(last_mac_event.class_b, RZI_LORAWAN_CLASS_B_IDLE);

	zassert_ok(rzi_lorawan_backend.base.set_class(RZI_LORAWAN_CLASS_B));
	zassert_equal(mac_events, 4);
	inject_modem_event(status);
	zassert_equal(mac_events, 5);
	zassert_ok(usp_class_b_ops.stop());
	zassert_equal(mac_events, 6);
	zassert_equal(last_mac_event.class_b, RZI_LORAWAN_CLASS_B_IDLE);
	inject_modem_event(status);
	zassert_equal(mac_events, 6);
	stop_backend();
}

ZTEST(rzi_usp_platform, test_unknown_txdone_and_device_time_status)
{
	const uint8_t payload[] = {1};
	smtc_modem_event_t time = {
		.event_type = SMTC_MODEM_EVENT_LORAWAN_MAC_TIME,
		.event_data.lorawan_mac_time.status = 0xff,
	};

	zassert_ok(start_backend());
	mac_events = 0;
	inject_modem_event(time);
	zassert_equal(mac_events, 1);
	zassert_equal(last_mac_event.type, RZI_LORAWAN_BACKEND_ERROR);
	zassert_equal(last_mac_event.error, -RZI_ERR_BAD_MESSAGE);
	time.event_data.lorawan_mac_time.status = SMTC_MODEM_EVENT_MAC_REQUEST_NOT_ANSWERED;
	inject_modem_event(time);
	zassert_equal(last_mac_event.type, RZI_LORAWAN_BACKEND_LORAWAN_MAC_TIME);
	zassert_equal(last_mac_event.lorawan_mac_time.status,
		      RZI_LORAWAN_EVENT_MAC_REQUEST_NOT_ANSWERED);

	zassert_ok(rzi_lorawan_backend.base.send(1, payload, sizeof(payload),
						 RZI_LORAWAN_MSG_UNCONFIRMED));
	inject_modem_event((smtc_modem_event_t){
		.event_type = SMTC_MODEM_EVENT_TXDONE,
		.event_data.txdone.status = 0xff,
	});
	zassert_equal(mac_events, 3);
	zassert_equal(last_mac_event.type, RZI_LORAWAN_BACKEND_ERROR);
	zassert_equal(last_mac_event.error, -RZI_ERR_BAD_MESSAGE);
	stop_backend();
}

ZTEST_SUITE(rzi_usp_platform, NULL, NULL, NULL, NULL, NULL);
