/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Semtech USP and LoRa Basics Modem backend for RZI LoRaWAN.
 *
 * Requests enter through the rzi_lorawan_backend operation table at the end
 * of this file. The shared USP engine reports results through
 * rzi_lorawan_usp_on_event(). The LoRaWAN dispatcher runs application
 * callbacks after the backend has queued the events.
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>
#include <smtc_modem_api.h>
#include <smtc_modem_utilities.h>
#include <rzi/lorawan/lorawan.h>

#include "../lorawan_backend.h"
#include "lorawan_backend_usp_priv.h"
#include "lorawan_backend_usp_lbm.h"

/* --- Modem limits and build options --------------------------------------- */

#define STACK_ID RZI_LORAWAN_USP_STACK_ID

/* Optional packages follow the LBM build options. */
#define USP_CAPABILITIES                                                                           \
	((IS_ENABLED(CONFIG_LORA_BASICS_MODEM_CLASS_B) ? RZI_LORAWAN_CAP_CLASS_B : 0U) |           \
	 (IS_ENABLED(CONFIG_LORA_BASICS_MODEM_CLASS_C) ? RZI_LORAWAN_CAP_CLASS_C : 0U) |           \
	 (IS_ENABLED(CONFIG_LORA_BASICS_MODEM_MULTICAST) ? RZI_LORAWAN_CAP_MULTICAST : 0U) |       \
	 (IS_ENABLED(CONFIG_RZI_LORAWAN_FUOTA) ? RZI_LORAWAN_CAP_FUOTA : 0U))

/* usp_zephyr v1.2.1 registers the usp log module in smtc_sw_platform_helper.c. */
LOG_MODULE_DECLARE(usp, CONFIG_USP_LOG_LEVEL);

BUILD_ASSERT(SMTC_MODEM_CHANNEL_MASK_MAX_LENGTH ==
	     sizeof(uint16_t) * RZI_LORAWAN_CHANNEL_MASK_WORDS);

/* --- Backend state -------------------------------------------------------- */

/* The USP lock protects service and session state shared with modem callbacks. */
static bool service_ready;

/* Modem settings applied together at service startup. */
static smtc_modem_region_t region;
static bool join_backoff_bypass;

/* Version queries can precede modem startup, so the cache has its own lock. */
#define USP_PROTOCOL_VERSION_SIZE 40 /* Fits "LoRaWAN 1.0.4 (LBM 255.255.255)" and NUL. */
static char protocol_version[USP_PROTOCOL_VERSION_SIZE];
static bool protocol_version_ready;
static K_MUTEX_DEFINE(protocol_version_lock);

/* --- Region selection and modem configuration ----------------------------- */

static const smtc_modem_region_t regions[] = {
	[RZI_LORAWAN_REGION_EU_868] = SMTC_MODEM_REGION_EU_868,
	[RZI_LORAWAN_REGION_AS_923_GRP1] = SMTC_MODEM_REGION_AS_923_GRP1,
	[RZI_LORAWAN_REGION_US_915] = SMTC_MODEM_REGION_US_915,
	[RZI_LORAWAN_REGION_AU_915] = SMTC_MODEM_REGION_AU_915,
	[RZI_LORAWAN_REGION_CN_470] = SMTC_MODEM_REGION_CN_470,
	[RZI_LORAWAN_REGION_AS_923_GRP2] = SMTC_MODEM_REGION_AS_923_GRP2,
	[RZI_LORAWAN_REGION_AS_923_GRP3] = SMTC_MODEM_REGION_AS_923_GRP3,
	[RZI_LORAWAN_REGION_IN_865] = SMTC_MODEM_REGION_IN_865,
	[RZI_LORAWAN_REGION_KR_920] = SMTC_MODEM_REGION_KR_920,
	[RZI_LORAWAN_REGION_RU_864] = SMTC_MODEM_REGION_RU_864,
	[RZI_LORAWAN_REGION_AS_923_GRP4] = SMTC_MODEM_REGION_AS_923_GRP4,
};

static int map_region(enum rzi_lorawan_region value, smtc_modem_region_t *out)
{
	if ((unsigned int)value >= ARRAY_SIZE(regions)) {
		return -RZI_ERR_INVALID;
	}

	*out = regions[value];
	return 0;
}

/* A region can have an RZI mapping even when this LBM build omits it. */
static int check_region_built(void)
{
	uint8_t built[32];
	uint8_t count = 0;
	int rc = rzi_usp_result(smtc_modem_get_list_region(STACK_ID, built, &count));

	if (rc != 0) {
		return rc;
	}
	for (uint8_t i = 0; i < MIN(count, sizeof(built)); ++i) {
		if (built[i] == region) {
			return 0;
		}
	}
	LOG_ERR("Region %d is not enabled in the LoRa Basics Modem build", region);
	return -RZI_ERR_NOT_SUPPORTED;
}

static int configure_service(void)
{
	int rc;

	rc = check_region_built();
	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_set_region(STACK_ID, region));
	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(
		smtc_modem_set_join_duty_cycle_backoff_bypass(STACK_ID, join_backoff_bypass));
	if (rc != 0) {
		return rc;
	}

	return 0;
}

static int start_service(void)
{
	int rc;

	service_ready = false;
	rzi_lorawan_usp_reset_class();
	rzi_lorawan_usp_reset_traffic();
#ifdef CONFIG_RZI_LORAWAN_FUOTA
	rzi_lorawan_usp_fuota_reset_image();
#endif
	/* Credentials are applied by join(), which always carries the current values. */
	rc = configure_service();
	if (rc == 0) {
		service_ready = true;
	}
	return rc;
}

/* Prejoin validation uses the regional rate mask before a network session exists. */
static int usp_get_region_data_rates(uint16_t *mask)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	*mask = rzi_usp_region_rate_mask(STACK_ID);
	return rzi_lorawan_usp_unlock(0);
}

/* --- Shared USP lock and session helpers ---------------------------------- */

/*
 * Check readiness while holding the same lock as usp_stop(). On success,
 * the caller keeps the lock until rzi_lorawan_usp_unlock(rc). On failure,
 * the caller can return immediately.
 */
int rzi_lorawan_usp_lock(void)
{
	rzi_usp_lock();
	if (!service_ready) {
		rzi_usp_unlock();
		return -RZI_ERR_NOT_READY;
	}
	return 0;
}

int rzi_lorawan_usp_unlock(int rc)
{
	rzi_usp_unlock();
	return rc;
}

/* The caller holds the USP lock while checking the session. */
int rzi_lorawan_usp_require_joined(void)
{
	smtc_modem_status_mask_t status = 0;
	int rc = rzi_usp_result(smtc_modem_get_status(STACK_ID, &status));

	if (rc != 0) {
		return rc;
	}
	return (status & SMTC_MODEM_STATUS_JOINED) != 0U ? 0 : -RZI_ERR_NOT_JOINED;
}

/* --- LoRaWAN service lifecycle -------------------------------------------- */

/* Detach LoRaWAN under the USP lock. The shared modem remains available to P2P. */
static void deactivate_service(void)
{
#ifdef CONFIG_RZI_LORAWAN_FUOTA
	rzi_lorawan_usp_fuota_register(false);
#endif
	rzi_lorawan_usp_set_event_sink(NULL);
	service_ready = false;
}

/*
 * rzi_init() starts the shared modem. Use the platform lock directly here
 * because this call establishes service readiness. Attach the event sink
 * only after the region and join backoff settings have been applied.
 */
static int usp_init(enum rzi_lorawan_region selected_region, bool bypass_join_backoff,
		    rzi_lorawan_event_sink_t sink)
{
	smtc_modem_region_t selected;
	int rc;

	if (map_region(selected_region, &selected) != 0 || sink == NULL) {
		return -RZI_ERR_INVALID;
	}
	if (!rzi_usp_is_ready()) {
		return -RZI_ERR_NOT_READY;
	}
	rzi_usp_lock();
	region = selected;
	join_backoff_bypass = bypass_join_backoff;
	rc = start_service();
	if (rc != 0) {
		return rzi_lorawan_usp_unlock(rc);
	}
	rzi_lorawan_usp_set_event_sink(sink);
#ifdef CONFIG_RZI_LORAWAN_FUOTA
	rzi_lorawan_usp_fuota_register(true);
#endif
	return rzi_lorawan_usp_unlock(0);
}

/* Keep the sink attached until the pending uplink completes and leave succeeds. */
static int usp_stop(void)
{
	int rc = 0;

	rzi_usp_lock();
	if (rzi_lorawan_usp_tx_pending()) {
		rc = -RZI_ERR_BUSY;
	} else if (rzi_lorawan_usp_events_active()) {
		rc = rzi_usp_result(smtc_modem_leave_network(STACK_ID));
		if (rc == 0) {
			deactivate_service();
			rzi_lorawan_usp_reset_class();
		}
	}
	rzi_usp_unlock();
	return rc;
}

/* --- OTAA and ABP activation ---------------------------------------------- */

static int configure_otaa_credentials(const struct rzi_lorawan_join_otaa *otaa)
{
	int rc;

	rc = rzi_usp_result(smtc_modem_set_deveui(STACK_ID, otaa->dev_eui));
	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_set_joineui(STACK_ID, otaa->join_eui));
	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_set_appkey(STACK_ID, otaa->application_key));
	if (rc != 0) {
		return rc;
	}
	return rzi_usp_result(smtc_modem_set_nwkkey(STACK_ID, otaa->network_key));
}

/* usp/0003: LBM ANDs this mask into every default channel mask from the next join on. */
static int configure_channel_mask(const struct rzi_lorawan_join_config *config)
{
	uint8_t mask[SMTC_MODEM_CHANNEL_MASK_MAX_LENGTH];
	smtc_modem_return_code_t result;

	if (region != SMTC_MODEM_REGION_US_915 && region != SMTC_MODEM_REGION_AU_915) {
		return 0;
	}
	if (!config->channel_mask_set) {
		return rzi_usp_result(smtc_modem_set_channel_mask(STACK_ID, NULL, 0));
	}
	for (size_t word = 0; word < ARRAY_SIZE(config->channel_mask); ++word) {
		sys_put_le16(config->channel_mask[word], &mask[word * sizeof(uint16_t)]);
	}
	result = smtc_modem_set_channel_mask(STACK_ID, mask, sizeof(mask));
	return result == SMTC_MODEM_RC_FAIL ? -RZI_ERR_NOT_SUPPORTED : rzi_usp_result(result);
}

static int usp_join(const struct rzi_lorawan_join_config *config)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	if (config->activation == RZI_LORAWAN_ACTIVATION_ABP) {
		rc = configure_channel_mask(config);
		if (rc != 0) {
			return rzi_lorawan_usp_unlock(rc);
		}

		/* LBM takes writable ABP key buffers and emits JOINED locally. */
		struct rzi_lorawan_join_abp abp = config->abp;
		smtc_modem_return_code_t result = smtc_modem_debug_connect_with_abp(
			STACK_ID, abp.dev_addr, abp.network_session_key,
			abp.application_session_key);

		return rzi_lorawan_usp_unlock(rzi_usp_result(result));
	}

	rc = configure_otaa_credentials(&config->otaa);
	if (rc == 0) {
		rc = configure_channel_mask(config);
	}
	if (rc != 0) {
		return rzi_lorawan_usp_unlock(rc);
	}
	/* Leaving an ABP session does not restore OTAA mode. */
	rzi_usp_lbm_select_otaa(STACK_ID);
	return rzi_lorawan_usp_unlock(rzi_usp_result(smtc_modem_join_network(STACK_ID)));
}

/* Leave ends the session but keeps the service configured for another join. */
static int usp_leave(void)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	/* Preserve completion ownership: do not cancel an outstanding TX. */
	if (rzi_lorawan_usp_tx_pending()) {
		return rzi_lorawan_usp_unlock(-RZI_ERR_BUSY);
	}
	rc = rzi_usp_result(smtc_modem_leave_network(STACK_ID));
	if (rc == 0) {
#ifdef CONFIG_RZI_LORAWAN_FUOTA
		rzi_lorawan_usp_fuota_reset_image();
#endif
		rzi_lorawan_usp_reset_class();
	}
	return rzi_lorawan_usp_unlock(rc);
}

static int usp_is_joined(bool *joined)
{
	smtc_modem_status_mask_t status;
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_get_status(STACK_ID, &status));
	if (rc == 0) {
		*joined = (status & SMTC_MODEM_STATUS_JOINED) != 0;
	}
	return rzi_lorawan_usp_unlock(rc);
}

/* --- Uplink submission ---------------------------------------------------- */

static int usp_send(uint8_t port, const uint8_t *data, size_t size,
		    enum rzi_lorawan_message_type type)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	if (rzi_lorawan_usp_tx_pending()) {
		return rzi_lorawan_usp_unlock(-RZI_ERR_BUSY);
	}
	rc = rzi_usp_result(smtc_modem_request_uplink(
		STACK_ID, port, type == RZI_LORAWAN_MSG_CONFIRMED, data, size));
	if (rc == 0) {
		rzi_lorawan_usp_uplink_accepted(type);
	}
	return rzi_lorawan_usp_unlock(rc);
}

static int usp_is_busy(bool *busy)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	*busy = rzi_lorawan_usp_tx_pending();
	return rzi_lorawan_usp_unlock(0);
}

/* --- Protocol version ----------------------------------------------------- */

static int usp_get_protocol_version(const char **version)
{
	smtc_modem_version_t firmware;
	int written;
	int rc = 0;

	k_mutex_lock(&protocol_version_lock, K_FOREVER);
	if (!protocol_version_ready) {
		/* Firmware identity is a build constant and does not need init. */
		rc = rzi_usp_result(smtc_modem_get_modem_version(&firmware));
		if (rc == 0) {
			written = snprintk(
				protocol_version, sizeof(protocol_version),
				"LoRaWAN 1.0.4 (LBM %u.%u.%u)", (unsigned int)firmware.major,
				(unsigned int)firmware.minor, (unsigned int)firmware.patch);
			if (written < 0 || written >= (int)sizeof(protocol_version)) {
				rc = -RZI_ERR_NO_RESOURCE;
			} else {
				protocol_version_ready = true;
			}
		}
	}
	if (rc == 0) {
		*version = protocol_version;
	}
	k_mutex_unlock(&protocol_version_lock);
	return rc;
}

/* --- Backend operation tables --------------------------------------------- */

static const struct rzi_lorawan_prejoin_ops usp_prejoin_ops = {
	.get_region_data_rates = usp_get_region_data_rates,
};

const struct rzi_lorawan_backend_api rzi_lorawan_backend = {
	.prejoin = &usp_prejoin_ops,
	.capabilities = USP_CAPABILITIES,
	.base = {.init = usp_init,
		 .stop = usp_stop,
		 .join = usp_join,
		 .leave = usp_leave,
		 .send = usp_send,
		 .get_downlink = usp_get_downlink,
		 .set_class = usp_set_class,
		 .get_class = usp_get_class,
		 .is_joined = usp_is_joined,
		 .is_busy = usp_is_busy,
		 .get_protocol_version = usp_get_protocol_version},
	.network = &usp_network_ops,
	.session = &usp_session_ops,
#ifdef CONFIG_LORA_BASICS_MODEM_CLASS_B
	.class_b = &usp_class_b_ops,
#endif
	.mac = &usp_mac_ops,
#ifdef CONFIG_LORA_BASICS_MODEM_MULTICAST
	.multicast = &usp_multicast_ops,
#endif
#ifdef CONFIG_LORA_BASICS_MODEM_CERTIFICATION
	.certification = &usp_cert_ops,
#endif
#ifdef CONFIG_RZI_LORAWAN_FUOTA
	.fuota = &usp_fuota_ops,
#endif
};
