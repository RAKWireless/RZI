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

#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>
#include <lora_basics_modem_version.h>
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

BUILD_ASSERT(SMTC_MODEM_CHANNEL_MASK_MAX_LENGTH ==
	     sizeof(uint16_t) * RZI_LORAWAN_CHANNEL_MASK_WORDS);

/* --- Backend state -------------------------------------------------------- */

/* The USP lock protects service and session state shared with modem callbacks. */
static bool lorawan_backend_ready;

/* Selected region determines the channel mask used at join. */
static smtc_modem_region_t modem_region;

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

/* Both startup and later region changes use the same validation and commit. */
static int apply_region(smtc_modem_region_t selected)
{
	smtc_modem_return_code_t rc = smtc_modem_set_region(STACK_ID, selected);

	/* map_region() already validated the ID. LBM rejects regions omitted at build time. */
	if (rc == SMTC_MODEM_RC_INVALID) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	if (rc == SMTC_MODEM_RC_OK) {
		modem_region = selected;
	}
	return rzi_usp_result(rc);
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
 * Check readiness while holding the engine lock. On success,
 * the caller keeps the lock until rzi_lorawan_usp_unlock(rc). On failure,
 * the caller can return immediately.
 */
int rzi_lorawan_usp_lock(void)
{
	rzi_usp_lock();
	if (!lorawan_backend_ready) {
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

static int usp_get_region(enum rzi_lorawan_region *region)
{
	smtc_modem_region_t actual;
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = rzi_lorawan_usp_unlock(rzi_usp_result(smtc_modem_get_region(STACK_ID, &actual)));
	if (rc != 0) {
		return rc;
	}
	for (size_t i = 0; i < ARRAY_SIZE(regions); i++) {
		if (regions[i] == actual) {
			*region = (enum rzi_lorawan_region)i;
			return 0;
		}
	}
	return -RZI_ERR_NOT_SUPPORTED;
}

static int usp_get_dev_eui(uint8_t eui[8])
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	return rzi_lorawan_usp_unlock(rzi_usp_result(smtc_modem_get_deveui(STACK_ID, eui)));
}

static int usp_get_join_eui(uint8_t eui[8])
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	return rzi_lorawan_usp_unlock(rzi_usp_result(smtc_modem_get_joineui(STACK_ID, eui)));
}

static int usp_set_region(enum rzi_lorawan_region value)
{
	smtc_modem_region_t selected;
	int rc = map_region(value, &selected);

	if (rc != 0) {
		return rc;
	}
	rc = rzi_lorawan_usp_lock();
	if (rc != 0) {
		return rc;
	}
#ifdef CONFIG_RZI_LORA_BACKEND_USP
	if (rzi_lora_usp_test_active()) {
		return rzi_lorawan_usp_unlock(-RZI_ERR_BUSY);
	}
#endif
	rc = apply_region(selected);
	if (rc == 0) {
		rzi_lorawan_usp_reset_class();
	}
	return rzi_lorawan_usp_unlock(rc);
}

/*
 * rzi_init() starts the shared modem. Use the platform lock directly here
 * because this call establishes backend readiness. Attach the event sink
 * only after the region and join backoff settings have been applied.
 */
static int usp_init(enum rzi_lorawan_region selected_region, rzi_lorawan_event_sink_t sink)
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
	rc = apply_region(selected);
	if (rc == 0) {
		rc = rzi_usp_result(smtc_modem_set_join_duty_cycle_backoff_bypass(STACK_ID, false));
	}
	if (rc != 0) {
		return rzi_lorawan_usp_unlock(rc);
	}
	rzi_lorawan_usp_reset_class();
	rzi_lorawan_usp_reset_traffic();
	lorawan_backend_ready = true;
	rzi_lorawan_usp_set_event_sink(sink);
#ifdef CONFIG_RZI_LORAWAN_FUOTA
	rzi_lorawan_usp_fuota_reset_image();
	rzi_lorawan_usp_fuota_register(true);
#endif
	return rzi_lorawan_usp_unlock(0);
}

/* --- OTAA and ABP activation ---------------------------------------------- */

static int configure_otaa_credentials(const struct rzi_lorawan_join_otaa *otaa, uint8_t fields)
{
	int rc = 0;

	if (fields & RZI_OTAA_DEV_EUI) {
		rc = rzi_usp_result(smtc_modem_set_deveui(STACK_ID, otaa->dev_eui));
	}
	if (rc == 0 && (fields & RZI_OTAA_JOIN_EUI)) {
		rc = rzi_usp_result(smtc_modem_set_joineui(STACK_ID, otaa->join_eui));
	}
	if (rc == 0 && (fields & RZI_OTAA_APPLICATION_KEY)) {
		rc = rzi_usp_result(smtc_modem_set_appkey(STACK_ID, otaa->application_key));
	}
	if (rc == 0 && (fields & RZI_OTAA_NETWORK_KEY)) {
		rc = rzi_usp_result(smtc_modem_set_nwkkey(STACK_ID, otaa->network_key));
	}
	return rc;
}

/* usp/0003: LBM ANDs this mask into every default channel mask from the next join on. */
static int configure_channel_mask(const struct rzi_lorawan_join_config *config)
{
	uint8_t mask[SMTC_MODEM_CHANNEL_MASK_MAX_LENGTH];
	smtc_modem_return_code_t result;

	if (modem_region != SMTC_MODEM_REGION_US_915 && modem_region != SMTC_MODEM_REGION_AU_915) {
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

static int usp_set_otaa_credentials(const struct rzi_lorawan_join_otaa *otaa, uint8_t fields)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	return rzi_lorawan_usp_unlock(configure_otaa_credentials(otaa, fields));
}

static int usp_clear_credentials(void)
{
	static const struct rzi_lorawan_join_otaa empty;
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = configure_otaa_credentials(&empty, RZI_OTAA_ALL);
	if (rc == 0 && !rzi_usp_lbm_clear_session(STACK_ID)) {
		rc = -RZI_ERR_IO;
	}
	return rzi_lorawan_usp_unlock(rc);
}

static int usp_join(const struct rzi_lorawan_join_config *config)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
#ifdef CONFIG_RZI_LORA_BACKEND_USP
	if (rzi_lora_usp_test_active()) {
		return rzi_lorawan_usp_unlock(-RZI_ERR_BUSY);
	}
#endif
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

	rc = configure_channel_mask(config);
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
	/* Keep the check and cancellation in the same engine critical section. */
	if (rzi_lorawan_usp_tx_pending() || rzi_usp_lbm_join_running(STACK_ID)) {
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

static int usp_send_tracked(uint8_t port, const uint8_t *data, size_t size,
			    enum rzi_lorawan_message_type type, uint32_t id)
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
		rzi_lorawan_usp_uplink_accepted(type, id);
	}
	return rzi_lorawan_usp_unlock(rc);
}

static int usp_send(uint8_t port, const uint8_t *data, size_t size,
		    enum rzi_lorawan_message_type type)
{
	return usp_send_tracked(port, data, size, type, 0U);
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

#define USP_PROTOCOL_VERSION(major, minor, patch)                                                  \
	"LoRaWAN 1.0.4 (LBM " STRINGIFY(major) "." STRINGIFY(minor) "." STRINGIFY(patch) ")"

static int usp_get_protocol_version(const char **version)
{
	*version = USP_PROTOCOL_VERSION(LORA_BASICS_MODEM_FW_VERSION_MAJOR,
					LORA_BASICS_MODEM_FW_VERSION_MINOR,
					LORA_BASICS_MODEM_FW_VERSION_PATCH);
	return 0;
}

/* --- Backend operation tables --------------------------------------------- */

static const struct rzi_lorawan_credentials_ops usp_credentials_ops = {
	.get_dev_eui = usp_get_dev_eui,
	.get_join_eui = usp_get_join_eui,
	.set_otaa_credentials = usp_set_otaa_credentials,
	.clear_credentials = usp_clear_credentials,
};

static const struct rzi_lorawan_prejoin_ops usp_prejoin_ops = {
	.get_region_data_rates = usp_get_region_data_rates,
};

const struct rzi_lorawan_backend_api rzi_lorawan_backend = {
	.capabilities = USP_CAPABILITIES,
	.base = {.init = usp_init,
		 .set_region = usp_set_region,
		 .get_region = usp_get_region,
		 .join = usp_join,
		 .leave = usp_leave,
		 .send = usp_send,
		 .send_tracked = usp_send_tracked,
		 .get_downlink = usp_get_downlink,
		 .set_class = usp_set_class,
		 .get_class = usp_get_class,
		 .is_joined = usp_is_joined,
		 .is_busy = usp_is_busy,
		 .get_protocol_version = usp_get_protocol_version},

	.credentials = &usp_credentials_ops,
	.prejoin = &usp_prejoin_ops,

	.network = &usp_network_ops,
	.session = &usp_session_ops,
	.mac = &usp_mac_ops,

#ifdef CONFIG_LORA_BASICS_MODEM_CLASS_B
	.class_b = &usp_class_b_ops,
#endif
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
