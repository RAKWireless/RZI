/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Central LoRaWAN settings schema, defaults and cache.
 */
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <rzi/lorawan/lorawan.h>
#if defined(CONFIG_RZI_STORAGE)
#include <rzi/storage/storage.h>
#endif
#include "lorawan_settings.h"

#define SETTING_MAX_SIZE 16U

BUILD_ASSERT(RZI_LORAWAN_CHANNEL_MASK_WORDS * sizeof(uint16_t) <= SETTING_MAX_SIZE);

enum value_kind {
	BYTES,
	BOOLEAN,
	RETRIES,
	SCAN_TIME,
	CSMA_PARAMETERS,
	REGION,
	ACTIVATION,
	NET_ID,
	CHANNEL_MASK,
};

struct setting {
	const char *key;
	uint8_t size;
	enum value_kind kind;
	uint8_t default_first;
	bool loaded;
	bool present;
	uint8_t value[SETTING_MAX_SIZE];
};

/* This is also the factory-reset manifest. */
#define ENTRY(name, bytes, type, first)                                                            \
	{.key = name, .size = bytes, .kind = type, .default_first = first}
static struct setting settings[] = {
	ENTRY("deveui", 8, BYTES, 0),
	ENTRY("joineui", 8, BYTES, 0),
	ENTRY("appkey", 16, BYTES, 0),
	ENTRY("genappkey", 16, BYTES, 0),
	ENTRY("devaddr", 4, BYTES, 0),
	ENTRY("nwkskey", 16, BYTES, 0),
	ENTRY("appskey", 16, BYTES, 0),
	ENTRY("njm", 1, ACTIVATION, 1),
	ENTRY("chmask", RZI_LORAWAN_CHANNEL_MASK_WORDS * 2U, CHANNEL_MASK, 0),
	ENTRY("region", 1, REGION, RZI_LORAWAN_REGION_EU_868),
	ENTRY("pnm", 1, BOOLEAN, 1),
	ENTRY("lbt", 1, BOOLEAN, 0),
	ENTRY("lbtrssi", 2, BYTES, 0),
	ENTRY("lbtscan", 4, SCAN_TIME, 0),
	ENTRY("csma", 1, BOOLEAN, 0),
	ENTRY("csmap", 3, CSMA_PARAMETERS, 0),
	ENTRY("cfm", 1, BOOLEAN, 0),
	ENTRY("rety", 1, RETRIES, 0),
	ENTRY("netid", 4, NET_ID, 0),
};
#undef ENTRY

K_MUTEX_DEFINE(lorawan_settings_lock);

static void invalidate_cache_locked(void)
{
	for (size_t i = 0; i < ARRAY_SIZE(settings); ++i) {
		memset(settings[i].value, 0, sizeof(settings[i].value));
		settings[i].loaded = false;
		settings[i].present = false;
	}
}

#if defined(CONFIG_RZI_STORAGE)
/* Keep the marker outside the manifest. It must be the last key deleted. */
#define CLEAR_KEY "clearing"

static enum {
	SETTINGS_UNCHECKED,
	SETTINGS_READY,
	SETTINGS_CLEAR_FAILED,
} settings_state;

static int finish_clear_locked(void)
{
	int rc = 0;

	for (size_t i = 0; i < ARRAY_SIZE(settings); ++i) {
		int one = rzi_storage_delete("lorawan", settings[i].key);

		if (one != 0 && one != -RZI_ERR_NOT_FOUND && rc == 0) {
			rc = one;
		}
	}
	invalidate_cache_locked();
	return rc != 0 ? rc : rzi_storage_delete("lorawan", CLEAR_KEY);
}
#endif

/* Both getters and setters can run before rzi_init(). Retry interrupted boot
 * recovery on the next access, but require an explicit retry after a failed
 * clear in this boot (the modem has already been cleared).
 */
static int ensure_ready_locked(void)
{
#if defined(CONFIG_RZI_STORAGE)
	uint8_t marker;
	int rc;

	if (settings_state == SETTINGS_READY) {
		return 0;
	}
	if (settings_state == SETTINGS_CLEAR_FAILED) {
		return -RZI_ERR_NOT_READY;
	}
	rc = rzi_storage_read("lorawan", CLEAR_KEY, &marker, sizeof(marker));
	if (rc == 0) {
		if (marker != 1U) {
			return -RZI_ERR_BAD_MESSAGE;
		}
		rc = finish_clear_locked();
		if (rc != 0) {
			return rc;
		}
	} else if (rc != -RZI_ERR_NOT_FOUND) {
		return rc;
	}
	settings_state = SETTINGS_READY;
#endif
	return 0;
}

static struct setting *find_setting(const char *key)
{
	for (size_t i = 0; i < ARRAY_SIZE(settings); ++i) {
		if (strcmp(settings[i].key, key) == 0) {
			return &settings[i];
		}
	}
	return NULL;
}

static bool valid_value(const struct setting *setting, const uint8_t *value)
{
	switch (setting->kind) {
	case BOOLEAN:
	case ACTIVATION:
		return value[0] <= 1U;
	case RETRIES:
		return value[0] <= 7U;
	case REGION:
		return value[0] <= RZI_LORAWAN_REGION_RU_864;
	case CSMA_PARAMETERS:
		return value[1] <= 1U && rzi_lorawan_csma_limits_valid(value[0], value[2]);
	case SCAN_TIME: {
		uint32_t ms;

		memcpy(&ms, value, sizeof(ms));
		return ms != 0U;
	}
	case NET_ID: {
		uint32_t net_id;

		memcpy(&net_id, value, sizeof(net_id));
		return net_id <= 0xffffffU;
	}
	case CHANNEL_MASK: {
		uint16_t mask[RZI_LORAWAN_CHANNEL_MASK_WORDS];

		memcpy(mask, value, sizeof(mask));
		for (size_t channel = 72U; channel < ARRAY_SIZE(mask) * 16U; ++channel) {
			if ((mask[channel / 16U] & BIT(channel % 16U)) != 0U) {
				return false;
			}
		}
		/* Zero explicitly represents the unrestricted/default channel plan. */
		return true;
	}
	case BYTES:
		return true;
	}
	return false;
}

static void default_value(const struct setting *setting, uint8_t *value)
{
	memset(value, 0, setting->size);
	value[0] = setting->default_first;
}

static int save_value(const struct setting *setting, const void *value)
{
#if defined(CONFIG_RZI_STORAGE)
	return rzi_storage_write("lorawan", setting->key, value, setting->size);
#else
	ARG_UNUSED(setting);
	ARG_UNUSED(value);
	return 0;
#endif
}

#if defined(CONFIG_RZI_STORAGE)
/* Returns a validated candidate, leaving the cache untouched on any failure. */
static int load_value(const struct setting *setting, uint8_t *value, bool *found)
{
	int rc = rzi_storage_read("lorawan", setting->key, value, setting->size);

	*found = rc == 0;
	if (rc == -RZI_ERR_NOT_FOUND) {
		default_value(setting, value);
		return 0;
	}
	if (rc != 0) {
		return rc;
	}
	return valid_value(setting, value) ? 0 : -RZI_ERR_BAD_MESSAGE;
}
#endif

int rzi_lorawan_setting_read(const char *key, void *value, size_t size, bool *found)
{
	struct setting *setting = find_setting(key);
	uint8_t candidate[SETTING_MAX_SIZE];
	bool present = false;
	int rc;

	if (setting == NULL || size != setting->size) {
		return -RZI_ERR_INVALID;
	}
	k_mutex_lock(&lorawan_settings_lock, K_FOREVER);
	rc = ensure_ready_locked();
	if (rc == 0 && !setting->loaded) {
#if defined(CONFIG_RZI_STORAGE)
		rc = load_value(setting, candidate, &present);
#else
		default_value(setting, candidate);
#endif
		if (rc == 0) {
			memcpy(setting->value, candidate, size);
			setting->present = present;
			setting->loaded = true;
		}
	}
	if (rc == 0) {
		memcpy(value, setting->value, size);
		*found = setting->present;
	}
	k_mutex_unlock(&lorawan_settings_lock);
	return rc;
}

int rzi_lorawan_setting_write(const char *key, const void *value, size_t size)
{
	struct setting *setting = find_setting(key);
	int rc;

	if (setting == NULL || size != setting->size || !valid_value(setting, value)) {
		return -RZI_ERR_INVALID;
	}
	k_mutex_lock(&lorawan_settings_lock, K_FOREVER);
	rc = ensure_ready_locked();
	if (rc == 0 &&
	    (!setting->loaded || !setting->present || memcmp(setting->value, value, size) != 0)) {
		rc = save_value(setting, value);
	}
	if (rc == 0) {
		memcpy(setting->value, value, size);
		setting->present = true;
		setting->loaded = true;
	}
	k_mutex_unlock(&lorawan_settings_lock);
	return rc;
}

int rzi_lorawan_settings_clear(void)
{
	int rc = 0;

	k_mutex_lock(&lorawan_settings_lock, K_FOREVER);
#if defined(CONFIG_RZI_STORAGE)
	const uint8_t marker = 1;

	rc = rzi_storage_write("lorawan", CLEAR_KEY, &marker, sizeof(marker));
	if (rc == 0) {
		rc = finish_clear_locked();
	}
	settings_state = rc == 0 ? SETTINGS_READY : SETTINGS_CLEAR_FAILED;
#else
	invalidate_cache_locked();
#endif
	k_mutex_unlock(&lorawan_settings_lock);
	return rc;
}
