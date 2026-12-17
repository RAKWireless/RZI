/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief LoRaWAN channel group AT commands.
 */

#include <stdlib.h>
#include <string.h>

#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include "../../../lorawan/lorawan_priv.h"
#include "at_lorawan_priv.h"

#define RZI_ATCMD_MASK "MASK"
#define RZI_ATCMD_CHE  "CHE"
#define RZI_ATCMD_CHS  "CHS"

static int read_groups(uint16_t *groups)
{
	uint16_t mask[RZI_LORAWAN_CHANNEL_MASK_WORDS];
	int rc = rzi_lorawan_get_channel_mask(mask, ARRAY_SIZE(mask));

	if (rc == 0) {
		*groups = rzi_lorawan_channel_mask_to_groups(mask);
	}
	return rc;
}

static int write_groups(uint16_t groups)
{
	uint16_t mask[RZI_LORAWAN_CHANNEL_MASK_WORDS];
	int rc = rzi_lorawan_channel_mask_from_groups(groups, mask);

	if (rc != 0) {
		return rc;
	}
	rc = rzi_lorawan_set_channel_mask(mask, ARRAY_SIZE(mask));
	return rc != 0 ? rc : rzi_at_respond_status(RZI_AT_STATUS_OK);
}

static int handle_mask(const struct rzi_at_request *request, void *user_data)
{
	uint8_t bytes[2];
	uint16_t groups;
	int rc;

	ARG_UNUSED(user_data);
	if (request->operation == RZI_AT_OP_READ) {
		rc = read_groups(&groups);
		return rc != 0 ? rc
			       : rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_MASK, "%04X"), groups);
	}
	rc = rzi_at_lorawan_hex_to_bin(request->argument, bytes, sizeof(bytes));
	return rc != 0 ? rc : write_groups(sys_get_be16(bytes));
}

static int respond_che(uint16_t groups)
{
	char list[RZI_LORAWAN_CHANNEL_BLOCKS * 2U];
	size_t used = 0U;

	if (groups == RZI_LORAWAN_ALL_CHANNEL_GROUPS) {
		return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_CHE, "0"));
	}
	for (unsigned int block = 0; block < RZI_LORAWAN_CHANNEL_BLOCKS; ++block) {
		if ((groups & BIT(block)) == 0U) {
			continue;
		}
		if (used != 0U) {
			list[used++] = ':';
		}
		list[used++] = '1' + block;
	}
	if (used == 0U) {
		/* A 500 kHz-only selection has no CHE number. Zero means all channels. */
		return -RZI_ERR_NOT_SUPPORTED;
	}
	list[used] = '\0';
	return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_CHE, "%s"), list);
}

static int handle_che(const struct rzi_at_request *request, void *user_data)
{
	const char *cursor = request->argument;
	uint16_t groups = 0U;

	ARG_UNUSED(user_data);
	if (request->operation == RZI_AT_OP_READ) {
		int rc = read_groups(&groups);

		return rc != 0 ? rc : respond_che(groups);
	}
	if (strcmp(request->argument, "0") == 0) {
		return write_groups(0U);
	}
	for (size_t count = 0;; ++count) {
		char *end = NULL;
		unsigned long value;

		if (count >= RZI_LORAWAN_CHANNEL_BLOCKS || *cursor < '0' || *cursor > '9') {
			return -RZI_ERR_INVALID;
		}
		value = strtoul(cursor, &end, 10);
		if (value < 1U || value > RZI_LORAWAN_CHANNEL_BLOCKS ||
		    (*end != ':' && *end != '\0')) {
			return -RZI_ERR_INVALID;
		}
		groups |= BIT(value - 1U);
		if (*end == '\0') {
			break;
		}
		cursor = end + 1;
	}
	return write_groups(groups);
}

static int handle_chs(const struct rzi_at_request *request, void *user_data)
{
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	return -RZI_ERR_NOT_SUPPORTED;
}

static const struct rzi_at_command commands[] = {
	{
		.name = RZI_ATCMD_MASK,
		.help = "get or set the channel mask (only for US915, AU915)",
		.allowed_operations = RZI_AT_ALLOW_READ | RZI_AT_ALLOW_WRITE,
		.handler = handle_mask,
	},
	{
		.name = RZI_ATCMD_CHE,
		.help = "select channel blocks 1-8 or 0 for all (US915, AU915)",
		.allowed_operations = RZI_AT_ALLOW_READ | RZI_AT_ALLOW_WRITE,
		.handler = handle_che,
	},
	{
		.name = RZI_ATCMD_CHS,
		.help = "single channel mode (unsupported)",
		.allowed_operations = RZI_AT_ALLOW_READ | RZI_AT_ALLOW_WRITE,
		.handler = handle_chs,
	},
};

const struct rzi_at_command_group rzi_at_lorawan_supplementary_group = {
	.commands = commands,
	.count = ARRAY_SIZE(commands),
};
