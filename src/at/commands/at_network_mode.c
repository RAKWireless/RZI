/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Shared AT+NWM working-mode state and command.
 */

#include <stdlib.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#if defined(CONFIG_RZI_AT_NVM)
#include <rzi/storage/storage.h>
#endif

#include "../at_priv.h"
#if defined(CONFIG_RZI_AT_COMMAND_LORA)
#include "../../lora/backend/lora_backend.h"
#include "lora/at_lora_priv.h"
#endif

#define RZI_ATCMD_NWM "NWM"

/* AT command arguments and the existing one-byte NVM record share these values. */
enum at_nwm {
	AT_NWM_LORA = 0,
	AT_NWM_LORAWAN = 1,
	AT_NWM_FSK = 2,
};

#define DEFAULT_NETWORK_MODE                                                                       \
	(IS_ENABLED(CONFIG_RZI_AT_COMMAND_LORAWAN) ? AT_NWM_LORAWAN : AT_NWM_LORA)

static enum at_nwm network_mode = DEFAULT_NETWORK_MODE;

static int parse_long(const char *argument, long *value)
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

#if defined(CONFIG_RZI_AT_COMMAND_LORA)
static enum rzi_lora_modulation mode_modulation(enum at_nwm mode)
{
	return mode == AT_NWM_FSK ? RZI_LORA_MOD_FSK : RZI_LORA_MOD_LORA;
}

int rzi_at_lora_restore_modulation(void)
{
	return rzi_lora_set_modulation(mode_modulation(network_mode));
}

int rzi_at_lora_ensure_active(void)
{
	if (network_mode == AT_NWM_LORAWAN && !IS_ENABLED(CONFIG_RZI_AT_COMMAND_LORAWAN)) {
		return -RZI_ERR_BUSY;
	}
	return rzi_at_lora_restore_modulation();
}
#endif

static int apply_mode(enum at_nwm mode)
{
#if defined(CONFIG_RZI_AT_COMMAND_LORA)
	/* A preference change ends the old RX even when both modes use LoRa. */
	return rzi_lora_switch_modulation(mode_modulation(mode), true);
#else
	ARG_UNUSED(mode);
	return 0;
#endif
}

#if defined(CONFIG_RZI_AT_NVM)
#define NWM_NAMESPACE "rzi"
#define NWM_KEY       "network_mode"
#define NWM_VERSION   1U

static int load_mode(void)
{
	uint8_t stored;
	uint16_t version;
	size_t size;
	int rc = rzi_storage_read_record(NWM_NAMESPACE, NWM_KEY, &version, &stored, sizeof(stored),
					 &size);

	if (rc == -RZI_ERR_NOT_FOUND) {
		return 0;
	}
	if (rc != 0) {
		return rc;
	}
	if (version != NWM_VERSION || size != sizeof(stored) || stored > AT_NWM_FSK) {
		return -RZI_ERR_INVALID;
	}
	network_mode = (enum at_nwm)stored;
	return 0;
}

static int save_mode(enum at_nwm mode)
{
	uint8_t stored = (uint8_t)mode;

	return rzi_storage_write_record(NWM_NAMESPACE, NWM_KEY, NWM_VERSION, &stored,
					sizeof(stored));
}
#else
static int load_mode(void)
{
	return 0;
}

static int save_mode(enum at_nwm mode)
{
	ARG_UNUSED(mode);
	return 0;
}
#endif

static int handle_nwm(const struct rzi_at_request *request, void *user_data)
{
	long parsed;
	int rc;

	ARG_UNUSED(user_data);
	if (request->operation == RZI_AT_OP_READ) {
		return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_NWM, "%u"), network_mode);
	}
	rc = parse_long(request->argument, &parsed);
	if (rc != 0 || parsed < 0 || parsed > AT_NWM_FSK) {
		return -RZI_ERR_INVALID;
	}
	if (parsed != AT_NWM_LORAWAN && !IS_ENABLED(CONFIG_RZI_AT_COMMAND_LORA)) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	enum at_nwm next = (enum at_nwm)parsed;

	if (next == network_mode) {
		return rzi_at_respond_status(RZI_AT_STATUS_OK);
	}

	rc = apply_mode(next);
	if (rc != 0) {
		return rc;
	}
	rc = save_mode(next);
	if (rc != 0) {
		int restore = apply_mode(network_mode);

		return restore != 0 ? restore : rc;
	}
	network_mode = next;
	return rzi_at_respond_status(RZI_AT_STATUS_OK);
}

static const struct rzi_at_command nwm_command = {
	.name = RZI_ATCMD_NWM,
	.help = "get or set radio preference (0 = P2P LoRa, 1 = LoRaWAN default, 2 = P2P FSK)",
	.allowed_operations = RZI_AT_ALLOW_READ | RZI_AT_ALLOW_WRITE,
	.handler = handle_nwm,
};

#if defined(CONFIG_RZI_AT_NVM)
static int extension_factory_reset(void)
{
	return save_mode(DEFAULT_NETWORK_MODE);
}
#endif

const struct rzi_at_command_group rzi_at_network_mode_group = {
	.commands = &nwm_command,
	.count = 1,
};

const struct rzi_at_extension rzi_at_network_mode_extension = {
	.init = load_mode,
#if defined(CONFIG_RZI_AT_NVM)
	.factory_reset = extension_factory_reset,
#endif
};
