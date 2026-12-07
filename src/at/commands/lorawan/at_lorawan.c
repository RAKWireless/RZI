/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief LoRaWAN AT package lifecycle, shared state, and command registration.
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#if defined(CONFIG_RZI_AT_NVM)
#include <rzi/storage/storage.h>
#endif

#include <rzi/at/at.h>
#include <rzi/lorawan/lorawan.h>

#include "../../at_priv.h"
#include "../at_network_mode.h"
#include "at_lorawan_priv.h"

#define USER_NODE DT_PATH(zephyr_user)
#if DT_NODE_HAS_PROP(USER_NODE, user_lorawan_device_eui) &&                                        \
	DT_NODE_HAS_PROP(USER_NODE, user_lorawan_join_eui) &&                                      \
	DT_NODE_HAS_PROP(USER_NODE, user_lorawan_app_key)
#define AT_HAS_DT_DEFAULTS 1
#endif

struct rzi_at_lorawan_context rzi_at_lorawan_context;

static void ignore_result(int result)
{
	ARG_UNUSED(result);
}

#define at_event(...) ignore_result(rzi_at_publish_event(__VA_ARGS__))

static int hex_nibble(char value)
{
	if (value >= '0' && value <= '9') {
		return value - '0';
	}
	if (value >= 'A' && value <= 'F') {
		return value - 'A' + 10;
	}
	if (value >= 'a' && value <= 'f') {
		return value - 'a' + 10;
	}
	return -1;
}

int rzi_at_lorawan_hex_to_bin(const char *hex, uint8_t *out, size_t out_len)
{
	size_t len = strlen(hex);

	if (len != out_len * 2U) {
		return -RZI_ERR_INVALID;
	}
	for (size_t i = 0; i < out_len; ++i) {
		int high = hex_nibble(hex[i * 2U]);
		int low = hex_nibble(hex[i * 2U + 1U]);

		if (high < 0 || low < 0) {
			return -RZI_ERR_INVALID;
		}
		out[i] = (uint8_t)((high << 4) | low);
	}
	return 0;
}

void rzi_at_lorawan_bin_to_hex(const uint8_t *in, size_t len, char *out)
{
	static const char digits[] = "0123456789ABCDEF";

	for (size_t i = 0; i < len; ++i) {
		out[i * 2U] = digits[in[i] >> 4];
		out[i * 2U + 1U] = digits[in[i] & 0x0f];
	}
	out[len * 2U] = '\0';
}

int rzi_at_lorawan_parse_long(const char *argument, long *value)
{
	char *end = NULL;

	if (argument == NULL || value == NULL) {
		return -RZI_ERR_INVALID;
	}
	*value = strtol(argument, &end, 10);
	if (end == argument || *end != '\0') {
		return -RZI_ERR_INVALID;
	}
	return 0;
}

int rzi_at_lorawan_parse_bool(const char *argument, bool *value)
{
	if (strcmp(argument, "0") == 0) {
		*value = false;
		return 0;
	}
	if (strcmp(argument, "1") == 0) {
		*value = true;
		return 0;
	}
	return -RZI_ERR_INVALID;
}

int rzi_at_lorawan_band_to_region(int band, enum rzi_lorawan_region *region)
{
	switch (band) {
	case 1:
		*region = RZI_LORAWAN_REGION_CN_470;
		return 0;
	case 2:
		*region = RZI_LORAWAN_REGION_RU_864;
		return 0;
	case 3:
		*region = RZI_LORAWAN_REGION_IN_865;
		return 0;
	case 4:
		*region = RZI_LORAWAN_REGION_EU_868;
		return 0;
	case 5:
		*region = RZI_LORAWAN_REGION_US_915;
		return 0;
	case 6:
		*region = RZI_LORAWAN_REGION_AU_915;
		return 0;
	case 7:
		*region = RZI_LORAWAN_REGION_KR_920;
		return 0;
	case 8:
		*region = RZI_LORAWAN_REGION_AS_923_GRP1;
		return 0;
	case 9:
		*region = RZI_LORAWAN_REGION_AS_923_GRP2;
		return 0;
	case 10:
		*region = RZI_LORAWAN_REGION_AS_923_GRP3;
		return 0;
	case 11:
		*region = RZI_LORAWAN_REGION_AS_923_GRP4;
		return 0;
	default:
		/* 0 = EU433 and 12 = LA915 are unsupported. */
		return -RZI_ERR_INVALID;
	}
}

int rzi_at_lorawan_region_to_band(enum rzi_lorawan_region region)
{
	switch (region) {
	case RZI_LORAWAN_REGION_CN_470:
		return 1;
	case RZI_LORAWAN_REGION_RU_864:
		return 2;
	case RZI_LORAWAN_REGION_IN_865:
		return 3;
	case RZI_LORAWAN_REGION_EU_868:
		return 4;
	case RZI_LORAWAN_REGION_US_915:
		return 5;
	case RZI_LORAWAN_REGION_AU_915:
		return 6;
	case RZI_LORAWAN_REGION_KR_920:
		return 7;
	case RZI_LORAWAN_REGION_AS_923_GRP1:
		return 8;
	case RZI_LORAWAN_REGION_AS_923_GRP2:
		return 9;
	case RZI_LORAWAN_REGION_AS_923_GRP3:
		return 10;
	case RZI_LORAWAN_REGION_AS_923_GRP4:
		return 11;
	default:
		return 4;
	}
}

/* Serializes startup, join requests, and the AT class selection. */
static K_MUTEX_DEFINE(join_request_lock);
static K_SEM_DEFINE(init_request, 0, 1);
static bool init_running;
static bool join_pending;
static atomic_t join_completion_pending;
static enum rzi_lorawan_region init_region;
static bool class_selected;
static enum rzi_lorawan_class selected_class = RZI_LORAWAN_CLASS_A;

static enum rzi_lorawan_state get_service_state(void)
{
	enum rzi_lorawan_state state;

	ignore_result(rzi_lorawan_get_state(&state));
	return state;
}

bool rzi_at_lorawan_is_joined(void)
{
	bool joined = false;

	return get_service_state() == RZI_LORAWAN_STATE_JOINED &&
	       rzi_lorawan_is_joined(&joined) == 0 && joined &&
	       !atomic_get(&join_completion_pending);
}

/* The AT JOINED callback completes the request after applying the selected class. */
static int submit_join(void)
{
	atomic_val_t pending = atomic_set(&join_completion_pending, 1);
	int rc = rzi_lorawan_join();

	if (rc != 0) {
		atomic_set(&join_completion_pending, pending);
	}
	return rc;
}

int rzi_at_lorawan_get_class(enum rzi_lorawan_class *device_class)
{
	int rc = 0;

	k_mutex_lock(&join_request_lock, K_FOREVER);
	if (get_service_state() == RZI_LORAWAN_STATE_JOINED) {
		rc = rzi_lorawan_get_class(device_class);
	} else {
		*device_class = selected_class;
	}
	k_mutex_unlock(&join_request_lock);
	return rc;
}

int rzi_at_lorawan_set_class(enum rzi_lorawan_class device_class)
{
	int rc = 0;

	k_mutex_lock(&join_request_lock, K_FOREVER);
	if (get_service_state() == RZI_LORAWAN_STATE_JOINED) {
		rc = rzi_lorawan_set_class(device_class);
	}
	if (rc == 0) {
		selected_class = device_class;
		class_selected = true;
	}
	k_mutex_unlock(&join_request_lock);
	return rc;
}

int rzi_at_lorawan_set_region(enum rzi_lorawan_region region)
{
	int rc;

	k_mutex_lock(&join_request_lock, K_FOREVER);
	if (init_running) {
		rc = -RZI_ERR_BUSY;
	} else {
		rc = rzi_lorawan_set_region(region);
		if (rc == -RZI_ERR_INVALID_STATE) {
			rc = -RZI_ERR_BUSY;
		}
	}
	k_mutex_unlock(&join_request_lock);
	return rc;
}

static void init_thread_fn(void *unused1, void *unused2, void *unused3)
{
	ARG_UNUSED(unused1);
	ARG_UNUSED(unused2);
	ARG_UNUSED(unused3);
	for (;;) {
		bool failed = false;
		int rc;

		k_sem_take(&init_request, K_FOREVER);
		rc = rzi_lorawan_init(init_region);

		k_mutex_lock(&join_request_lock, K_FOREVER);
		if (join_pending) {
			if (rc == 0) {
				rc = submit_join();
			}
			failed = rc != 0;
		}
		join_pending = false;
		init_running = false;
		k_mutex_unlock(&join_request_lock);

		if (failed) {
			at_event("JOIN_FAILED_RX_TIMEOUT");
		}
	}
}

K_THREAD_DEFINE(rzi_at_lorawan_init, 4096, init_thread_fn, NULL, NULL, NULL,
		K_LOWEST_APPLICATION_THREAD_PRIO, 0, 0);

int rzi_at_lorawan_join_start(void)
{
	bool joined = false;
	int rc = 0;

	k_mutex_lock(&join_request_lock, K_FOREVER);
	if (init_running) {
		join_pending = true;
	} else if (get_service_state() == RZI_LORAWAN_STATE_NOT_READY) {
		bool busy;

		/* Only a stopped service can be initialized by the AT worker. */
		rc = rzi_lorawan_is_busy(&busy);
		if (rc == 0 && busy) {
			rc = -RZI_ERR_NOT_READY;
		}
		if (rc == 0) {
			rc = rzi_lorawan_get_region(&init_region);
		}
		if (rc == 0) {
			join_pending = true;
			init_running = true;
			k_sem_give(&init_request);
		}
	} else {
		joined = rzi_at_lorawan_is_joined();
		if (!joined) {
			rc = submit_join();
		}
	}
	k_mutex_unlock(&join_request_lock);

	if (joined) {
		at_event("JOINED");
	}
	return rc;
}

int rzi_at_lorawan_join_stop(void)
{
	int rc;

	k_mutex_lock(&join_request_lock, K_FOREVER);
	if (init_running) {
		join_pending = false;
		k_mutex_unlock(&join_request_lock);
		return 0;
	}
	k_mutex_unlock(&join_request_lock);

	/* Leave handles both submitted activation and an active session. */
	rc = rzi_lorawan_leave();
	if (rc == -RZI_ERR_NOT_SUPPORTED && get_service_state() == RZI_LORAWAN_STATE_NOT_JOINED) {
		/* An idle service needs no cancellation; a pending join may reject it. */
		return rzi_lorawan_cancel_join();
	}
	if (rc == -RZI_ERR_NOT_READY) {
		return 0;
	}
	return rc;
}

static void on_event(const struct rzi_lorawan_event *event, void *user_data)
{
	struct rzi_at_lorawan_context *context = &rzi_at_lorawan_context;

	ARG_UNUSED(user_data);
	switch (event->type) {
	case RZI_LORAWAN_EVENT_JOINED: {
		int rc = 0;

		/* The modem must be joined before it accepts a class change. */
		k_mutex_lock(&join_request_lock, K_FOREVER);
		if (class_selected) {
			rc = rzi_lorawan_set_class(selected_class);
		}
		atomic_clear(&join_completion_pending);
		k_mutex_unlock(&join_request_lock);
		at_event("JOINED");
		if (rc != 0) {
			at_event("CLASS_SET_FAILED");
		}
		break;
	}
	case RZI_LORAWAN_EVENT_JOINFAIL:
		at_event("JOIN_FAILED_RX_TIMEOUT");
		break;
	case RZI_LORAWAN_EVENT_TXDONE:
		if (!atomic_get(&context->tx_confirmed)) {
			at_event("TX_DONE");
		} else if (event->tx.status == RZI_LORAWAN_EVENT_TXDONE_CONFIRMED) {
			atomic_set(&context->confirmation_status, 1);
			at_event("SEND_CONFIRMED_OK");
		} else if (event->tx.status == RZI_LORAWAN_EVENT_TXDONE_NOT_SENT) {
			atomic_clear(&context->confirmation_status);
			at_event("SEND_CONFIRMED_FAILED");
		} else {
			at_event("TX_DONE");
		}
		break;
	case RZI_LORAWAN_EVENT_DOWNDATA: {
		char hex[RZI_LORAWAN_MAX_PAYLOAD * 2U + 1U];

		k_mutex_lock(&context->state_lock, K_FOREVER);
		context->last_downlink.valid = true;
		context->last_downlink.port = event->downlink.port;
		context->last_downlink.size = event->downlink.size;
		memcpy(context->last_downlink.data, event->downlink.data, event->downlink.size);
		k_mutex_unlock(&context->state_lock);
		rzi_at_lorawan_bin_to_hex(event->downlink.data, event->downlink.size, hex);
		at_event("RX_1:%d:%d:UNICAST:%u:%s", event->downlink.rssi_dbm,
			 event->downlink.snr_quarter_db / 4, event->downlink.port, hex);
		break;
	}
	default:
		break;
	}
}

static const struct rzi_lorawan_callbacks callbacks = {
	.on_event = on_event,
};

static int extension_init(void)
{
	struct rzi_at_lorawan_context *context = &rzi_at_lorawan_context;

	k_mutex_init(&context->state_lock);
#if defined(AT_HAS_DT_DEFAULTS)
	{
		static const uint8_t dev_eui[] = DT_PROP(USER_NODE, user_lorawan_device_eui);
		static const uint8_t join_eui[] = DT_PROP(USER_NODE, user_lorawan_join_eui);
		static const uint8_t app_key[] = DT_PROP(USER_NODE, user_lorawan_app_key);
		uint8_t stored[16];
		int rc = 0;

		BUILD_ASSERT(sizeof(dev_eui) == 8);
		BUILD_ASSERT(sizeof(join_eui) == 8);
		BUILD_ASSERT(sizeof(app_key) == 16);
		if (rzi_lorawan_get_dev_eui(stored, sizeof(dev_eui)) == -RZI_ERR_NO_DATA) {
			rc = rzi_lorawan_set_dev_eui(dev_eui, sizeof(dev_eui));
		}
		if (rc == 0 &&
		    rzi_lorawan_get_app_eui(stored, sizeof(join_eui)) == -RZI_ERR_NO_DATA) {
			rc = rzi_lorawan_set_app_eui(join_eui, sizeof(join_eui));
		}
		if (rc == 0 &&
		    rzi_lorawan_get_app_key(stored, sizeof(app_key)) == -RZI_ERR_NO_DATA) {
			rc = rzi_lorawan_set_app_key(app_key, sizeof(app_key));
		}
		if (rc != 0) {
			return rc;
		}
	}
#endif
	return rzi_lorawan_register_callbacks(&callbacks);
}

#if defined(CONFIG_RZI_AT_NVM)
static int delete_stored_key(const char *namespace_name, const char *key)
{
	int rc = rzi_storage_delete(namespace_name, key);

	return rc == 0 || rc == -RZI_ERR_NOT_FOUND ? 0 : rc;
}
#endif

static int extension_factory_reset(void)
{
	int result = rzi_lorawan_clear_settings();

#if defined(CONFIG_RZI_AT_NVM)
	/* AT-owned system settings; radio settings belong to the service. */
	static const char *const keys[] = {"alias", "sn", "pword", "lpm"};

	for (size_t i = 0; i < ARRAY_SIZE(keys); ++i) {
		int rc = delete_stored_key("rzi", keys[i]);

		if (rc != 0 && result == 0) {
			result = rc;
		}
	}
#endif
	return result;
}

static const struct rzi_at_extension extension = {
	.init = extension_init,
	.factory_reset = extension_factory_reset,
};

int rzi_at_lorawan_register(void)
{
	static const struct rzi_at_lorawan_command_group *const groups[] = {
		&rzi_at_lorawan_key_id_group,
		&rzi_at_lorawan_join_send_group,
		&rzi_at_lorawan_network_management_group,
		&rzi_at_lorawan_supplementary_group,
		&rzi_at_lorawan_information_group,
		&rzi_at_lorawan_class_b_group,
		&rzi_at_lorawan_multicast_group,
		&rzi_at_lorawan_certification_group,
	};

	for (size_t i = 0; i < ARRAY_SIZE(groups); ++i) {
		int rc = rzi_at_register(groups[i]->commands, groups[i]->count);

		if (rc != 0) {
			return rc;
		}
	}
	return rzi_at_registry_add_extension(&extension);
}
