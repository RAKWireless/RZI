/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Stored LoRaWAN credentials and join policy.
 */

#include <stdint.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "../backend/lorawan_backend.h"
#include "../lorawan_priv.h"
#include "../lorawan_settings.h"

/** RUI3 NJM wire value: ABP is 0 and OTAA is 1. */
#define NJM_WIRE_ABP  0U
#define NJM_WIRE_OTAA 1U

struct credential_store {
	uint8_t dev_eui[8];
	bool dev_eui_set;
	uint8_t app_eui[8];
	bool app_eui_set;
	uint8_t app_key[16];
	bool app_key_set;
	uint8_t gen_app_key[16];
	bool gen_app_key_set;
	uint32_t dev_addr;
	bool dev_addr_set;
	uint8_t nwk_skey[16];
	bool nwk_skey_set;
	uint8_t app_skey[16];
	bool app_skey_set;
	enum rzi_lorawan_activation njm;
	uint16_t channel_mask[RZI_LORAWAN_CHANNEL_MASK_WORDS];
	bool channel_mask_set;
	bool join_active;
	bool loaded;
};

static struct credential_store credentials;
/* Guarded by lorawan_credentials_lock. Only a successful repair of each
 * affected backend slot can unblock OTAA after a failed rollback.
 */
static uint8_t otaa_unsynced;
static bool otaa_cleared;
static bool backend_attached;

K_MUTEX_DEFINE(lorawan_credentials_lock);

/* A backend may omit the table or individual readers. */
#define CREDENTIAL_OP(member)                                                                      \
	(rzi_lorawan_backend.credentials != NULL ? rzi_lorawan_backend.credentials->member : NULL)

static int persist(const char *key, const void *value, size_t len)
{
	return rzi_lorawan_setting_write(key, value, len);
}

static bool channel_mask_valid(const uint16_t *mask)
{
	bool any = false;

	for (uint32_t channel = 0; channel < RZI_LORAWAN_CHANNEL_MASK_WORDS * 16U; ++channel) {
		bool enabled = (mask[channel / 16U] & BIT(channel % 16U)) != 0U;

		if (enabled && channel >= RZI_LORAWAN_FIXED_PLAN_CHANNELS) {
			return false;
		}
		any = any || enabled;
	}
	return any;
}

static int load_bytes(const char *key, void *dst, size_t len, bool *valid)
{
	return rzi_lorawan_setting_read(key, dst, len, valid);
}

static int ensure_loaded_locked(void)
{
	struct credential_store candidate = {0};
	uint8_t mode;
	bool found;
	int rc;

	if (credentials.loaded) {
		return 0;
	}
	/* Do not expose a partially loaded configuration if a later read fails. */
	rc = load_bytes("deveui", candidate.dev_eui, sizeof(candidate.dev_eui),
			&candidate.dev_eui_set);
	if (rc == 0) {
		rc = load_bytes("joineui", candidate.app_eui, sizeof(candidate.app_eui),
				&candidate.app_eui_set);
	}
	if (rc == 0) {
		rc = load_bytes("appkey", candidate.app_key, sizeof(candidate.app_key),
				&candidate.app_key_set);
	}
	if (rc == 0) {
		rc = load_bytes("genappkey", candidate.gen_app_key, sizeof(candidate.gen_app_key),
				&candidate.gen_app_key_set);
	}
	if (rc == 0) {
		rc = load_bytes("devaddr", &candidate.dev_addr, sizeof(candidate.dev_addr),
				&candidate.dev_addr_set);
	}
	if (rc == 0) {
		rc = load_bytes("nwkskey", candidate.nwk_skey, sizeof(candidate.nwk_skey),
				&candidate.nwk_skey_set);
	}
	if (rc == 0) {
		rc = load_bytes("appskey", candidate.app_skey, sizeof(candidate.app_skey),
				&candidate.app_skey_set);
	}
	if (rc == 0) {
		rc = load_bytes("njm", &mode, sizeof(mode), &found);
	}
	if (rc == 0) {
		candidate.njm = mode == NJM_WIRE_ABP ? RZI_LORAWAN_ACTIVATION_ABP
						     : RZI_LORAWAN_ACTIVATION_OTAA;
		rc = load_bytes("chmask", candidate.channel_mask, sizeof(candidate.channel_mask),
				&candidate.channel_mask_set);
		if (rc == 0 && candidate.channel_mask_set &&
		    !channel_mask_valid(candidate.channel_mask)) {
			candidate.channel_mask_set = false;
		}
	}
	if (rc == 0) {
		candidate.loaded = true;
		candidate.join_active = credentials.join_active;
		credentials = candidate;
	}
	return rc;
}

static int apply_otaa_locked(uint8_t fields)
{
	struct rzi_lorawan_join_otaa otaa;

	memcpy(otaa.dev_eui, credentials.dev_eui, sizeof(otaa.dev_eui));
	memcpy(otaa.join_eui, credentials.app_eui, sizeof(otaa.join_eui));
	memcpy(otaa.network_key, credentials.app_key, sizeof(otaa.network_key));
	memcpy(otaa.application_key,
	       credentials.gen_app_key_set ? credentials.gen_app_key : credentials.app_key,
	       sizeof(otaa.application_key));
	return CREDENTIAL_OP(set_otaa_credentials)(&otaa, fields);
}

int rzi_lorawan_credentials_restore(void)
{
	int rc;

	k_mutex_lock(&lorawan_credentials_lock, K_FOREVER);
	backend_attached = true;
	rc = ensure_loaded_locked();
	if (rc == 0 && CREDENTIAL_OP(set_otaa_credentials) != NULL) {
		rc = apply_otaa_locked(RZI_OTAA_ALL);
	}
	otaa_unsynced = rc == 0 ? 0 : RZI_OTAA_ALL;
	otaa_cleared = false;
	k_mutex_unlock(&lorawan_credentials_lock);
	return rc;
}

/* Stage one field under the lock so the AppKey fallback is identical on
 * startup, update and rollback. No reader can observe the staged value.
 */
static int set_otaa_credential(uint8_t fields, uint8_t *dst, bool *valid, const char *key,
			       const uint8_t *src, size_t len, size_t expected)
{
	uint8_t previous[sizeof(credentials.app_key)];
	bool was_set;
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (src == NULL || len != expected || expected > sizeof(previous)) {
		return -RZI_ERR_INVALID;
	}
	rc = rzi_lorawan_check_ready();
	if (rc != 0) {
		return rc;
	}
	if (CREDENTIAL_OP(set_otaa_credentials) == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}

	k_mutex_lock(&lorawan_credentials_lock, K_FOREVER);
	if (credentials.join_active || rzi_lorawan_owns_session()) {
		rc = -RZI_ERR_BUSY;
		goto out;
	}
	rc = ensure_loaded_locked();
	if (rc != 0) {
		goto out;
	}
	/* In 1.0.4 AppKey supplies both slots until a GenAppKey is configured. */
	if (fields == RZI_OTAA_NETWORK_KEY && !credentials.gen_app_key_set) {
		fields |= RZI_OTAA_APPLICATION_KEY;
	}
	if ((otaa_unsynced & fields) == 0 && *valid && memcmp(dst, src, len) == 0) {
		goto out;
	}

	was_set = *valid;
	memcpy(previous, dst, len);
	memcpy(dst, src, len);
	*valid = true;
	rc = apply_otaa_locked(fields);
	if (rc == 0) {
		rc = persist(key, dst, len);
	}
	if (rc == 0) {
		otaa_unsynced &= ~fields;
		otaa_cleared = false;
	} else {
		/* The backend can fail partway through installing the two keys. */
		memcpy(dst, previous, len);
		*valid = was_set;
		if (apply_otaa_locked(fields) != 0) {
			otaa_unsynced |= fields;
			rc = -RZI_ERR_IO;
		}
	}
out:
	k_mutex_unlock(&lorawan_credentials_lock);
	return rc;
}

static int set_bytes(uint8_t *dst, bool *valid, const char *key, const uint8_t *src, size_t len,
		     size_t expected)
{
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (src == NULL || len != expected) {
		return -RZI_ERR_INVALID;
	}

	k_mutex_lock(&lorawan_credentials_lock, K_FOREVER);
	rc = ensure_loaded_locked();
	if (rc == 0 && credentials.join_active) {
		rc = -RZI_ERR_BUSY;
	}
	if (rc == 0) {
		rc = persist(key, src, expected);
		if (rc == 0) {
			memcpy(dst, src, expected);
			*valid = true;
		}
	}
	k_mutex_unlock(&lorawan_credentials_lock);
	return rc;
}

static int session_joined(bool *joined)
{
	*joined = false;
	if (rzi_lorawan_check_ready() != 0) {
		return 0;
	}
	return rzi_lorawan_backend.base.is_joined(joined);
}

static const struct rzi_lorawan_session_ops *session_ops(void)
{
	return rzi_lorawan_backend.session;
}

static int read_otaa_dev_addr(uint32_t *dev_addr)
{
	const struct rzi_lorawan_session_ops *ops;
	bool joined = false;
	int rc = session_joined(&joined);

	if (rc != 0) {
		return rc;
	}
	if (!joined) {
		*dev_addr = 0U;
		return 0;
	}
	ops = session_ops();
	if (ops == NULL || ops->get_dev_addr == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	return ops->get_dev_addr(dev_addr);
}

static int read_otaa_key(int (*read)(uint8_t *key), uint8_t *key, size_t len)
{
	bool joined = false;
	int rc = session_joined(&joined);

	if (rc != 0) {
		return rc;
	}
	if (!joined) {
		memset(key, 0, len);
		return 0;
	}
	if (read == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	return read(key);
}

static int get_bytes(const uint8_t *src, const bool *valid, uint8_t *dst, size_t len,
		     size_t expected, int (*read_eui)(uint8_t *))
{
	uint8_t live[sizeof(credentials.dev_eui)];
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (dst == NULL || len != expected || (read_eui != NULL && len != sizeof(live))) {
		return -RZI_ERR_INVALID;
	}

	k_mutex_lock(&lorawan_credentials_lock, K_FOREVER);
	rc = ensure_loaded_locked();
	if (rc == 0 && !*valid) {
		rc = -RZI_ERR_NO_DATA;
	}
	if (rc == 0 && read_eui != NULL && rzi_lorawan_check_ready() == 0) {
		rc = otaa_unsynced == 0 ? read_eui(live) : -RZI_ERR_NOT_READY;
		src = live;
	}
	if (rc == 0) {
		memcpy(dst, src, expected);
	}
	k_mutex_unlock(&lorawan_credentials_lock);
	return rc;
}

static uint8_t njm_wire(enum rzi_lorawan_activation mode)
{
	return mode == RZI_LORAWAN_ACTIVATION_ABP ? NJM_WIRE_ABP : NJM_WIRE_OTAA;
}

static bool activation_supported(enum rzi_lorawan_activation mode)
{
	return mode == RZI_LORAWAN_ACTIVATION_OTAA || mode == RZI_LORAWAN_ACTIVATION_ABP;
}

int rzi_lorawan_get_dev_eui(uint8_t *eui, size_t len)
{
	return get_bytes(credentials.dev_eui, &credentials.dev_eui_set, eui, len,
			 sizeof(credentials.dev_eui), CREDENTIAL_OP(get_dev_eui));
}

int rzi_lorawan_set_dev_eui(const uint8_t *eui, size_t len)
{
	return set_otaa_credential(RZI_OTAA_DEV_EUI, credentials.dev_eui, &credentials.dev_eui_set,
				   "deveui", eui, len, sizeof(credentials.dev_eui));
}

int rzi_lorawan_get_app_eui(uint8_t *eui, size_t len)
{
	return get_bytes(credentials.app_eui, &credentials.app_eui_set, eui, len,
			 sizeof(credentials.app_eui), CREDENTIAL_OP(get_join_eui));
}

int rzi_lorawan_set_app_eui(const uint8_t *eui, size_t len)
{
	return set_otaa_credential(RZI_OTAA_JOIN_EUI, credentials.app_eui, &credentials.app_eui_set,
				   "joineui", eui, len, sizeof(credentials.app_eui));
}

int rzi_lorawan_get_app_key(uint8_t *key, size_t len)
{
	return get_bytes(credentials.app_key, &credentials.app_key_set, key, len,
			 sizeof(credentials.app_key), NULL);
}

int rzi_lorawan_set_app_key(const uint8_t *key, size_t len)
{
	return set_otaa_credential(RZI_OTAA_NETWORK_KEY, credentials.app_key,
				   &credentials.app_key_set, "appkey", key, len,
				   sizeof(credentials.app_key));
}

int rzi_lorawan_get_nwk_key(uint8_t *key, size_t len)
{
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (key == NULL || len != 16U) {
		return -RZI_ERR_INVALID;
	}
	return -RZI_ERR_NOT_SUPPORTED;
}

int rzi_lorawan_set_nwk_key(const uint8_t *key, size_t len)
{
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (key == NULL || len != 16U) {
		return -RZI_ERR_INVALID;
	}
	rc = rzi_lorawan_check_ready();
	if (rc != 0) {
		return rc;
	}
	return -RZI_ERR_NOT_SUPPORTED;
}

int rzi_lorawan_get_gen_app_key(uint8_t *key, size_t len)
{
	return get_bytes(credentials.gen_app_key, &credentials.gen_app_key_set, key, len,
			 sizeof(credentials.gen_app_key), NULL);
}

int rzi_lorawan_set_gen_app_key(const uint8_t *key, size_t len)
{
	return set_otaa_credential(RZI_OTAA_APPLICATION_KEY, credentials.gen_app_key,
				   &credentials.gen_app_key_set, "genappkey", key, len,
				   sizeof(credentials.gen_app_key));
}

int rzi_lorawan_get_dev_addr(uint32_t *dev_addr)
{
	enum rzi_lorawan_activation mode;
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (dev_addr == NULL) {
		return -RZI_ERR_INVALID;
	}

	k_mutex_lock(&lorawan_credentials_lock, K_FOREVER);
	rc = ensure_loaded_locked();
	mode = credentials.njm;
	if (rc == 0 && mode == RZI_LORAWAN_ACTIVATION_ABP) {
		if (!credentials.dev_addr_set) {
			rc = -RZI_ERR_NO_DATA;
		} else {
			*dev_addr = credentials.dev_addr;
		}
	}
	k_mutex_unlock(&lorawan_credentials_lock);
	if (rc != 0 || mode == RZI_LORAWAN_ACTIVATION_ABP) {
		return rc;
	}
	return read_otaa_dev_addr(dev_addr);
}

int rzi_lorawan_set_dev_addr(uint32_t dev_addr)
{
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}

	k_mutex_lock(&lorawan_credentials_lock, K_FOREVER);
	rc = ensure_loaded_locked();
	if (rc == 0 && credentials.join_active) {
		rc = -RZI_ERR_BUSY;
	}
	if (rc == 0) {
		rc = persist("devaddr", &dev_addr, sizeof(dev_addr));
		if (rc == 0) {
			credentials.dev_addr = dev_addr;
			credentials.dev_addr_set = true;
		}
	}
	k_mutex_unlock(&lorawan_credentials_lock);
	return rc;
}

int rzi_lorawan_get_nwk_skey(uint8_t *key, size_t len)
{
	const struct rzi_lorawan_session_ops *ops;
	enum rzi_lorawan_activation mode;
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (key == NULL || len != sizeof(credentials.nwk_skey)) {
		return -RZI_ERR_INVALID;
	}

	k_mutex_lock(&lorawan_credentials_lock, K_FOREVER);
	rc = ensure_loaded_locked();
	mode = credentials.njm;
	if (rc == 0 && mode == RZI_LORAWAN_ACTIVATION_ABP) {
		if (!credentials.nwk_skey_set) {
			rc = -RZI_ERR_NO_DATA;
		} else {
			memcpy(key, credentials.nwk_skey, sizeof(credentials.nwk_skey));
		}
	}
	k_mutex_unlock(&lorawan_credentials_lock);
	if (rc != 0 || mode == RZI_LORAWAN_ACTIVATION_ABP) {
		return rc;
	}
	ops = session_ops();
	return read_otaa_key(ops != NULL ? ops->get_nwk_skey : NULL, key, len);
}

int rzi_lorawan_set_nwk_skey(const uint8_t *key, size_t len)
{
	return set_bytes(credentials.nwk_skey, &credentials.nwk_skey_set, "nwkskey", key, len,
			 sizeof(credentials.nwk_skey));
}

int rzi_lorawan_get_app_skey(uint8_t *key, size_t len)
{
	const struct rzi_lorawan_session_ops *ops;
	enum rzi_lorawan_activation mode;
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (key == NULL || len != sizeof(credentials.app_skey)) {
		return -RZI_ERR_INVALID;
	}

	k_mutex_lock(&lorawan_credentials_lock, K_FOREVER);
	rc = ensure_loaded_locked();
	mode = credentials.njm;
	if (rc == 0 && mode == RZI_LORAWAN_ACTIVATION_ABP) {
		if (!credentials.app_skey_set) {
			rc = -RZI_ERR_NO_DATA;
		} else {
			memcpy(key, credentials.app_skey, sizeof(credentials.app_skey));
		}
	}
	k_mutex_unlock(&lorawan_credentials_lock);
	if (rc != 0 || mode == RZI_LORAWAN_ACTIVATION_ABP) {
		return rc;
	}
	ops = session_ops();
	return read_otaa_key(ops != NULL ? ops->get_app_skey : NULL, key, len);
}

int rzi_lorawan_set_app_skey(const uint8_t *key, size_t len)
{
	return set_bytes(credentials.app_skey, &credentials.app_skey_set, "appskey", key, len,
			 sizeof(credentials.app_skey));
}

int rzi_lorawan_get_activation(enum rzi_lorawan_activation *mode)
{
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (mode == NULL) {
		return -RZI_ERR_INVALID;
	}

	k_mutex_lock(&lorawan_credentials_lock, K_FOREVER);
	rc = ensure_loaded_locked();
	if (rc == 0) {
		*mode = credentials.njm;
	}
	k_mutex_unlock(&lorawan_credentials_lock);
	return rc;
}

int rzi_lorawan_set_activation(enum rzi_lorawan_activation mode)
{
	uint8_t wire;
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (!activation_supported(mode)) {
		return -RZI_ERR_INVALID;
	}

	k_mutex_lock(&lorawan_credentials_lock, K_FOREVER);
	rc = ensure_loaded_locked();
	if (rc == 0 && credentials.join_active) {
		rc = -RZI_ERR_BUSY;
	}
	if (rc == 0) {
		wire = njm_wire(mode);
		rc = persist("njm", &wire, sizeof(wire));
		if (rc == 0) {
			credentials.njm = mode;
		}
	}
	k_mutex_unlock(&lorawan_credentials_lock);
	return rc;
}

int rzi_lorawan_credentials_get_channel_mask(uint16_t *mask, bool *set)
{
	int rc;

	k_mutex_lock(&lorawan_credentials_lock, K_FOREVER);
	rc = ensure_loaded_locked();
	if (rc == 0) {
		*set = credentials.channel_mask_set;
		memcpy(mask, credentials.channel_mask, sizeof(credentials.channel_mask));
	}
	k_mutex_unlock(&lorawan_credentials_lock);
	return rc;
}

int rzi_lorawan_credentials_set_channel_mask(const uint16_t *mask)
{
	int rc;

	if (mask != NULL && !channel_mask_valid(mask)) {
		return -RZI_ERR_INVALID;
	}

	k_mutex_lock(&lorawan_credentials_lock, K_FOREVER);
	rc = ensure_loaded_locked();
	if (rc == 0 && credentials.join_active) {
		rc = -RZI_ERR_BUSY;
	}
	if (rc == 0) {
		uint16_t candidate[RZI_LORAWAN_CHANNEL_MASK_WORDS] = {0};

		if (mask != NULL) {
			memcpy(candidate, mask, sizeof(candidate));
		}
		/* Store an explicit default, so old rzi/chmask can never reappear. */
		rc = persist("chmask", candidate, sizeof(candidate));
		if (rc == 0) {
			memcpy(credentials.channel_mask, candidate, sizeof(candidate));
			credentials.channel_mask_set = mask != NULL;
		}
	}
	k_mutex_unlock(&lorawan_credentials_lock);
	return rc;
}

int rzi_lorawan_credentials_build_config(enum rzi_lorawan_region region,
					 struct rzi_lorawan_join_config *config)
{
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (config == NULL) {
		return -RZI_ERR_INVALID;
	}

	k_mutex_lock(&lorawan_credentials_lock, K_FOREVER);
	rc = ensure_loaded_locked();
	if (rc == 0) {
		memset(config, 0, sizeof(*config));
		config->activation = credentials.njm;
		if (credentials.channel_mask_set && rzi_lorawan_region_has_fixed_plan(region)) {
			config->channel_mask_set = true;
			memcpy(config->channel_mask, credentials.channel_mask,
			       sizeof(config->channel_mask));
		}
		if (credentials.njm == RZI_LORAWAN_ACTIVATION_ABP) {
			config->abp.dev_addr = credentials.dev_addr;
			memcpy(config->abp.network_session_key, credentials.nwk_skey,
			       sizeof(config->abp.network_session_key));
			memcpy(config->abp.application_session_key, credentials.app_skey,
			       sizeof(config->abp.application_session_key));
		} else if (otaa_cleared || otaa_unsynced != 0) {
			rc = -RZI_ERR_NOT_READY;
		}
	}
	k_mutex_unlock(&lorawan_credentials_lock);
	return rc;
}

void rzi_lorawan_credentials_set_join_active(bool active)
{
	k_mutex_lock(&lorawan_credentials_lock, K_FOREVER);
	credentials.join_active = active;
	k_mutex_unlock(&lorawan_credentials_lock);
}

int rzi_lorawan_credentials_clear_settings(void)
{
	int rc;

	k_mutex_lock(&lorawan_credentials_lock, K_FOREVER);
	if (credentials.join_active || rzi_lorawan_owns_session()) {
		rc = -RZI_ERR_BUSY;
		goto out;
	}
	if (backend_attached || rzi_lorawan_check_ready() == 0) {
		/* A failed clear can leave partial keys. Check rollback support first. */
		if (CREDENTIAL_OP(clear_credentials) == NULL ||
		    CREDENTIAL_OP(set_otaa_credentials) == NULL) {
			rc = -RZI_ERR_NOT_SUPPORTED;
			goto out;
		}
		rc = CREDENTIAL_OP(clear_credentials)();
		if (rc != 0) {
			/* An interrupted backend update may have cleared only one key. */
			if (credentials.loaded) {
				if (apply_otaa_locked(RZI_OTAA_ALL) != 0) {
					otaa_unsynced = RZI_OTAA_ALL;
					rc = -RZI_ERR_IO;
				}
			}
			goto out;
		}
	}

	/* Drop the snapshot even on error. Settings blocks access until a retry succeeds. */
	otaa_unsynced = 0;
	otaa_cleared = true;
	rc = rzi_lorawan_settings_clear();
	memset(&credentials, 0, sizeof(credentials));
out:
	k_mutex_unlock(&lorawan_credentials_lock);
	return rc;
}
