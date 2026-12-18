/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/device.h>
#include <zephyr/irq_offload.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/ztest.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>

#include <rzi/boot.h>
#include <rzi/err.h>
#include <rzi/init.h>
#include <rzi/lorawan/certification.h>
#include <rzi/lora/lora.h>

#include <lora_basics_modem_version.h>
#include <smtc_rac_api.h>

#include "backend/usp/lorawan_backend_usp_lbm.h"
#include "backend/usp/lorawan_backend_usp_priv.h"
#include "usp_platform.h"

LOG_MODULE_REGISTER(usp, 0);
K_MUTEX_DEFINE(rac_api_mutex);

extern unsigned int session_clears;
extern unsigned int appkey_calls;
extern unsigned int deveui_calls;
extern unsigned int joineui_calls;
extern unsigned int nwkkey_calls;
extern uint8_t modem_nwkkey[16];
extern uint8_t modem_appkey[16];
extern bool fail_next_nwkkey;
extern bool fail_rx_open;
extern unsigned int open_count;
static bool radio_ready = true;
static bool modem_ready;
static atomic_t platform_waits;
static int rac_calls;
static int modem_calls;
static smtc_modem_return_code_t status_result = SMTC_MODEM_RC_OK;
static void (*modem_event_callback)(void);
static bool event_pending;
static smtc_modem_event_t modem_event;
static smtc_modem_status_mask_t modem_status;
static smtc_modem_return_code_t region_result = SMTC_MODEM_RC_OK;
static unsigned int region_sets;
/* Start enabled so a missing reset during backend initialization is observable. */
static bool modem_join_backoff_bypass = true;
static smtc_modem_return_code_t bypass_query_result = SMTC_MODEM_RC_OK;
static smtc_modem_class_t modem_class;
static bool queue_startup_event = true;
static smtc_modem_event_type_t startup_type = SMTC_MODEM_EVENT_RESET;
static smtc_modem_return_code_t event_read_result = SMTC_MODEM_RC_OK;
static K_SEM_DEFINE(init_started, 0, 1);
static K_THREAD_STACK_DEFINE(init_stack, 2048);
static struct k_thread init_thread;
static int concurrent_result;
static unsigned int confirm_calls;

int rzi_boot_confirm(void)
{
	/* Fail the first write so the waiting caller must retry confirmation. */
	return ++confirm_calls == 1 ? -RZI_ERR_IO : 0;
}

static void concurrent_init(void *arg1, void *arg2, void *arg3)
{
	ARG_UNUSED(arg1);
	ARG_UNUSED(arg2);
	ARG_UNUSED(arg3);
	k_sem_take(&init_started, K_FOREVER);
	concurrent_result = rzi_init();
}

bool rzi_usp_radio_is_ready(const struct device *dev)
{
	ARG_UNUSED(dev);
	return radio_ready;
}

void test_platform_init(void)
{
	atomic_inc(&platform_waits);
	k_sem_give(&init_started);
}

void smtc_rac_init(void)
{
	/* Multiple callers can wait for HAL readiness before the single RAC start. */
	zassert_true(atomic_get(&platform_waits) > rac_calls);
	rac_calls++;
}

void smtc_modem_init(void (*callback)(void))
{
	modem_event_callback = callback;
	modem_calls++;
	zassert_equal(rac_calls, modem_calls);
	if (event_read_result != SMTC_MODEM_RC_OK) {
		/* Notify a queue read error, then deliver RESET in this same init call. */
		callback();
		event_read_result = SMTC_MODEM_RC_OK;
	}
	event_pending = queue_startup_event;
	modem_event = (smtc_modem_event_t){
		.event_type = startup_type,
	};
	/* LBM calls its consumer inline when it queues RESET at the end of init. */
	if (event_pending) {
		callback();
		zassert_false(event_pending, "Startup event was not read by the inline callback");
	}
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
	if (event_read_result != SMTC_MODEM_RC_OK) {
		return event_read_result;
	}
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

smtc_modem_return_code_t smtc_modem_get_join_duty_cycle_backoff_bypass(uint8_t stack, bool *enable)
{
	zassert_equal(stack, RZI_LORAWAN_USP_STACK_ID);
	*enable = modem_join_backoff_bypass;
	return bypass_query_result;
}

smtc_modem_return_code_t smtc_modem_set_join_duty_cycle_backoff_bypass(uint8_t stack, bool enable)
{
	zassert_equal(stack, RZI_LORAWAN_USP_STACK_ID);
	modem_join_backoff_bypass = enable;
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_set_region(uint8_t stack, smtc_modem_region_t region)
{
	zassert_equal(stack, RZI_LORAWAN_USP_STACK_ID);
	region_sets++;
	if (region == SMTC_MODEM_REGION_US_915) {
		return SMTC_MODEM_RC_INVALID;
	}
	zassert_equal(region, SMTC_MODEM_REGION_EU_868);
	k_sem_give(&init_started);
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

/* Backend-only cases capture raw events, then restore the resident service sink. */
static rzi_lorawan_event_sink_t saved_sink;

static void begin_capture(void)
{
	zassert_ok(rzi_init());
	rzi_usp_lock();
	saved_sink = rzi_lorawan_usp_set_event_sink(capture_backend_event);
	rzi_usp_unlock();
}

static void end_capture(void)
{
	zassert_ok(rzi_lorawan_backend.base.leave());
	rzi_usp_lock();
	rzi_lorawan_usp_set_event_sink(saved_sink);
	rzi_usp_unlock();
}

K_MSGQ_DEFINE_STATIC_TYPE(callback_events, enum rzi_lorawan_event_type, 4);

static void capture_event_type(const struct rzi_lorawan_event *event, void *unused)
{
	ARG_UNUSED(unused);
	zassert_ok(k_msgq_put(&callback_events, &event->type, K_NO_WAIT));
}

static void assert_services_not_ready(void)
{
	struct rzi_lorawan_multicast_info info;
	size_t count = 99;
	enum rzi_lorawan_region region;
	bool bypass = true;
	uint16_t active[RZI_LORAWAN_CHANNEL_MASK_WORDS];

	zassert_equal(rzi_lorawan_list_multicast_sessions(&info, 1, &count), -RZI_ERR_NOT_READY);
	zassert_equal(count, 99);
	zassert_equal(rzi_lorawan_get_join_backoff_bypass(&bypass), -RZI_ERR_NOT_READY);
	zassert_true(bypass);
	zassert_equal(rzi_lorawan_get_active_channel_mask(active, ARRAY_SIZE(active)),
		      -RZI_ERR_NOT_READY);
	zassert_false(rzi_usp_is_ready());
	zassert_equal(rzi_lora_set_modulation(RZI_LORA_MOD_LORA), -RZI_ERR_NOT_READY);
	zassert_equal(rzi_lorawan_set_region(RZI_LORAWAN_REGION_US_915), -RZI_ERR_NOT_READY);
	zassert_ok(rzi_lorawan_get_region(&region));
	zassert_equal(region, RZI_LORAWAN_REGION_EU_868);
	zassert_equal(region_sets, 0);
}

ZTEST(rzi_usp_platform, test_backend_initialization_failures_can_be_retried)
{
	const struct rzi_lorawan_callbacks callbacks = {.on_event = capture_event_type};
	struct rzi_lora_config config;
	bool bypass = true;
	const char *before_init;
	const char *after_init;
	char expected[40];
	enum rzi_lorawan_event_type type;

	snprintk(expected, sizeof(expected), "LoRaWAN 1.0.4 (LBM %u.%u.%u)",
		 (unsigned int)LORA_BASICS_MODEM_FW_VERSION_MAJOR,
		 (unsigned int)LORA_BASICS_MODEM_FW_VERSION_MINOR,
		 (unsigned int)LORA_BASICS_MODEM_FW_VERSION_PATCH);
	zassert_equal(rzi_lorawan_get_protocol_version(NULL), -RZI_ERR_INVALID);
	zassert_ok(rzi_lorawan_get_protocol_version(&before_init));
	zassert_str_equal(before_init, expected);

	zassert_ok(rzi_lorawan_register_callbacks(&callbacks));
	assert_services_not_ready();
	zassert_equal(modem_calls, 0);
	zassert_equal(usp_mac_ops.request_ping_slot_info(), -RZI_ERR_NOT_READY);
	radio_ready = false;
	zassert_equal(rzi_init(), -RZI_ERR_NO_DEVICE);
	zassert_equal(atomic_get(&platform_waits), 0);
	radio_ready = true;
	zassert_equal(rzi_init(), -RZI_ERR_IO);
	zassert_equal(modem_calls, 1);
	modem_ready = true;
	status_result = SMTC_MODEM_RC_FAIL;
	zassert_equal(rzi_init(), -RZI_ERR_IO);
	zassert_equal(modem_calls, 2);
	status_result = SMTC_MODEM_RC_OK;
	event_read_result = SMTC_MODEM_RC_NOT_INIT;
	zassert_equal(rzi_init(), -RZI_ERR_NOT_READY);
	assert_services_not_ready();
	/* No notification or an unrelated event must not gate modem readiness. */
	queue_startup_event = !IS_ENABLED(TEST_DEFER_SERVICES);
	if (IS_ENABLED(TEST_P2P_FIRST)) {
		startup_type = SMTC_MODEM_EVENT_TXDONE;
	}
	zassert_equal(modem_calls, 3);
	zassert_equal(mac_events, 0);

	/* Both callers fail on the second P2P reservation, without leaking TX. */
	fail_rx_open = true;
	k_sem_reset(&init_started);
	k_thread_create(&init_thread, init_stack, K_THREAD_STACK_SIZEOF(init_stack),
			concurrent_init, NULL, NULL, NULL, K_PRIO_COOP(0), 0, K_NO_WAIT);
	zassert_equal(rzi_init(), -RZI_ERR_NO_RESOURCE);
	zassert_ok(k_thread_join(&init_thread, K_SECONDS(1)));
	zassert_equal(concurrent_result, -RZI_ERR_NO_RESOURCE);
	zassert_equal(open_count, 0);
	zassert_true(rzi_usp_is_ready());
	fail_rx_open = false;
	region_result = SMTC_MODEM_RC_FAIL;
	zassert_equal(rzi_init(), -RZI_ERR_IO);
	zassert_equal(rzi_lora_receive(100), -RZI_ERR_NOT_READY);
	zassert_equal(rzi_lorawan_join(), -RZI_ERR_NOT_READY);
	zassert_equal(region_sets, 1);
	/* Configuration remains writable after partial startup. */
	zassert_ok(rzi_lora_get_config(&config));
	config.frequency_hz = 868300000U;
	zassert_ok(rzi_lora_set_config(&config));
	zassert_equal(confirm_calls, 0);
	/* Race the retry while the first caller is applying the region. */
	region_result = SMTC_MODEM_RC_OK;
	k_sem_reset(&init_started);
	k_thread_create(&init_thread, init_stack, K_THREAD_STACK_SIZEOF(init_stack),
			concurrent_init, NULL, NULL, NULL, K_PRIO_COOP(0), 0, K_NO_WAIT);
	bool scratch = IS_ENABLED(CONFIG_MCUBOOT_BOOTLOADER_MODE_SWAP_SCRATCH);

	zassert_equal(rzi_init(), scratch ? -RZI_ERR_IO : 0);
	zassert_ok(k_thread_join(&init_thread, K_SECONDS(1)));
	zassert_ok(concurrent_result);
	zassert_equal(confirm_calls, scratch ? 2 : 0);
	zassert_ok(rzi_lorawan_get_protocol_version(&after_init));
	zassert_equal_ptr(after_init, before_init);
	zassert_str_equal(after_init, expected);
	zassert_equal(open_count, 2);
	zassert_equal(region_sets, 2);
	zassert_false(rzi_lora_receive_active());
	zassert_ok(rzi_lorawan_get_join_backoff_bypass(&bypass));
	zassert_false(bypass);
	zassert_ok(rzi_lorawan_set_join_backoff_bypass(true));
	zassert_ok(rzi_lora_set_modulation(RZI_LORA_MOD_FSK));
	if (IS_ENABLED(TEST_P2P_FIRST)) {
		zassert_ok(rzi_lora_receive(65535));
	}
	zassert_ok(rzi_init());
	zassert_equal(confirm_calls, scratch ? 2 : 0);
	zassert_equal(modem_calls, 4);
	zassert_equal(open_count, 2);
	zassert_equal(region_sets, 2);
	zassert_ok(rzi_lorawan_get_join_backoff_bypass(&bypass));
	zassert_true(bypass);
	/* A subsequent event confirms the dispatcher did not replay startup events. */
	inject_modem_event((smtc_modem_event_t){.event_type = SMTC_MODEM_EVENT_RESET});
	inject_modem_event(
		(smtc_modem_event_t){.event_type = SMTC_MODEM_EVENT_REGIONAL_DUTY_CYCLE});
	zassert_ok(k_msgq_get(&callback_events, &type, K_SECONDS(1)));
	zassert_equal(type, RZI_LORAWAN_EVENT_REGIONAL_DUTY_CYCLE);
	zassert_equal(region_sets, 2);
	if (!IS_ENABLED(TEST_P2P_FIRST)) {
		zassert_ok(rzi_lora_set_modulation(RZI_LORA_MOD_FSK));
		zassert_ok(rzi_lora_receive(65535));
	}
	zassert_equal(smtc_rac_get_context(RAC_VERY_LOW_PRIORITY)->modulation_type,
		      SMTC_RAC_MODULATION_FSK);
	zassert_equal(smtc_rac_get_context(RAC_VERY_LOW_PRIORITY)->radio_params.fsk.frequency_in_hz,
		      config.frequency_hz);
	zassert_ok(rzi_lorawan_unregister_callbacks(&callbacks));
	zassert_true(rzi_lora_receive_active());
	zassert_ok(rzi_lora_receive(0));
	zassert_ok(rzi_lora_receive(100));
	zassert_equal(rzi_lora_set_modulation(RZI_LORA_MOD_LORA), 0);
	zassert_false(rzi_lora_receive_active());
	zassert_equal(open_count, 2);
	zassert_equal(modem_calls, 4);

	/* A rejected region must leave the running service and cache intact. */
	enum rzi_lorawan_region region;
	unsigned int calls = region_sets;

	zassert_equal(rzi_lorawan_set_region((enum rzi_lorawan_region)UINT8_MAX), -RZI_ERR_INVALID);
	zassert_equal(region_sets, calls);
	region_result = SMTC_MODEM_RC_BUSY;
	zassert_equal(rzi_lorawan_set_region(RZI_LORAWAN_REGION_EU_868), -RZI_ERR_BUSY);
	region_result = SMTC_MODEM_RC_OK;
	zassert_equal(rzi_lorawan_set_region(RZI_LORAWAN_REGION_US_915), -RZI_ERR_NOT_SUPPORTED);
	zassert_equal(region_sets, calls + 2);
	zassert_ok(rzi_lorawan_get_region(&region));
	zassert_equal(region, RZI_LORAWAN_REGION_EU_868);
	zassert_ok(rzi_lorawan_set_region(region));
}

static bool attempt_running;
extern unsigned int leave_calls;

bool rzi_usp_lbm_join_running(uint8_t stack_id)
{
	zassert_equal(stack_id, RZI_LORAWAN_USP_STACK_ID);
	zassert_equal(rac_api_mutex.owner, k_current_get());
	return attempt_running;
}

extern struct rzi_usp_beacon_frame modem_beacon;
extern uint32_t modem_beacon_count;
extern uint32_t modem_beacon_freq;

#ifdef CONFIG_LORA_BASICS_MODEM_CERTIFICATION
static bool modem_cert_mode;
static bool modem_cert_port = true;
static smtc_modem_return_code_t cert_port_result = SMTC_MODEM_RC_OK;

smtc_modem_return_code_t smtc_modem_get_certification_mode(uint8_t stack, bool *enabled)
{
	zassert_equal(stack, RZI_LORAWAN_USP_STACK_ID);
	*enabled = modem_cert_mode;
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_set_certification_mode(uint8_t stack, bool enabled)
{
	zassert_equal(stack, RZI_LORAWAN_USP_STACK_ID);
	modem_cert_mode = enabled;
	/* lr1mac_core_certification_set() updates the bypass at the same time. */
	modem_join_backoff_bypass = enabled;
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_get_certification_port_enabled(uint8_t stack, bool *enabled)
{
	zassert_equal(stack, RZI_LORAWAN_USP_STACK_ID);
	*enabled = modem_cert_port;
	return cert_port_result;
}

smtc_modem_return_code_t smtc_modem_set_certification_port_enabled(uint8_t stack, bool enabled)
{
	zassert_equal(stack, RZI_LORAWAN_USP_STACK_ID);
	if (cert_port_result == SMTC_MODEM_RC_OK) {
		modem_cert_port = enabled;
	}
	return cert_port_result;
}
#endif

ZTEST(rzi_usp_platform, test_join_backoff_bypass_reads_modem)
{
	bool enabled = false;

	zassert_equal(rzi_lorawan_get_join_backoff_bypass(NULL), -RZI_ERR_INVALID);
	zassert_ok(rzi_lorawan_set_join_backoff_bypass(true));
	zassert_ok(rzi_lorawan_get_join_backoff_bypass(&enabled));
	zassert_true(enabled);
	zassert_ok(rzi_lorawan_set_join_backoff_bypass(false));
	zassert_ok(rzi_lorawan_get_join_backoff_bypass(&enabled));
	zassert_false(enabled);

	/* No RZI setter call when the modem changes the switch itself. */
	modem_join_backoff_bypass = true;
	bypass_query_result = SMTC_MODEM_RC_BUSY;
	zassert_equal(rzi_lorawan_get_join_backoff_bypass(&enabled), -RZI_ERR_BUSY);
	zassert_false(enabled);
	bypass_query_result = SMTC_MODEM_RC_OK;
	zassert_ok(rzi_lorawan_get_join_backoff_bypass(&enabled));
	zassert_true(enabled);
	zassert_ok(rzi_lorawan_set_join_backoff_bypass(false));
}

ZTEST(rzi_usp_platform, test_certification_port_control)
{
	bool enabled = false;

	zassert_equal(rzi_lorawan_get_certification_port_enabled(NULL), -RZI_ERR_INVALID);
#ifdef CONFIG_LORA_BASICS_MODEM_CERTIFICATION
	zassert_ok(rzi_lorawan_get_certification_port_enabled(&enabled));
	zassert_true(enabled);
	zassert_ok(rzi_lorawan_set_certification_port_enabled(false));
	zassert_false(modem_cert_port);
	zassert_false(modem_cert_mode);
	zassert_ok(rzi_lorawan_set_join_backoff_bypass(false));
	zassert_ok(rzi_lorawan_set_certification_mode(true));
	zassert_ok(rzi_lorawan_get_join_backoff_bypass(&enabled));
	zassert_true(enabled);
	zassert_ok(rzi_lorawan_get_certification_port_enabled(&enabled));
	zassert_false(enabled);
	cert_port_result = SMTC_MODEM_RC_BUSY;
	zassert_equal(rzi_lorawan_set_certification_port_enabled(true), -RZI_ERR_BUSY);
	zassert_false(modem_cert_port);
	enabled = true;
	zassert_equal(rzi_lorawan_get_certification_port_enabled(&enabled), -RZI_ERR_BUSY);
	zassert_true(enabled);
	cert_port_result = SMTC_MODEM_RC_OK;
	modem_cert_port = true;
	zassert_ok(rzi_lorawan_get_certification_port_enabled(&enabled));
	zassert_true(enabled);
	zassert_ok(rzi_lorawan_set_certification_port_enabled(false));
	zassert_true(modem_cert_mode);
	zassert_ok(rzi_lorawan_set_certification_mode(false));
	zassert_ok(rzi_lorawan_get_join_backoff_bypass(&enabled));
	zassert_false(enabled);
	zassert_ok(rzi_lorawan_set_certification_port_enabled(true));
	zassert_false(modem_cert_mode);
#else
	zassert_equal(rzi_lorawan_get_certification_port_enabled(&enabled), -RZI_ERR_NOT_SUPPORTED);
	zassert_equal(rzi_lorawan_set_certification_port_enabled(false), -RZI_ERR_NOT_SUPPORTED);
#endif
}

ZTEST(rzi_usp_platform, test_beacon_readback)
{
	/* SF9 layout with the two CRCs computed independently. */
	static const uint8_t frame[] = {
		0, 0, 0xcc, 2, 0, 0, 0xf6, 0x92, 0, 0, 0x20, 1, 3, 0x81, 0, 0xf9, 0x0f,
	};
	uint32_t value = 101;
	enum rzi_lorawan_data_rate dr;
	struct rzi_lorawan_beacon_gateway gw;

	zassert_ok(rzi_init());
	zassert_ok(rzi_lorawan_get_beacon_data_rate(&dr));
	zassert_equal(dr, RZI_LORAWAN_DR_3);
	zassert_ok(rzi_lorawan_get_beacon_frequency(&value));
	zassert_equal(value, 869525000);
	modem_beacon_freq = 0;
	zassert_equal(rzi_lorawan_get_beacon_frequency(&value), -RZI_ERR_NO_DATA);
	zassert_equal(value, 869525000);
	modem_beacon_freq = 869525000;
	zassert_equal(rzi_lorawan_get_beacon_time(&value), -RZI_ERR_NO_DATA);
	zassert_equal(rzi_lorawan_get_beacon_gateway(&gw), -RZI_ERR_NO_DATA);
	memcpy(modem_beacon.data, frame, sizeof(frame));
	modem_beacon.size = sizeof(frame);
	modem_beacon.sf = 9;
	modem_beacon_count++;
	zassert_ok(rzi_lorawan_get_beacon_time(&value));
	zassert_equal(value, 716);
	zassert_ok(rzi_lorawan_get_beacon_gateway(&gw));
	zassert_true(gw.has_coordinates);
	zassert_equal(gw.latitude, 0x012000);
	zassert_equal(gw.longitude, 0x008103);
	zassert_equal(gw.net_id, 0);

	modem_beacon.data[8] = 3;
	zassert_equal(rzi_lorawan_get_beacon_gateway(&gw), -RZI_ERR_NO_DATA);
	zassert_true(gw.has_coordinates);
	zassert_ok(rzi_lorawan_get_beacon_time(&value));
	sys_put_le16(crc16_itu_t(0, &modem_beacon.data[8], 7), &modem_beacon.data[15]);
	zassert_ok(rzi_lorawan_get_beacon_gateway(&gw));
	zassert_false(gw.has_coordinates);
	zassert_equal(gw.net_id, 0x012000);
	zassert_equal(gw.gateway_id, 0x008103);
	zassert_equal(gw.latitude, 0);
	modem_beacon.data[8] = 4;
	sys_put_le16(crc16_itu_t(0, &modem_beacon.data[8], 7), &modem_beacon.data[15]);
	zassert_equal(rzi_lorawan_get_beacon_gateway(&gw), -RZI_ERR_NO_DATA);
	modem_beacon.data[2] ^= 1;
	zassert_equal(rzi_lorawan_get_beacon_time(&value), -RZI_ERR_NO_DATA);
	zassert_equal(value, 716);
	modem_beacon.data[2] ^= 1;
	modem_beacon.size = 4;
	zassert_equal(rzi_lorawan_get_beacon_time(&value), -RZI_ERR_NO_DATA);
	modem_beacon.size = sizeof(frame);
	zassert_ok(rzi_lorawan_backend.base.leave());
	zassert_equal(rzi_lorawan_get_beacon_time(&value), -RZI_ERR_NO_DATA);
}

extern uint8_t modem_rx_delay_s;
extern uint8_t modem_rx2_dr;
extern uint16_t modem_nonce;

ZTEST(rzi_usp_platform, test_lbm_receive_windows_power_and_nonce)
{
	uint32_t value;
	enum rzi_lorawan_data_rate dr;
	uint8_t power;
	uint16_t nonce;

	zassert_ok(rzi_init());
	zassert_ok(rzi_lorawan_get_tx_power(&power));
	zassert_equal((int8_t)power, -2);
	for (int i = 0; i < 2; i++) {
		zassert_ok(rzi_lorawan_get_dev_nonce(&nonce));
		zassert_equal(nonce, 0);
	}
	modem_nonce = UINT16_MAX;
	zassert_ok(rzi_lorawan_get_dev_nonce(&nonce));
	zassert_equal(nonce, UINT16_MAX);
	zassert_ok(rzi_lorawan_clear_settings());
	zassert_ok(rzi_lorawan_get_dev_nonce(&nonce));
	zassert_equal(nonce, UINT16_MAX);
	zassert_equal(modem_nonce, UINT16_MAX);
	zassert_ok(rzi_lorawan_get_rx1_delay(&value));
	zassert_equal(value, 3000);
	modem_rx_delay_s = 7;
	zassert_ok(rzi_lorawan_get_rx2_delay(&value));
	zassert_equal(value, 8000);
	zassert_ok(rzi_lorawan_get_join_accept_delay1(&value));
	zassert_equal(value, 5000);
	zassert_ok(rzi_lorawan_get_join_accept_delay2(&value));
	zassert_equal(value, 6000);
	zassert_ok(rzi_lorawan_get_rx2_frequency(&value));
	zassert_equal(value, 923300000);
	zassert_ok(rzi_lorawan_get_rx2_data_rate(&dr));
	zassert_equal(dr, RZI_LORAWAN_DR_8);
	modem_rx2_dr = 16;
	zassert_equal(rzi_lorawan_get_rx2_data_rate(&dr), -RZI_ERR_INVALID);
	zassert_equal(dr, RZI_LORAWAN_DR_8);
	modem_rx2_dr = 8;
	zassert_equal(rzi_lorawan_get_tx_power(NULL), -RZI_ERR_INVALID);
	zassert_equal(rzi_lorawan_get_rx1_delay(NULL), -RZI_ERR_INVALID);
	zassert_equal(rzi_lorawan_get_join_accept_delay2(NULL), -RZI_ERR_INVALID);
	zassert_equal(rzi_lorawan_get_rx2_frequency(NULL), -RZI_ERR_INVALID);
	zassert_equal(rzi_lorawan_get_dev_nonce(NULL), -RZI_ERR_INVALID);
}

extern unsigned int lbt_writes;
extern unsigned int fail_lbt_read;

ZTEST(rzi_usp_platform, test_network_parameters_survive_lbt_toggle)
{
	bool enabled;
	int16_t threshold;
	uint32_t ms;
	uint32_t bw;

	zassert_ok(rzi_init());
	zassert_ok(rzi_lorawan_set_public_network(false));
	zassert_ok(rzi_lorawan_get_public_network(&enabled));
	zassert_false(enabled);
	zassert_ok(rzi_lorawan_set_public_network(true));
	zassert_ok(rzi_lorawan_set_lbt_rssi(-95));
	zassert_ok(rzi_lorawan_set_lbt_scan_time(11));
	unsigned int writes = lbt_writes;

	zassert_ok(rzi_lorawan_set_lbt(true));
	zassert_ok(rzi_lorawan_get_lbt(&enabled));
	zassert_true(enabled);
	zassert_ok(rzi_lorawan_set_lbt(false));
	/* Fail the snapshot and the read-modify-write independently. */
	fail_lbt_read = 1;
	zassert_equal(rzi_lorawan_set_lbt_rssi(-77), -RZI_ERR_IO);
	fail_lbt_read = 2;
	zassert_equal(rzi_lorawan_set_lbt_rssi(-78), -RZI_ERR_IO);
	fail_lbt_read = 2;
	zassert_equal(rzi_lorawan_set_lbt_scan_time(7), -RZI_ERR_IO);
	zassert_equal(lbt_writes, writes);
	zassert_equal(smtc_modem_lbt_get_parameters(0, &ms, &threshold, &bw), SMTC_MODEM_RC_OK);
	zassert_equal(ms, 11);
	zassert_equal(threshold, -95);
	zassert_equal(bw, 125000);
}

extern uint8_t modem_dev_eui[8];
extern uint8_t modem_join_eui[8];
extern smtc_modem_region_t modem_read_region;
extern bool fail_modem_read;

extern bool modem_otaa;
extern uint32_t modem_net_id;
extern uint8_t modem_channels[9];

ZTEST(rzi_usp_platform, test_live_net_id)
{
	uint32_t id = 0;

	zassert_ok(rzi_init());
	zassert_ok(rzi_lorawan_set_net_id(0x112233));
	modem_status = 0;
	modem_otaa = true;
	modem_net_id = 0xabcdef;
	zassert_ok(rzi_lorawan_get_net_id(&id));
	zassert_equal(id, 0x112233);
	modem_status = SMTC_MODEM_STATUS_JOINED;
	zassert_ok(rzi_lorawan_get_net_id(&id));
	zassert_equal(id, 0xabcdef);
	modem_net_id = 0;
	zassert_ok(rzi_lorawan_get_net_id(&id));
	zassert_equal(id, 0);
	status_result = SMTC_MODEM_RC_FAIL;
	zassert_equal(rzi_lorawan_get_net_id(&id), -RZI_ERR_IO);
	zassert_equal(id, 0);
	status_result = SMTC_MODEM_RC_OK;
	modem_otaa = false;
	zassert_ok(rzi_lorawan_get_net_id(&id));
	zassert_equal(id, 0x112233);
	modem_status = 0;
}

ZTEST(rzi_usp_platform, test_live_channel_mask)
{
	uint16_t mask[7] = {0};
	uint16_t stored[6];
	const uint16_t expected[] = {0x0201, 0, 0, 0, 0x80, 0, 0};

	zassert_ok(rzi_init());
	modem_read_region = SMTC_MODEM_REGION_US_915;
	zassert_ok(rzi_lorawan_get_channel_mask(stored, ARRAY_SIZE(stored)));
	memset(mask, 0xff, sizeof(mask));
	modem_channels[0] = 1;
	modem_channels[1] = 2;
	modem_channels[8] = 0x80;
	zassert_ok(rzi_lorawan_get_active_channel_mask(mask, ARRAY_SIZE(mask)));
	zassert_mem_equal(mask, expected, sizeof(expected));
	modem_channels[1] = 0x80;
	zassert_ok(rzi_lorawan_get_active_channel_mask(mask, 5));
	zassert_equal(mask[0], 0x8001);
	zassert_ok(rzi_lorawan_get_channel_mask(mask, ARRAY_SIZE(mask)));
	zassert_mem_equal(mask, stored, sizeof(stored));
	modem_read_region = SMTC_MODEM_REGION_AU_915;
	zassert_ok(rzi_lorawan_get_active_channel_mask(mask, 5));
	zassert_equal(mask[0], 0x8001);
	zassert_equal(rzi_lorawan_get_active_channel_mask(NULL, 5), -RZI_ERR_INVALID);
	zassert_equal(rzi_lorawan_get_active_channel_mask(mask, 4), -RZI_ERR_INVALID);
	fail_modem_read = true;
	zassert_equal(rzi_lorawan_get_active_channel_mask(mask, 5), -RZI_ERR_IO);
	fail_modem_read = false;
	modem_read_region = SMTC_MODEM_REGION_EU_868;
	zassert_equal(rzi_lorawan_get_active_channel_mask(mask, 5), -RZI_ERR_NOT_SUPPORTED);
	zassert_equal(mask[0], 0x8001);
}

extern struct rzi_lorawan_multicast_session modem_groups[4];
extern uint8_t modem_running;
extern uint8_t modem_waiting;
extern uint8_t fail_group_read_mask;
extern unsigned int modem_group_status_reads;

ZTEST(rzi_usp_platform, test_multicast_periodicity)
{
	struct rzi_lorawan_multicast_session session = {
		.group_id = 2,
		.device_class = RZI_LORAWAN_CLASS_B,
		.dev_addr = 42,
		.frequency_hz = 869525000,
		.data_rate = RZI_LORAWAN_DR_3,
	};
	const uint16_t invalid[] = {8, UINT16_MAX};
	const uint16_t valid[] = {0, 7};

	zassert_ok(rzi_init());
	modem_status = SMTC_MODEM_STATUS_JOINED;
	modem_class = SMTC_MODEM_CLASS_B;
	modem_groups[2].dev_addr = 99;
	for (size_t i = 0; i < ARRAY_SIZE(invalid); i++) {
		session.periodicity = invalid[i];
		zassert_equal(rzi_lorawan_add_multicast_session(&session), -RZI_ERR_INVALID);
		zassert_equal(modem_groups[2].dev_addr, 99);
		zassert_equal(modem_running | modem_waiting, 0);
	}
	for (size_t i = 0; i < ARRAY_SIZE(valid); i++) {
		session.periodicity = valid[i];
		zassert_ok(rzi_lorawan_add_multicast_session(&session));
		zassert_equal(modem_groups[2].periodicity, valid[i]);
		zassert_ok(rzi_lorawan_remove_multicast_session(session.dev_addr));
	}
	modem_class = SMTC_MODEM_CLASS_C;
	session.device_class = RZI_LORAWAN_CLASS_C;
	session.periodicity = UINT16_MAX;
	zassert_ok(rzi_lorawan_add_multicast_session(&session));
	zassert_ok(rzi_lorawan_remove_multicast_session(session.dev_addr));
	modem_status = 0;
	modem_class = SMTC_MODEM_CLASS_A;
}

ZTEST(rzi_usp_platform, test_live_multicast_groups)
{
	const uint8_t zero[16] = {0};
	struct rzi_lorawan_multicast_session session = {
		.group_id = -1,
		.device_class = RZI_LORAWAN_CLASS_C,
		.dev_addr = 42,
		.frequency_hz = 869525000,
		.data_rate = RZI_LORAWAN_DR_3,
		.application_session_key = {1},
		.network_session_key = {2},
	};
	struct rzi_lorawan_multicast_session out;
	size_t count;

	zassert_ok(rzi_init());
	modem_status = SMTC_MODEM_STATUS_JOINED;
	modem_class = SMTC_MODEM_CLASS_C;
	/* A group created outside the RZI API occupies its actual slot. */
	modem_groups[0] = session;
	modem_running = BIT(0);
	zassert_equal(rzi_lorawan_add_multicast_session(&session), -RZI_ERR_ALREADY);
	session.dev_addr = 43;
	session.group_id = 0;
	zassert_equal(rzi_lorawan_add_multicast_session(&session), -RZI_ERR_NO_RESOURCE);
	session.group_id = -1;
	zassert_ok(rzi_lorawan_add_multicast_session(&session));
	zassert_equal(modem_groups[1].dev_addr, 43);
	zassert_ok(rzi_lorawan_get_multicast_count(&count));
	zassert_equal(count, 2);
	modem_running = BIT(1);
	modem_groups[1].frequency_hz = 868100000;
	modem_groups[1].data_rate = RZI_LORAWAN_DR_5;
	modem_groups[1].dev_addr = 44;
	memset(&out, 0xff, sizeof(out));
	zassert_ok(rzi_lorawan_get_multicast_session(0, &out));
	zassert_equal(out.group_id, 1);
	zassert_equal(out.device_class, RZI_LORAWAN_CLASS_C);
	zassert_equal(out.dev_addr, 44);
	zassert_equal(out.frequency_hz, 868100000);
	zassert_equal(out.data_rate, RZI_LORAWAN_DR_5);
	zassert_equal(out.periodicity, 0);
	zassert_mem_equal(out.application_session_key, zero, sizeof(zero));
	zassert_mem_equal(out.network_session_key, zero, sizeof(zero));
	zassert_equal(rzi_lorawan_get_multicast_session(1, &out), -RZI_ERR_INVALID);
	fail_group_read_mask = BIT(1);
	out.dev_addr = 999;
	zassert_equal(rzi_lorawan_get_multicast_session(0, &out), -RZI_ERR_IO);
	zassert_equal(out.dev_addr, 999);
	fail_group_read_mask = 0;
	status_result = SMTC_MODEM_RC_BUSY;
	zassert_equal(rzi_lorawan_get_multicast_count(&count), -RZI_ERR_BUSY);
	zassert_equal(count, 2);
	status_result = SMTC_MODEM_RC_OK;
	zassert_ok(rzi_lorawan_remove_multicast_session(44));
	zassert_equal(modem_running, 0);
	modem_class = SMTC_MODEM_CLASS_B;
	session.device_class = RZI_LORAWAN_CLASS_B;
	session.periodicity = 4;
	zassert_ok(rzi_lorawan_add_multicast_session(&session));
	zassert_equal(modem_waiting, BIT(0));
	zassert_ok(rzi_lorawan_get_multicast_count(&count));
	zassert_equal(count, 1);
	zassert_ok(rzi_lorawan_get_multicast_session(0, &out));
	zassert_equal(out.device_class, RZI_LORAWAN_CLASS_B);
	zassert_equal(out.periodicity, 4);
	modem_running = modem_waiting;
	modem_waiting = 0;
	zassert_ok(rzi_lorawan_get_multicast_count(&count));
	zassert_equal(count, 1);
	modem_status = 0;
	zassert_ok(rzi_lorawan_get_multicast_count(&count));
	zassert_equal(count, 0);
	modem_status = SMTC_MODEM_STATUS_JOINED;
	zassert_ok(rzi_lorawan_clear_multicast_sessions());
	zassert_equal(modem_running, 0);
	modem_status = 0;
	modem_class = SMTC_MODEM_CLASS_A;
}

ZTEST(rzi_usp_platform, test_list_multicast_snapshot)
{
	struct rzi_lorawan_multicast_info entries[RZI_LORAWAN_MAX_MULTICAST_SESSIONS];
	struct rzi_lorawan_multicast_session session = {
		.group_id = 1,
		.device_class = RZI_LORAWAN_CLASS_B,
		.dev_addr = 0x11223344,
		.frequency_hz = 869525000,
		.data_rate = RZI_LORAWAN_DR_3,
		.periodicity = 7,
	};
	size_t count = 99;

	zassert_ok(rzi_init());
	zassert_equal(rzi_lorawan_list_multicast_sessions(NULL, 1, &count), -RZI_ERR_INVALID);
	zassert_equal(rzi_lorawan_list_multicast_sessions(entries, 1, NULL), -RZI_ERR_INVALID);
	zassert_equal(count, 99);
	modem_status = 0;
	zassert_ok(rzi_lorawan_list_multicast_sessions(entries, 0, &count));
	zassert_equal(count, 0);
	modem_status = SMTC_MODEM_STATUS_JOINED;
	modem_class = SMTC_MODEM_CLASS_B;
	zassert_ok(rzi_lorawan_clear_multicast_sessions());
	zassert_ok(rzi_lorawan_add_multicast_session(&session));
	/* A modem package such as FUOTA can occupy another slot without an RZI add. */
	modem_groups[3] = session;
	modem_groups[3].dev_addr = 0x55667788;
	modem_groups[3].periodicity = 2;
	modem_running = BIT(3);
	modem_group_status_reads = 0;
	entries[2].dev_addr = 123;
	zassert_ok(rzi_lorawan_list_multicast_sessions(entries, ARRAY_SIZE(entries), &count));
	zassert_equal(modem_group_status_reads, 4);
	zassert_equal(count, 2);
	zassert_equal(entries[0].group_id, 1);
	zassert_equal(entries[0].device_class, RZI_LORAWAN_CLASS_B);
	zassert_equal(entries[0].dev_addr, session.dev_addr);
	zassert_equal(entries[0].frequency_hz, session.frequency_hz);
	zassert_equal(entries[0].data_rate, session.data_rate);
	zassert_equal(entries[0].periodicity, 7);
	zassert_equal(entries[0].state, RZI_LORAWAN_MULTICAST_WAITING_BEACON);
	zassert_equal(entries[1].group_id, 3);
	zassert_equal(entries[1].dev_addr, 0x55667788);
	zassert_equal(entries[1].periodicity, 2);
	zassert_equal(entries[1].state, RZI_LORAWAN_MULTICAST_RUNNING);
	zassert_equal(entries[2].dev_addr, 123);

	modem_running |= modem_waiting;
	modem_waiting = 0;
	zassert_ok(rzi_lorawan_list_multicast_sessions(entries, 2, &count));
	zassert_equal(entries[0].state, RZI_LORAWAN_MULTICAST_RUNNING);
	zassert_ok(rzi_lorawan_remove_multicast_session(session.dev_addr));
	zassert_ok(rzi_lorawan_list_multicast_sessions(entries, 1, &count));
	zassert_equal(count, 1);
	zassert_equal(entries[0].group_id, 3);
	zassert_equal(entries[0].dev_addr, 0x55667788);

	modem_class = SMTC_MODEM_CLASS_A;
	zassert_ok(rzi_lorawan_list_multicast_sessions(entries, 1, &count));
	zassert_equal(count, 0);
	modem_class = SMTC_MODEM_CLASS_C;
	zassert_ok(rzi_lorawan_list_multicast_sessions(entries, 1, &count));
	zassert_equal(count, 1);
	zassert_equal(entries[0].device_class, RZI_LORAWAN_CLASS_C);
	zassert_equal(entries[0].state, RZI_LORAWAN_MULTICAST_RUNNING);
	zassert_equal(entries[0].periodicity, 0);
	zassert_ok(rzi_lorawan_clear_multicast_sessions());
	zassert_ok(rzi_lorawan_list_multicast_sessions(entries, 1, &count));
	zassert_equal(count, 0);
	modem_status = 0;
	modem_class = SMTC_MODEM_CLASS_A;
}

ZTEST(rzi_usp_platform, test_multicast_list_preserves_output_on_failure)
{
	struct rzi_lorawan_multicast_info entries[RZI_LORAWAN_MAX_MULTICAST_SESSIONS];
	uint8_t original[sizeof(entries)];
	size_t count = 99;

	zassert_ok(rzi_init());
	modem_status = SMTC_MODEM_STATUS_JOINED;
	modem_class = SMTC_MODEM_CLASS_C;
	modem_running = BIT_MASK(ARRAY_SIZE(entries));
	for (size_t i = 0; i < ARRAY_SIZE(entries); ++i) {
		modem_groups[i].dev_addr = 100 + i;
	}
	memset(entries, 0xa5, sizeof(entries));
	memcpy(original, entries, sizeof(entries));
	zassert_equal(rzi_lorawan_list_multicast_sessions(entries, 3, &count),
		      -RZI_ERR_NO_RESOURCE);
	zassert_equal(count, 4);
	zassert_mem_equal(entries, original, sizeof(entries));

	/* An error on the last group must not expose the first three entries. */
	count = 99;
	fail_group_read_mask = BIT(3);
	zassert_equal(rzi_lorawan_list_multicast_sessions(entries, 4, &count), -RZI_ERR_IO);
	fail_group_read_mask = 0;
	zassert_equal(count, 99);
	zassert_mem_equal(entries, original, sizeof(entries));
	status_result = SMTC_MODEM_RC_BUSY;
	zassert_equal(rzi_lorawan_list_multicast_sessions(entries, 4, &count), -RZI_ERR_BUSY);
	status_result = SMTC_MODEM_RC_OK;
	zassert_equal(count, 99);
	zassert_mem_equal(entries, original, sizeof(entries));
	zassert_ok(rzi_lorawan_list_multicast_sessions(entries, 4, &count));
	zassert_equal(count, 4);
	for (size_t i = 0; i < count; ++i) {
		zassert_equal(entries[i].group_id, i);
		zassert_equal(entries[i].dev_addr, 100 + i);
	}
	zassert_ok(rzi_lorawan_clear_multicast_sessions());
	modem_status = 0;
	modem_class = SMTC_MODEM_CLASS_A;
}

ZTEST(rzi_usp_platform, test_live_identity_and_region)
{
	const uint8_t saved[8] = {0x11};
	uint8_t out[8];
	enum rzi_lorawan_region region;

	zassert_ok(rzi_init());
	zassert_ok(rzi_lorawan_clear_settings());
	zassert_equal(rzi_lorawan_get_dev_eui(out, sizeof(out)), -RZI_ERR_NO_DATA);
	zassert_equal(rzi_lorawan_get_app_eui(out, sizeof(out)), -RZI_ERR_NO_DATA);
	zassert_ok(rzi_lorawan_set_dev_eui(saved, sizeof(saved)));
	zassert_ok(rzi_lorawan_set_app_eui(saved, sizeof(saved)));
	modem_dev_eui[0] = 0x22;
	modem_join_eui[0] = 0x33;
	modem_read_region = SMTC_MODEM_REGION_AU_915;
	zassert_ok(rzi_lorawan_get_dev_eui(out, sizeof(out)));
	zassert_mem_equal(out, modem_dev_eui, sizeof(out));
	zassert_ok(rzi_lorawan_get_app_eui(out, sizeof(out)));
	zassert_mem_equal(out, modem_join_eui, sizeof(out));
	zassert_ok(rzi_lorawan_get_region(&region));
	zassert_equal(region, RZI_LORAWAN_REGION_AU_915);

	/* Even a failing modem that touched its output cannot leak a partial result. */
	memcpy(out, saved, sizeof(out));
	modem_read_region = SMTC_MODEM_REGION_EU_868;
	fail_modem_read = true;
	zassert_equal(rzi_lorawan_get_dev_eui(out, sizeof(out)), -RZI_ERR_IO);
	zassert_equal(rzi_lorawan_get_app_eui(out, sizeof(out)), -RZI_ERR_IO);
	zassert_mem_equal(out, saved, sizeof(out));
	zassert_equal(rzi_lorawan_get_region(&region), -RZI_ERR_IO);
	fail_modem_read = false;
	modem_read_region = (smtc_modem_region_t)UINT8_MAX;
	zassert_equal(rzi_lorawan_get_region(&region), -RZI_ERR_NOT_SUPPORTED);
	zassert_equal(region, RZI_LORAWAN_REGION_AU_915);
	modem_read_region = SMTC_MODEM_REGION_EU_868;
	zassert_ok(rzi_lorawan_clear_settings());
	zassert_ok(rzi_lorawan_set_dev_eui(saved, sizeof(saved)));
}

ZTEST(rzi_usp_platform, test_independent_otaa_updates)
{
	const uint8_t dev[8] = {1};
	const uint8_t join[8] = {2};
	const uint8_t app[16] = {3};
	const uint8_t gen[16] = {4};
	const uint8_t next[16] = {5};
	uint8_t out[16];

	zassert_ok(rzi_init());
	zassert_ok(rzi_lorawan_clear_settings());
	deveui_calls = joineui_calls = appkey_calls = nwkkey_calls = 0;
	zassert_ok(rzi_lorawan_set_dev_eui(dev, sizeof(dev)));
	zassert_equal(deveui_calls, 1);
	zassert_equal(joineui_calls + appkey_calls + nwkkey_calls, 0);
	zassert_ok(rzi_lorawan_set_app_eui(join, sizeof(join)));
	zassert_ok(rzi_lorawan_set_app_eui(join, sizeof(join)));
	zassert_equal(joineui_calls, 1);
	zassert_mem_equal(modem_join_eui, join, sizeof(join));
	zassert_equal(appkey_calls + nwkkey_calls, 0);
	zassert_ok(rzi_lorawan_set_app_key(app, sizeof(app)));
	zassert_equal(nwkkey_calls, 1);
	zassert_equal(appkey_calls, 1);
	zassert_mem_equal(modem_nwkkey, app, sizeof(app));
	zassert_mem_equal(modem_appkey, app, sizeof(app));

	memcpy(out, next, sizeof(out));
	zassert_equal(rzi_lorawan_get_nwk_key(NULL, sizeof(out)), -RZI_ERR_INVALID);
	zassert_equal(rzi_lorawan_set_nwk_key(next, sizeof(next) - 1), -RZI_ERR_INVALID);
	zassert_equal(rzi_lorawan_set_nwk_key(next, sizeof(next)), -RZI_ERR_NOT_SUPPORTED);
	zassert_equal(rzi_lorawan_get_nwk_key(out, sizeof(out)), -RZI_ERR_NOT_SUPPORTED);
	zassert_mem_equal(out, next, sizeof(out));
	zassert_equal(nwkkey_calls + appkey_calls, 2);
	zassert_ok(rzi_lorawan_get_app_key(out, sizeof(out)));
	zassert_mem_equal(out, app, sizeof(app));

	zassert_ok(rzi_lorawan_set_gen_app_key(gen, sizeof(gen)));
	zassert_equal(nwkkey_calls, 1);
	zassert_equal(appkey_calls, 2);
	zassert_ok(rzi_lorawan_set_app_key(next, sizeof(next)));
	zassert_equal(nwkkey_calls, 2);
	zassert_equal(appkey_calls, 2);
	zassert_mem_equal(modem_nwkkey, next, sizeof(next));
	zassert_mem_equal(modem_appkey, gen, sizeof(gen));
	zassert_equal(deveui_calls, 1);
	zassert_equal(joineui_calls, 1);
	zassert_ok(rzi_lorawan_clear_settings());
}

ZTEST(rzi_usp_platform, test_otaa_partial_key_failure)
{
	const uint8_t old_key[16] = {0x45};
	const uint8_t new_key[16] = {0x67};
	uint8_t stored[16];

	zassert_ok(rzi_init());
	zassert_ok(rzi_lorawan_clear_settings());
	zassert_ok(rzi_lorawan_set_app_key(old_key, sizeof(old_key)));
	zassert_mem_equal(modem_appkey, old_key, sizeof(old_key));
	unsigned int dev_before = deveui_calls;
	unsigned int join_before = joineui_calls;

	fail_next_nwkkey = true;
	zassert_not_equal(rzi_lorawan_set_app_key(new_key, sizeof(new_key)), 0);
	zassert_false(fail_next_nwkkey);
	zassert_equal(deveui_calls, dev_before);
	zassert_equal(joineui_calls, join_before);
	zassert_mem_equal(modem_nwkkey, old_key, sizeof(old_key));
	zassert_mem_equal(modem_appkey, old_key, sizeof(old_key));
	zassert_ok(rzi_lorawan_get_app_key(stored, sizeof(stored)));
	zassert_mem_equal(stored, old_key, sizeof(old_key));

	unsigned int before = session_clears;
	const uint8_t zeros[16] = {0};

	zassert_ok(rzi_lorawan_clear_settings());
	zassert_equal(session_clears, before + 1);
	zassert_mem_equal(modem_appkey, zeros, sizeof(zeros));
	zassert_equal(rzi_lorawan_get_app_key(stored, sizeof(stored)), -RZI_ERR_NO_DATA);
	zassert_ok(rzi_lorawan_set_app_key(old_key, sizeof(old_key)));
}

ZTEST(rzi_usp_platform, test_exclusive_radio_test_blocks_both_activations)
{
	struct rzi_lorawan_join_config config = {.activation = RZI_LORAWAN_ACTIVATION_OTAA};

	begin_capture();
	zassert_ok(rzi_lora_test_tone());
	zassert_equal(rzi_lorawan_backend.base.set_region(RZI_LORAWAN_REGION_EU_868),
		      -RZI_ERR_BUSY);
	zassert_equal(rzi_lorawan_backend.base.join(&config), -RZI_ERR_BUSY);
	config.activation = RZI_LORAWAN_ACTIVATION_ABP;
	zassert_equal(rzi_lorawan_backend.base.join(&config), -RZI_ERR_BUSY);
	zassert_ok(rzi_lora_test_stop());
	config.activation = RZI_LORAWAN_ACTIVATION_OTAA;
	zassert_ok(rzi_lorawan_backend.base.join(&config));
	end_capture();
}

ZTEST(rzi_usp_platform, test_raw_radio_tests_without_lbm_test_mode)
{
	struct rzi_lora_config config;
	int16_t rssi = 42;

	zassert_ok(rzi_init());
	zassert_ok(rzi_lora_get_config(&config));
	zassert_ok(rzi_lora_test_cw(config.frequency_hz, 10, 20));
	zassert_equal(rzi_lora_test_tx(1), -RZI_ERR_BUSY);
	zassert_ok(rzi_lora_test_stop());
	zassert_ok(rzi_lora_test_tx(2));
	zassert_equal(rzi_lora_test_rx(2), -RZI_ERR_BUSY);
	zassert_ok(rzi_lora_test_stop());
	zassert_ok(rzi_lora_test_rx(2));
	zassert_true(rzi_lora_receive_active());
	zassert_ok(rzi_lora_test_stop());
	zassert_false(rzi_lora_receive_active());
	/* This platform stub rejects direct radio access. */
	zassert_equal(rzi_lora_test_rssi(), -RZI_ERR_NOT_SUPPORTED);
	zassert_equal(rzi_lora_test_get_rssi(&rssi), -RZI_ERR_NOT_READY);
	zassert_equal(rssi, 42);
}

ZTEST(rzi_usp_platform, test_join_cancellation_windows)
{
	const struct rzi_lorawan_join_config config = {.activation = RZI_LORAWAN_ACTIVATION_OTAA};
	unsigned int before = leave_calls;

	begin_capture();
	unsigned int keys_before_join = appkey_calls;

	/* A scheduled first attempt has not entered the supervisor yet. */
	zassert_ok(rzi_lorawan_backend.base.join(&config));
	zassert_equal(appkey_calls, keys_before_join);
	zassert_ok(rzi_lorawan_backend.base.leave());
	zassert_equal(leave_calls, before + 1);

	zassert_ok(rzi_lorawan_backend.base.join(&config));
	modem_status = SMTC_MODEM_STATUS_JOINING;
	attempt_running = true;
	/* The same task owns TX, RX1 and RX2 until the supervisor updates it. */
	for (int i = 0; i < 3; i++) {
		zassert_equal(rzi_lorawan_backend.base.leave(), -RZI_ERR_BUSY);
	}
	zassert_equal(leave_calls, before + 1);
	/* Still JOINING during backoff, but the task has completed. */
	attempt_running = false;
	zassert_ok(rzi_lorawan_backend.base.leave());
	zassert_equal(leave_calls, before + 2);
	modem_status = 0;
	end_capture();
}

static int isr_result;

static void init_from_isr(const void *unused)
{
	struct rzi_lorawan_multicast_info info;
	size_t count = 99;

	ARG_UNUSED(unused);
	zassert_equal(rzi_lorawan_list_multicast_sessions(&info, 1, &count), -RZI_ERR_ISR);
	zassert_equal(count, 99);
	isr_result = rzi_init();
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
static unsigned int downlink_reads;
static smtc_modem_return_code_t downlink_read_result;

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
	zassert_equal(rac_api_mutex.owner, k_current_get());
	downlink_reads++;
	if (downlink_read_result != SMTC_MODEM_RC_OK) {
		return downlink_read_result;
	}
	zassert_not_equal(downlink_frames, 0);
	data[0] = downlink_frames;
	*size = 1;
	*metadata = (smtc_modem_dl_metadata_t){
		.fport = 2,
		.window = SMTC_MODEM_DL_WINDOW_RX1,
		.snr = downlink_frames == 2 ? 32 : -11,
	};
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

ZTEST(rzi_usp_platform, test_rejected_mac_requests_preserve_uplink_policy)
{
	enum rzi_lorawan_link_check_mode mode;
	bool enabled;
	const uint8_t data = 1;
	const smtc_modem_event_t done = {
		.event_type = SMTC_MODEM_EVENT_TXDONE,
		.event_data.txdone.status = SMTC_MODEM_EVENT_TXDONE_SENT,
	};

	zassert_ok(rzi_lorawan_request_link_check(RZI_LORAWAN_LINK_CHECK_DISABLED));
	zassert_ok(rzi_lorawan_request_device_time(false));
	mac_submit_result = SMTC_MODEM_RC_BUSY;
	zassert_equal(rzi_lorawan_request_link_check(RZI_LORAWAN_LINK_CHECK_EVERY_UPLINK),
		      -RZI_ERR_BUSY);
	zassert_equal(rzi_lorawan_request_device_time(true), -RZI_ERR_BUSY);
	zassert_ok(rzi_lorawan_get_link_check_mode(&mode));
	zassert_equal(mode, RZI_LORAWAN_LINK_CHECK_DISABLED);
	zassert_ok(rzi_lorawan_get_device_time_enabled(&enabled));
	zassert_false(enabled);

	mac_submit_result = SMTC_MODEM_RC_OK;
	mac_submissions = 0;
	zassert_ok(rzi_lorawan_backend.base.send(1, &data, 1, RZI_LORAWAN_MSG_UNCONFIRMED));
	zassert_equal(mac_submissions, 0);
	inject_modem_event(done);

	zassert_ok(rzi_lorawan_request_link_check(RZI_LORAWAN_LINK_CHECK_EVERY_UPLINK));
	zassert_ok(rzi_lorawan_request_device_time(true));
	mac_submit_result = SMTC_MODEM_RC_FAIL;
	zassert_equal(rzi_lorawan_request_link_check(RZI_LORAWAN_LINK_CHECK_ONCE), -RZI_ERR_IO);
	zassert_equal(rzi_lorawan_request_device_time(true), -RZI_ERR_IO);
	zassert_ok(rzi_lorawan_get_link_check_mode(&mode));
	zassert_equal(mode, RZI_LORAWAN_LINK_CHECK_EVERY_UPLINK);
	zassert_ok(rzi_lorawan_get_device_time_enabled(&enabled));
	zassert_true(enabled);

	mac_submit_result = SMTC_MODEM_RC_OK;
	mac_submissions = 0;
	zassert_ok(rzi_lorawan_backend.base.send(1, &data, 1, RZI_LORAWAN_MSG_UNCONFIRMED));
	zassert_equal(mac_submissions, 1);
	zassert_equal(last_mac_request, SMTC_MODEM_LORAWAN_MAC_REQ_LINK_CHECK |
						SMTC_MODEM_LORAWAN_MAC_REQ_DEVICE_TIME);
	inject_modem_event(done);
	zassert_ok(rzi_lorawan_request_link_check(RZI_LORAWAN_LINK_CHECK_ONCE));
	zassert_ok(rzi_lorawan_get_link_check_mode(&mode));
	zassert_equal(mode, RZI_LORAWAN_LINK_CHECK_DISABLED);
	zassert_ok(rzi_lorawan_request_device_time(false));
}

ZTEST(rzi_usp_platform, test_mac_requests_follow_only_accepted_uplinks)
{
	const uint8_t payload[] = {1};
	bool busy;
	const smtc_modem_event_t txdone = {
		.event_type = SMTC_MODEM_EVENT_TXDONE,
		.event_data.txdone.status = SMTC_MODEM_EVENT_TXDONE_SENT,
	};

	zassert_ok(rzi_init());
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
	zassert_ok(rzi_lorawan_backend.base.is_busy(&busy));
	zassert_false(busy);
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
	zassert_ok(rzi_lorawan_backend.base.is_busy(&busy));
	zassert_true(busy);
	inject_modem_event(txdone);
	zassert_ok(rzi_lorawan_backend.base.is_busy(&busy));
	zassert_false(busy);

	zassert_ok(rzi_lorawan_request_device_time(false));
	zassert_ok(rzi_lorawan_request_link_check(RZI_LORAWAN_LINK_CHECK_ONCE));
	zassert_equal(mac_submissions, 4);
	zassert_ok(rzi_lorawan_backend.base.send(1, payload, sizeof(payload),
						 RZI_LORAWAN_MSG_UNCONFIRMED));
	zassert_equal(mac_submissions, 4);
	inject_modem_event(txdone);
}

ZTEST(rzi_usp_platform, test_modem_losses_deliver_only_the_current_result)
{
	const smtc_modem_event_t events[] = {
		{.event_type = SMTC_MODEM_EVENT_REGIONAL_DUTY_CYCLE, .missed_events = 1},
		{.event_type = SMTC_MODEM_EVENT_LINK_CHECK,
		 .missed_events = 3,
		 .event_data.link_check.status = SMTC_MODEM_EVENT_MAC_REQUEST_NOT_ANSWERED},
		{.event_type = SMTC_MODEM_EVENT_CLASS_B_STATUS,
		 .missed_events = 4,
		 .event_data.class_b_status.status = SMTC_MODEM_EVENT_CLASS_B_READY},
		{.event_type = SMTC_MODEM_EVENT_TXDONE,
		 .missed_events = 5,
		 .event_data.txdone.status = SMTC_MODEM_EVENT_TXDONE_SENT},
	};
	const enum rzi_lorawan_event_type expected[] = {
		RZI_LORAWAN_EVENT_REGIONAL_DUTY_CYCLE,
		RZI_LORAWAN_EVENT_LINK_CHECK,
		RZI_LORAWAN_EVENT_CLASS_B_STATUS,
		RZI_LORAWAN_EVENT_TXDONE,
	};
	const uint8_t payload[] = {1};

	BUILD_ASSERT(ARRAY_SIZE(events) == ARRAY_SIZE(expected));
	begin_capture();
	zassert_ok(rzi_lorawan_backend.base.set_class(RZI_LORAWAN_CLASS_B));
	zassert_ok(rzi_lorawan_backend.base.send(1, payload, sizeof(payload),
						 RZI_LORAWAN_MSG_CONFIRMED));
	for (size_t i = 0; i < ARRAY_SIZE(events); i++) {
		mac_events = 0;
		inject_modem_event(events[i]);
		zassert_equal(mac_events, 1);
		zassert_equal(last_mac_event.payload.notification.event.type, expected[i]);
	}
	end_capture();
}

ZTEST(rzi_usp_platform, test_coalesced_downlink_notifications)
{
	smtc_modem_event_t event = {.event_type = SMTC_MODEM_EVENT_DOWNDATA, .missed_events = 1};
	struct rzi_lorawan_downlink frame;
	uint8_t data[RZI_LORAWAN_MAX_PAYLOAD];
	uint8_t remaining;

	begin_capture();
	mac_events = 0;
	downlink_reads = 0;
	downlink_frames = 2;
	inject_modem_event(event);
	zassert_equal(mac_events, 1);
	zassert_equal(last_mac_event.payload.notification.event.type, RZI_LORAWAN_EVENT_DOWNDATA);
	zassert_is_null(last_mac_event.payload.notification.event.downlink.data);
	zassert_equal(downlink_reads, 0);
	zassert_ok(rzi_lorawan_backend.base.get_downlink(&frame, data, &remaining));
	zassert_equal(remaining, 1);
	zassert_equal(frame.data[0], 2);
	zassert_equal(frame.port, 2);
	zassert_equal(frame.snr_db, 8);
	zassert_equal(frame.window, RZI_LORAWAN_RX_WINDOW_RX1);

	/* A new arrival during the drain needs no second wakeup. */
	downlink_frames++;
	event.missed_events = 0;
	inject_modem_event(event);
	zassert_equal(mac_events, 1);
	zassert_ok(rzi_lorawan_backend.base.get_downlink(&frame, data, &remaining));
	zassert_equal(remaining, 1);
	zassert_ok(rzi_lorawan_backend.base.get_downlink(&frame, data, &remaining));
	zassert_equal(remaining, 0);
	zassert_equal(frame.data[0], 1);
	zassert_equal(frame.snr_db, -2);
	zassert_equal(mac_events, 1);
	zassert_equal(downlink_reads, 3);

	mac_events = 0;
	event.missed_events = 1;
	downlink_frames = 1;
	inject_modem_event(event);
	zassert_equal(mac_events, 1);
	zassert_ok(rzi_lorawan_backend.base.get_downlink(&frame, data, &remaining));
	zassert_equal(mac_events, 1);
	zassert_equal(remaining, 0);
	zassert_equal(frame.data[0], 1);

	mac_events = 0;
	event.missed_events = 0;
	downlink_read_result = SMTC_MODEM_RC_FAIL;
	inject_modem_event(event);
	zassert_equal(rzi_lorawan_backend.base.get_downlink(&frame, data, &remaining), -RZI_ERR_IO);
	downlink_read_result = SMTC_MODEM_RC_OK;
	downlink_frames = 1;
	inject_modem_event(event);
	zassert_equal(mac_events, 2);
	zassert_ok(rzi_lorawan_backend.base.get_downlink(&frame, data, &remaining));
	zassert_equal(remaining, 0);
	end_capture();
}

K_MSGQ_DEFINE_STATIC_TYPE(received_bytes, uint8_t, 4);

static void capture_downlink(const struct rzi_lorawan_event *event, void *user_data)
{
	ARG_UNUSED(user_data);
	zassert_not_equal(rac_api_mutex.owner, k_current_get());
	zassert_equal(event->type, RZI_LORAWAN_EVENT_DOWNDATA);
	zassert_equal(event->downlink.size, 1);
	zassert_equal(event->downlink.snr_db, event->downlink.data[0] == 2 ? 8 : -2);
	zassert_ok(k_msgq_put(&received_bytes, event->downlink.data, K_NO_WAIT));
}

ZTEST(rzi_usp_platform, test_downlink_dispatch_reads_once_per_frame)
{
	const struct rzi_lorawan_callbacks first = {.on_event = capture_downlink};
	const struct rzi_lorawan_callbacks second = {
		.on_event = capture_downlink,
		.user_data = &received_bytes,
	};
	const uint8_t expected[] = {2, 2, 1, 1};
	int8_t snr;

	zassert_ok(rzi_init());
	zassert_ok(rzi_lorawan_register_callbacks(&first));
	zassert_ok(rzi_lorawan_register_callbacks(&second));
	downlink_frames = 2;
	downlink_reads = 0;
	inject_modem_event((smtc_modem_event_t){
		.event_type = SMTC_MODEM_EVENT_DOWNDATA,
		.missed_events = 1,
	});
	for (size_t i = 0; i < ARRAY_SIZE(expected); i++) {
		uint8_t received;

		zassert_ok(k_msgq_get(&received_bytes, &received, K_SECONDS(1)));
		zassert_equal(received, expected[i]);
	}
	zassert_ok(rzi_lorawan_get_last_snr(&snr));
	zassert_equal(snr, -2);
	zassert_equal(rzi_lorawan_get_last_snr(NULL), -RZI_ERR_INVALID);
	zassert_ok(rzi_lorawan_unregister_callbacks(&first));
	zassert_ok(rzi_lorawan_unregister_callbacks(&second));
	zassert_ok(rzi_init());
	zassert_ok(rzi_lorawan_get_last_snr(&snr));
	zassert_equal(snr, -2);
	zassert_equal(downlink_reads, 2);
	zassert_equal(k_msgq_num_used_get(&received_bytes), 0);
}

ZTEST(rzi_usp_platform, test_link_check_results)
{
	smtc_modem_event_t event = {
		.event_type = SMTC_MODEM_EVENT_LINK_CHECK,
		.event_data.link_check.status = SMTC_MODEM_EVENT_MAC_REQUEST_ANSWERED,
	};

	begin_capture();
	mac_events = 0;
	link_reads = 0;
	link_read_result = SMTC_MODEM_RC_OK;
	rzi_lorawan_usp_handle_mac_result(&event);
	zassert_equal(mac_events, 1);
	zassert_equal(last_mac_event.payload.notification.event.type, RZI_LORAWAN_EVENT_LINK_CHECK);
	zassert_equal(last_mac_event.payload.notification.event.link_check.status,
		      RZI_LORAWAN_EVENT_MAC_REQUEST_ANSWERED);
	zassert_equal(last_mac_event.payload.notification.event.link_check.demod_margin, 7);
	zassert_equal(last_mac_event.payload.notification.event.link_check.gateway_count, 2);

	link_read_result = SMTC_MODEM_RC_FAIL;
	rzi_lorawan_usp_handle_mac_result(&event);
	zassert_equal(mac_events, 1);

	event.event_data.link_check.status = SMTC_MODEM_EVENT_MAC_REQUEST_NOT_ANSWERED;
	rzi_lorawan_usp_handle_mac_result(&event);
	zassert_equal(mac_events, 2);
	zassert_equal(link_reads, 2);
	zassert_equal(last_mac_event.payload.notification.event.type, RZI_LORAWAN_EVENT_LINK_CHECK);
	zassert_equal(last_mac_event.payload.notification.event.link_check.status,
		      RZI_LORAWAN_EVENT_MAC_REQUEST_NOT_ANSWERED);
	end_capture();
}

ZTEST(rzi_usp_platform, test_ping_slot_info_results)
{
	smtc_modem_event_t event = {
		.event_type = SMTC_MODEM_EVENT_CLASS_B_PING_SLOT_INFO,
		.event_data.class_b_ping_slot_info.status = SMTC_MODEM_EVENT_MAC_REQUEST_ANSWERED,
	};

	begin_capture();
	mac_events = 0;
	rzi_lorawan_usp_handle_mac_result(&event);
	zassert_equal(mac_events, 1);
	zassert_equal(last_mac_event.payload.notification.event.type,
		      RZI_LORAWAN_EVENT_CLASS_B_PING_SLOT_INFO);
	zassert_equal(last_mac_event.payload.notification.event.class_b_ping_slot_info.status,
		      RZI_LORAWAN_EVENT_MAC_REQUEST_ANSWERED);

	event.event_data.class_b_ping_slot_info.status = SMTC_MODEM_EVENT_MAC_REQUEST_NOT_ANSWERED;
	rzi_lorawan_usp_handle_mac_result(&event);
	zassert_equal(mac_events, 2);
	zassert_equal(last_mac_event.payload.notification.event.type,
		      RZI_LORAWAN_EVENT_CLASS_B_PING_SLOT_INFO);
	zassert_equal(last_mac_event.payload.notification.event.class_b_ping_slot_info.status,
		      RZI_LORAWAN_EVENT_MAC_REQUEST_NOT_ANSWERED);
	end_capture();
}

ZTEST(rzi_usp_platform, test_explicit_ping_slot_info_request)
{
	mac_events = 0;
	mac_submissions = 0;
	mac_submit_result = SMTC_MODEM_RC_BUSY;

	begin_capture();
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
	end_capture();
}

ZTEST(rzi_usp_platform, test_status_payloads_preserve_modem_values)
{
	const struct rzi_lorawan_event *event = &last_mac_event.payload.notification.event;

	begin_capture();
	inject_modem_event((smtc_modem_event_t){
		.event_type = SMTC_MODEM_EVENT_NO_DOWNLINK_THRESHOLD,
		.event_data.no_downlink.status = SMTC_MODEM_EVENT_NO_RX_THRESHOLD_ADR_BACKOFF_END |
						 SMTC_MODEM_EVENT_NO_RX_THRESHOLD_USER_THRESHOLD,
	});
	zassert_equal(event->type, RZI_LORAWAN_EVENT_NO_DOWNLINK_THRESHOLD);
	zassert_equal(event->no_downlink.reason_mask,
		      RZI_LORAWAN_EVENT_NO_RX_THRESHOLD_ADR_BACKOFF_END |
			      RZI_LORAWAN_EVENT_NO_RX_THRESHOLD_USER_THRESHOLD);

	inject_modem_event((smtc_modem_event_t){
		.event_type = SMTC_MODEM_EVENT_REGIONAL_DUTY_CYCLE,
		.event_data.regional_duty_cycle.status = 1,
	});
	zassert_equal(event->type, RZI_LORAWAN_EVENT_REGIONAL_DUTY_CYCLE);
	zassert_true(event->regional_duty_cycle.limited);
	inject_modem_event((smtc_modem_event_t){
		.event_type = SMTC_MODEM_EVENT_REGIONAL_DUTY_CYCLE,
		.event_data.regional_duty_cycle.status = 0,
	});
	zassert_equal(event->type, RZI_LORAWAN_EVENT_REGIONAL_DUTY_CYCLE);
	zassert_false(event->regional_duty_cycle.limited);

	mac_events = 0;
	for (int i = SMTC_MODEM_EVENT_TEST_MODE_ENDED; i <= SMTC_MODEM_EVENT_TEST_MODE_RX_ABORTED;
	     i++) {
		inject_modem_event((smtc_modem_event_t){
			.event_type = SMTC_MODEM_EVENT_TEST_MODE,
			.event_data.test_mode_status.status = i,
		});
	}
	zassert_equal(mac_events, 0);
	inject_modem_event((smtc_modem_event_t){
		.event_type = SMTC_MODEM_EVENT_REGIONAL_DUTY_CYCLE,
		.event_data.regional_duty_cycle.status = 1,
	});
	zassert_equal(mac_events, 1);
	zassert_true(event->regional_duty_cycle.limited);
	end_capture();
}

ZTEST(rzi_usp_platform, test_invalid_status_is_not_published)
{
	const smtc_modem_event_t invalid[] = {
		{.event_type = SMTC_MODEM_EVENT_TEST_MODE,
		 .event_data.test_mode_status.status = 0xff},
		{.event_type = SMTC_MODEM_EVENT_CLASS_B_STATUS,
		 .event_data.class_b_status.status = 0xff},
		{.event_type = SMTC_MODEM_EVENT_LINK_CHECK, .event_data.link_check.status = 0xff},
		{.event_type = SMTC_MODEM_EVENT_CLASS_B_PING_SLOT_INFO,
		 .event_data.class_b_ping_slot_info.status = 0xff},
		{.event_type = SMTC_MODEM_EVENT_NO_DOWNLINK_THRESHOLD,
		 .event_data.no_downlink.status = 0xff},
		{.event_type = SMTC_MODEM_EVENT_REGIONAL_DUTY_CYCLE,
		 .event_data.regional_duty_cycle.status = 2},
	};

	begin_capture();
	zassert_ok(rzi_lorawan_backend.base.set_class(RZI_LORAWAN_CLASS_B));
	for (size_t i = 0; i < ARRAY_SIZE(invalid); i++) {
		mac_events = 0;
		inject_modem_event(invalid[i]);
		zassert_equal(mac_events, 0);
	}
	end_capture();
}

ZTEST(rzi_usp_platform, test_modem_reset_is_ignored_during_uplink)
{
	const uint8_t payload[] = {1};
	const smtc_modem_event_t txdone = {
		.event_type = SMTC_MODEM_EVENT_TXDONE,
		.event_data.txdone.status = SMTC_MODEM_EVENT_TXDONE_SENT,
	};

	begin_capture();
	mac_events = 0;
	zassert_ok(rzi_lorawan_backend.base.send(1, payload, sizeof(payload),
						 RZI_LORAWAN_MSG_CONFIRMED));
	zassert_equal(rzi_lorawan_backend.base.send(1, payload, sizeof(payload),
						    RZI_LORAWAN_MSG_UNCONFIRMED),
		      -RZI_ERR_BUSY);
	zassert_equal(rzi_lorawan_backend.base.leave(), -RZI_ERR_BUSY);
	int calls = region_sets;

	inject_modem_event(
		(smtc_modem_event_t){.event_type = SMTC_MODEM_EVENT_RESET, .missed_events = 2});
	zassert_equal(mac_events, 0);
	zassert_equal(region_sets, calls);
	inject_modem_event(txdone);
	zassert_equal(mac_events, 1);
	zassert_equal(last_mac_event.payload.notification.event.type, RZI_LORAWAN_EVENT_TXDONE);
	zassert_equal(last_mac_event.payload.notification.event.txdone.message_type,
		      RZI_LORAWAN_MSG_CONFIRMED);
	zassert_equal(last_mac_event.payload.notification.event.txdone.status,
		      RZI_LORAWAN_EVENT_TXDONE_SENT);
	end_capture();
}

ZTEST(rzi_usp_platform, test_class_b_reports_readiness_changes)
{
	enum rzi_lorawan_class_b_state state;
	smtc_modem_event_t status = {
		.event_type = SMTC_MODEM_EVENT_CLASS_B_STATUS,
		.event_data.class_b_status.status = SMTC_MODEM_EVENT_CLASS_B_READY,
	};

	begin_capture();
	mac_events = 0;
	zassert_ok(rzi_lorawan_backend.base.set_class(RZI_LORAWAN_CLASS_B));
	zassert_equal(mac_events, 0);
	zassert_ok(usp_class_b_ops.get_state(&state));
	zassert_equal(state, RZI_LORAWAN_CLASS_B_IDLE);

	inject_modem_event(status);
	zassert_equal(mac_events, 1);
	zassert_equal(last_mac_event.payload.notification.event.type,
		      RZI_LORAWAN_EVENT_CLASS_B_STATUS);
	zassert_equal(last_mac_event.payload.notification.event.class_b.state,
		      RZI_LORAWAN_CLASS_B_ACTIVE);
	inject_modem_event(status);
	zassert_ok(rzi_lorawan_backend.base.set_class(RZI_LORAWAN_CLASS_B));
	zassert_equal(mac_events, 1);
	zassert_ok(usp_class_b_ops.get_state(&state));
	zassert_equal(state, RZI_LORAWAN_CLASS_B_ACTIVE);

	status.event_data.class_b_status.status = SMTC_MODEM_EVENT_CLASS_B_NOT_READY;
	inject_modem_event(status);
	zassert_equal(mac_events, 2);
	zassert_equal(last_mac_event.payload.notification.event.class_b.state,
		      RZI_LORAWAN_CLASS_B_IDLE);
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
	zassert_equal(last_mac_event.payload.notification.event.class_b.state,
		      RZI_LORAWAN_CLASS_B_IDLE);

	zassert_ok(rzi_lorawan_backend.base.set_class(RZI_LORAWAN_CLASS_B));
	zassert_equal(mac_events, 4);
	inject_modem_event(status);
	zassert_equal(mac_events, 5);
	zassert_ok(usp_class_b_ops.stop());
	zassert_equal(mac_events, 6);
	zassert_equal(last_mac_event.payload.notification.event.class_b.state,
		      RZI_LORAWAN_CLASS_B_IDLE);
	inject_modem_event(status);
	zassert_equal(mac_events, 6);
	end_capture();
}

ZTEST(rzi_usp_platform, test_unknown_txdone_and_device_time_status)
{
	const uint8_t payload[] = {1};
	smtc_modem_event_t time = {
		.event_type = SMTC_MODEM_EVENT_LORAWAN_MAC_TIME,
		.event_data.lorawan_mac_time.status = 0xff,
	};

	begin_capture();
	mac_events = 0;
	inject_modem_event(time);
	zassert_equal(mac_events, 0);
	time.event_data.lorawan_mac_time.status = SMTC_MODEM_EVENT_MAC_REQUEST_NOT_ANSWERED;
	inject_modem_event(time);
	zassert_equal(last_mac_event.payload.notification.event.type,
		      RZI_LORAWAN_EVENT_LORAWAN_MAC_TIME);
	zassert_equal(last_mac_event.payload.notification.event.lorawan_mac_time.status,
		      RZI_LORAWAN_EVENT_MAC_REQUEST_NOT_ANSWERED);

	zassert_ok(rzi_lorawan_backend.base.send(1, payload, sizeof(payload),
						 RZI_LORAWAN_MSG_UNCONFIRMED));
	inject_modem_event((smtc_modem_event_t){
		.event_type = SMTC_MODEM_EVENT_TXDONE,
		.event_data.txdone.status = 0xff,
	});
	zassert_equal(mac_events, 1);
	zassert_false(rzi_lorawan_usp_tx_pending());
	end_capture();
}

ZTEST_SUITE(rzi_usp_platform, NULL, NULL, NULL, NULL, NULL);
