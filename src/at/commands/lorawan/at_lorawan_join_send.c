/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief LoRaWAN activation, uplink, and downlink AT commands.
 */

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#include "at_lorawan_priv.h"

#define RZI_ATCMD_NJM  "NJM"
#define RZI_ATCMD_NJS  "NJS"
#define RZI_ATCMD_CFM  "CFM"
#define RZI_ATCMD_CFS  "CFS"
#define RZI_ATCMD_JOIN "JOIN"
#define RZI_ATCMD_RECV "RECV"
#define RZI_ATCMD_RETY "RETY"

static int handle_njm(const struct rzi_at_request *request, void *user_data)
{
	enum rzi_lorawan_activation mode;
	long parsed;
	int rc;

	ARG_UNUSED(user_data);
	if (request->operation == RZI_AT_OP_READ) {
		rc = rzi_lorawan_get_activation(&mode);
		if (rc != 0) {
			return rc;
		}
		return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_NJM, "%u"),
					    mode == RZI_LORAWAN_ACTIVATION_ABP ? 0U : 1U);
	}
	rc = rzi_at_lorawan_parse_long(request->argument, &parsed);
	if (rc != 0 || parsed < 0 || parsed > 1) {
		return -RZI_ERR_INVALID;
	}
	mode = parsed == 0 ? RZI_LORAWAN_ACTIVATION_ABP : RZI_LORAWAN_ACTIVATION_OTAA;
	rc = rzi_lorawan_set_activation(mode);
	return rc != 0 ? rc : rzi_at_respond_status(RZI_AT_STATUS_OK);
}

static int handle_njs(const struct rzi_at_request *request, void *user_data)
{
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_NJS, "%d"),
				    rzi_at_lorawan_is_joined() ? 1 : 0);
}

static int handle_cfm(const struct rzi_at_request *request, void *user_data)
{
	bool enabled;
	int rc;

	ARG_UNUSED(user_data);
	if (request->operation == RZI_AT_OP_READ) {
		rc = rzi_lorawan_get_confirmed(&enabled);
		return rc != 0 ? rc
			       : rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_CFM, "%u"),
						      enabled ? 1U : 0U);
	}
	rc = rzi_at_lorawan_parse_bool(request->argument, &enabled);
	if (rc == 0) {
		rc = rzi_lorawan_set_confirmed(enabled);
	}
	return rc != 0 ? rc : rzi_at_respond_status(RZI_AT_STATUS_OK);
}

static int handle_cfs(const struct rzi_at_request *request, void *user_data)
{
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_CFS, "%d"),
				    atomic_get(&rzi_at_lorawan_context.confirmation_status) ? 1
											    : 0);
}

static int parse_join_parameters(const char *argument, bool *start)
{
	long values[4];
	size_t count = 0;
	const char *cursor = argument;

	while (*cursor != '\0' && count < ARRAY_SIZE(values)) {
		char *end;

		values[count] = strtol(cursor, &end, 10);
		if (end == cursor || values[count] < 0 || values[count] > UINT8_MAX) {
			return -RZI_ERR_INVALID;
		}
		++count;
		if (*end == '\0') {
			cursor = end;
			break;
		}
		if (*end != ':' || end[1] == '\0') {
			return -RZI_ERR_INVALID;
		}
		cursor = end + 1;
	}

	if (*cursor != '\0' || count == 0 || values[0] > 1 || (count >= 2 && values[1] > 1) ||
	    (count >= 3 && values[2] < 7)) {
		return -RZI_ERR_INVALID;
	}

	/* Only start affects the operation. The trailing fields are syntax compatibility. */
	*start = values[0] == 1;
	return 0;
}

static int respond_to_result(int rc)
{
	return rc == 0 ? rzi_at_respond_status(RZI_AT_STATUS_OK) : rc;
}

static int handle_join(const struct rzi_at_request *request, void *user_data)
{
	bool start;
	int rc;

	ARG_UNUSED(user_data);
	if (request->operation == RZI_AT_OP_READ) {
		/* Fixed compatibility fields, independent of the modem's join policy. */
		return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_JOIN, "1:0:8:0"));
	}
	if (request->operation == RZI_AT_OP_RUN) {
		return respond_to_result(rzi_at_lorawan_join_start());
	}
	rc = parse_join_parameters(request->argument, &start);
	if (rc != 0) {
		return rc;
	}
	return respond_to_result(start ? rzi_at_lorawan_join_start() : rzi_at_lorawan_join_stop());
}

static int handle_send(const struct rzi_at_request *request, void *user_data)
{
	struct rzi_at_lorawan_context *context = &rzi_at_lorawan_context;
	uint8_t payload[RZI_LORAWAN_MAX_PAYLOAD];
	const char *colon = strchr(request->argument, ':');
	char *port_end;
	const char *hex;
	long port;
	size_t hex_len;
	bool confirmed;
	int rc;

	ARG_UNUSED(user_data);
	if (colon == NULL) {
		return -RZI_ERR_INVALID;
	}
	port = strtol(request->argument, &port_end, 10);
	if (port_end != colon || port < 1 || port > 223) {
		return -RZI_ERR_INVALID;
	}

	hex = colon + 1;
	hex_len = strlen(hex);
	if (hex_len == 0U) {
		return -RZI_ERR_INVALID;
	}
	if (hex_len > sizeof(payload) * 2U) {
		return -RZI_ERR_TOO_LARGE;
	}
	rc = rzi_at_lorawan_hex_to_bin(hex, payload, hex_len / 2U);
	if (rc != 0) {
		return rc;
	}

	rc = rzi_lorawan_get_confirmed(&confirmed);
	if (rc != 0) {
		return rc;
	}
	atomic_set(&context->tx_confirmed, confirmed);
	rc = rzi_lorawan_send((uint8_t)port, payload, hex_len / 2U,
			      confirmed ? RZI_LORAWAN_MSG_CONFIRMED : RZI_LORAWAN_MSG_UNCONFIRMED);
	return respond_to_result(rc);
}

static int handle_recv(const struct rzi_at_request *request, void *user_data)
{
	struct rzi_at_lorawan_context *context = &rzi_at_lorawan_context;
	uint8_t data[RZI_LORAWAN_MAX_PAYLOAD];
	char hex[RZI_LORAWAN_MAX_PAYLOAD * 2U + 1U];
	uint8_t port = 0;
	uint8_t size = 0;
	bool valid;

	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	k_mutex_lock(&context->state_lock, K_FOREVER);
	valid = context->last_downlink.valid;
	if (valid) {
		context->last_downlink.valid = false;
		port = context->last_downlink.port;
		size = context->last_downlink.size;
		memcpy(data, context->last_downlink.data, size);
	}
	k_mutex_unlock(&context->state_lock);

	if (!valid) {
		return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_RECV, ""));
	}
	rzi_at_lorawan_bin_to_hex(data, size, hex);
	return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_RECV, "%u:%s"), port, hex);
}

static int handle_rety(const struct rzi_at_request *request, void *user_data)
{
	uint8_t retries;
	long parsed;
	int rc;

	ARG_UNUSED(user_data);
	if (request->operation == RZI_AT_OP_READ) {
		rc = rzi_lorawan_get_retries(&retries);
		return rc != 0 ? rc
			       : rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_RETY, "%u"), retries);
	}
	rc = rzi_at_lorawan_parse_long(request->argument, &parsed);
	if (rc != 0 || parsed < 0 || parsed > 7) {
		return -RZI_ERR_INVALID;
	}
	rc = rzi_lorawan_set_retries((uint8_t)parsed);
	return rc != 0 ? rc : rzi_at_respond_status(RZI_AT_STATUS_OK);
}

static int handle_lpsend(const struct rzi_at_request *request, void *user_data)
{
	struct rzi_at_lorawan_context *context = &rzi_at_lorawan_context;
	uint8_t payload[RZI_LORAWAN_MAX_PAYLOAD];
	char *end;
	const char *cursor = request->argument;
	long port;
	long ack;
	size_t hex_len;
	int rc;

	ARG_UNUSED(user_data);
	port = strtol(cursor, &end, 10);
	if (end == cursor || *end != ':' || port < 1 || port > 223) {
		return -RZI_ERR_INVALID;
	}
	cursor = end + 1;
	ack = strtol(cursor, &end, 10);
	if (end == cursor || *end != ':' || (ack != 0 && ack != 1)) {
		return -RZI_ERR_INVALID;
	}
	cursor = end + 1;
	hex_len = strlen(cursor);
	if (hex_len == 0U || (hex_len % 2U) != 0U) {
		return -RZI_ERR_INVALID;
	}
	if (hex_len > sizeof(payload) * 2U) {
		return -RZI_ERR_TOO_LARGE;
	}
	rc = rzi_at_lorawan_hex_to_bin(cursor, payload, hex_len / 2U);
	if (rc != 0) {
		return rc;
	}
	atomic_set(&context->tx_confirmed, ack != 0);
	rc = rzi_lorawan_send((uint8_t)port, payload, hex_len / 2U,
			      ack != 0 ? RZI_LORAWAN_MSG_CONFIRMED : RZI_LORAWAN_MSG_UNCONFIRMED);
	return respond_to_result(rc);
}

static const struct rzi_at_command commands[] = {
	{
		.name = RZI_ATCMD_NJM,
		.help = "get or set the network join mode (0 = ABP, 1 = OTAA)",
		.allowed_operations = RZI_AT_ALLOW_READ | RZI_AT_ALLOW_WRITE,
		.handler = handle_njm,
	},
	{
		.name = RZI_ATCMD_NJS,
		.help = "get the join status (0 = not joined, 1 = joined)",
		.allowed_operations = RZI_AT_ALLOW_READ,
		.handler = handle_njs,
	},
	{
		.name = RZI_ATCMD_CFM,
		.help = "get or set the confirmation mode (0 = OFF, 1 = ON)",
		.allowed_operations = RZI_AT_ALLOW_READ | RZI_AT_ALLOW_WRITE,
		.handler = handle_cfm,
	},
	{
		.name = RZI_ATCMD_CFS,
		.help = "get the confirmation status of the last AT+SEND (0 = failure, 1 = "
			"success)",
		.allowed_operations = RZI_AT_ALLOW_READ,
		.handler = handle_cfs,
	},
	{
		.name = RZI_ATCMD_JOIN,
		.help = "join network",
		.allowed_operations = RZI_AT_ALLOW_RUN | RZI_AT_ALLOW_READ | RZI_AT_ALLOW_WRITE,
		.handler = handle_join,
	},
	{
		.name = "SEND",
		.help = "send data along with the application port",
		.allowed_operations = RZI_AT_ALLOW_WRITE,
		.handler = handle_send,
	},
	{
		.name = RZI_ATCMD_RECV,
		.help = "print the last received data in hex format",
		.allowed_operations = RZI_AT_ALLOW_READ,
		.handler = handle_recv,
	},
	{
		.name = RZI_ATCMD_RETY,
		.help = "get or set the number of retransmission of confirm packet data",
		.allowed_operations = RZI_AT_ALLOW_READ | RZI_AT_ALLOW_WRITE,
		.handler = handle_rety,
	},
	{
		.name = "LPSEND",
		.help = "send long packet data (max 242 bytes in this implementation)",
		.allowed_operations = RZI_AT_ALLOW_WRITE,
		.handler = handle_lpsend,
	},
};

const struct rzi_at_lorawan_command_group rzi_at_lorawan_join_send_group = {
	.commands = commands,
	.count = ARRAY_SIZE(commands),
};
