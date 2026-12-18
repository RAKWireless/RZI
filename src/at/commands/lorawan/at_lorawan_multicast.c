/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief LoRaWAN multicast AT commands.
 */

#include <stdio.h>
#include <string.h>

#include <zephyr/sys/util.h>

#include <rzi/lorawan/multicast.h>

#include "at_lorawan_priv.h"

static int parse_dev_addr(const char *hex, uint32_t *dev_addr)
{
	uint8_t bytes[4];
	int rc = rzi_at_lorawan_hex_to_bin(hex, bytes, sizeof(bytes));

	if (rc != 0) {
		return rc;
	}
	*dev_addr = ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) |
		    ((uint32_t)bytes[2] << 8) | bytes[3];
	return 0;
}

/* Keep the request immutable and reuse the AT parsers without linking scanf. */
static bool take_field(const char **cursor, char *field, size_t capacity)
{
	const char *end = strchr(*cursor, ':');

	if (end == NULL || end == *cursor || (size_t)(end - *cursor) >= capacity) {
		return false;
	}
	size_t len = (size_t)(end - *cursor);

	memcpy(field, *cursor, len);
	field[len] = '\0';
	*cursor = end + 1;
	return true;
}

static int handle_addmulc(const struct rzi_at_request *request, void *user_data)
{
	struct rzi_lorawan_multicast_session session = {
		.group_id = -1,
	};
	const char *cursor = request->argument;
	char class_letter = cursor[0];
	char hex[33];
	char decimal[11];
	uint32_t data_rate;
	int rc;

	ARG_UNUSED(user_data);
	if ((class_letter != 'B' && class_letter != 'C') || cursor[1] != ':') {
		return -RZI_ERR_INVALID;
	}
	cursor += 2;
	if (!take_field(&cursor, hex, sizeof(hex)) || parse_dev_addr(hex, &session.dev_addr) != 0 ||
	    !take_field(&cursor, hex, sizeof(hex)) ||
	    rzi_at_lorawan_hex_to_bin(hex, session.network_session_key,
				      sizeof(session.network_session_key)) != 0 ||
	    !take_field(&cursor, hex, sizeof(hex)) ||
	    rzi_at_lorawan_hex_to_bin(hex, session.application_session_key,
				      sizeof(session.application_session_key)) != 0) {
		return -RZI_ERR_INVALID;
	}
	if (!take_field(&cursor, decimal, sizeof(decimal)) ||
	    rzi_at_parse_uint32(decimal, UINT32_MAX, &session.frequency_hz) != 0 ||
	    session.frequency_hz == 0U || !take_field(&cursor, decimal, sizeof(decimal)) ||
	    rzi_at_parse_uint32(decimal, RZI_LORAWAN_DR_15, &data_rate) != 0) {
		return -RZI_ERR_INVALID;
	}
	session.data_rate = (enum rzi_lorawan_data_rate)data_rate;
	/* Class C ignores the value but still requires one to ten decimal digits. */
	if (*cursor == '\0' || strlen(cursor) >= sizeof(decimal)) {
		return -RZI_ERR_INVALID;
	}
	if (class_letter == 'B') {
		uint32_t period;

		if (rzi_at_parse_uint32(cursor, 7U, &period) != 0) {
			return -RZI_ERR_INVALID;
		}
		session.periodicity = (uint16_t)period;
		session.device_class = RZI_LORAWAN_CLASS_B;
	} else {
		for (; *cursor; ++cursor) {
			if (*cursor < '0' || *cursor > '9') {
				return -RZI_ERR_INVALID;
			}
		}
		session.device_class = RZI_LORAWAN_CLASS_C;
	}
	rc = rzi_lorawan_add_multicast_session(&session);
	return rc != 0 ? rc : rzi_at_respond_status(RZI_AT_STATUS_OK);
}

static int handle_rmvmulc(const struct rzi_at_request *request, void *user_data)
{
	uint32_t dev_addr;
	int rc;

	ARG_UNUSED(user_data);
	rc = parse_dev_addr(request->argument, &dev_addr);
	if (rc != 0) {
		return rc;
	}
	rc = rzi_lorawan_remove_multicast_session(dev_addr);
	return rc != 0 ? rc : rzi_at_respond_status(RZI_AT_STATUS_OK);
}

static int handle_lstmulc(const struct rzi_at_request *request, void *user_data)
{
	struct rzi_lorawan_multicast_info sessions[RZI_LORAWAN_MAX_MULTICAST_SESSIONS];
	char line[CONFIG_RZI_AT_TX_BUFFER_SIZE];
	size_t count = 0;
	size_t used = 0;
	int rc;

	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	rc = rzi_lorawan_list_multicast_sessions(sessions, ARRAY_SIZE(sessions), &count);
	if (rc != 0) {
		return rc;
	}
	line[0] = '\0';
	for (size_t i = 0; i < count; ++i) {
		const struct rzi_lorawan_multicast_info *session = &sessions[i];
		int written;

		/* The legacy MC number is the one-based row number, even for sparse groups. */
		written = snprintf(line + used, sizeof(line) - used, "%sMC%u:%c:%08X:%u:%u:%u",
				   used == 0U ? "" : "\r\n", (unsigned int)(i + 1U),
				   session->device_class == RZI_LORAWAN_CLASS_B ? 'B' : 'C',
				   session->dev_addr, session->frequency_hz,
				   (unsigned int)session->data_rate, session->periodicity);
		if (written < 0 || (size_t)written >= sizeof(line) - used) {
			return -RZI_ERR_NO_RESOURCE;
		}
		used += (size_t)written;
	}
	if (used == 0U) {
		return rzi_at_respond_value("");
	}
	return rzi_at_respond_value("%s", line);
}

static const struct rzi_at_command commands[] = {
	{
		.name = "ADDMULC",
		.help = "add a new multicast group",
		.allowed_operations = RZI_AT_ALLOW_WRITE,
		.handler = handle_addmulc,
	},
	{
		.name = "RMVMULC",
		.help = "delete a multicast group",
		.allowed_operations = RZI_AT_ALLOW_WRITE,
		.handler = handle_rmvmulc,
	},
	{
		.name = "LSTMULC",
		.help = "view multicast group information",
		.allowed_operations = RZI_AT_ALLOW_READ | RZI_AT_ALLOW_RUN,
		.handler = handle_lstmulc,
	},
};

const struct rzi_at_command_group rzi_at_lorawan_multicast_group = {
	.commands = commands,
	.count = ARRAY_SIZE(commands),
};
