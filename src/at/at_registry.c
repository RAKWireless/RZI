/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Static AT command groups and package lifecycle hooks.
 */

#include <string.h>

#include <zephyr/kernel.h>

#include "at_priv.h"

/* The application lends one array. Built-in descriptors stay in flash. */
static struct rzi_at_command_group application_group;

/* Lookup and AT? share the original application-first command order. */
static const struct rzi_at_command_group *const command_groups[] = {
	&application_group,
	&rzi_at_system_group,
#if defined(CONFIG_RZI_AT_COMMAND_LORAWAN) || defined(CONFIG_RZI_AT_COMMAND_LORA)
	&rzi_at_network_mode_group,
#endif
#if defined(CONFIG_RZI_AT_COMMAND_LORAWAN)
	&rzi_at_lorawan_key_id_group,
	&rzi_at_lorawan_join_send_group,
	&rzi_at_lorawan_network_management_group,
	&rzi_at_lorawan_supplementary_group,
	&rzi_at_lorawan_information_group,
	&rzi_at_lorawan_class_b_group,
	&rzi_at_lorawan_multicast_group,
	&rzi_at_lorawan_certification_group,
#endif
#if defined(CONFIG_RZI_AT_COMMAND_LORA)
	&rzi_at_lora_p2p_group,
	&rzi_at_lora_test_group,
#endif
};

/* Restore the working mode before either radio package initializes. */
static const struct rzi_at_extension *const extensions[] = {
	&rzi_at_system_extension,
#if defined(CONFIG_RZI_AT_COMMAND_LORAWAN) || defined(CONFIG_RZI_AT_COMMAND_LORA)
	&rzi_at_network_mode_extension,
#endif
#if defined(CONFIG_RZI_AT_COMMAND_LORAWAN)
	&rzi_at_lorawan_extension,
#endif
#if defined(CONFIG_RZI_AT_COMMAND_LORA)
	&rzi_at_lora_extension,
#endif
};

static const struct rzi_at_command *find_command(const char *name)
{
	for (size_t i = 0; i < ARRAY_SIZE(command_groups); ++i) {
		const struct rzi_at_command_group *group = command_groups[i];

		for (size_t j = 0; j < group->count; ++j) {
			if (strcmp(name, group->commands[j].name) == 0) {
				return &group->commands[j];
			}
		}
	}
	return NULL;
}

static bool valid_name(const char *name)
{
	if (name == NULL || name[0] == '\0') {
		return false;
	}
	for (const char *p = name; *p != '\0'; ++p) {
		if (!((*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_')) {
			return false;
		}
	}
	return true;
}

/* Check built-ins in debug and test builds without scanning them on production boot. */
static void check_builtin_commands(void)
{
#if defined(CONFIG_ASSERT)
	for (size_t i = 0; i < ARRAY_SIZE(command_groups); ++i) {
		const struct rzi_at_command_group *group = command_groups[i];

		for (size_t j = 0; j < group->count; ++j) {
			const struct rzi_at_command *cmd = &group->commands[j];

			__ASSERT(valid_name(cmd->name) && cmd->handler,
				 "Invalid built-in AT command");
			__ASSERT(find_command(cmd->name) == cmd, "Duplicate AT+%s", cmd->name);
		}
	}
#endif
}

int rzi_at_registry_init(const struct rzi_at_command *commands, size_t count)
{
	if (commands == NULL && count != 0U) {
		return -RZI_ERR_INVALID;
	}
	check_builtin_commands();
	for (size_t i = 0; i < count; ++i) {
		if (!valid_name(commands[i].name) || commands[i].handler == NULL) {
			return -RZI_ERR_INVALID;
		}
		if (find_command(commands[i].name) != NULL) {
			return -RZI_ERR_ALREADY;
		}
		for (size_t j = 0; j < i; ++j) {
			if (strcmp(commands[i].name, commands[j].name) == 0) {
				return -RZI_ERR_ALREADY;
			}
		}
	}

	for (size_t i = 0; i < ARRAY_SIZE(extensions); ++i) {
		if (extensions[i]->init != NULL) {
			int rc = extensions[i]->init();

			if (rc != 0) {
				return rc;
			}
		}
	}
	application_group = (struct rzi_at_command_group){.commands = commands, .count = count};
	return 0;
}

void rzi_at_registry_process_extensions(void)
{
	for (size_t i = 0; i < ARRAY_SIZE(extensions); ++i) {
		if (extensions[i]->process != NULL) {
			extensions[i]->process();
		}
	}
}

int rzi_at_registry_factory_reset(void)
{
	int result = 0;

	for (size_t i = 0; i < ARRAY_SIZE(extensions); ++i) {
		if (extensions[i]->factory_reset != NULL) {
			int rc = extensions[i]->factory_reset();

			if (rc != 0 && result == 0) {
				result = rc;
			}
		}
	}
	return result;
}

int rzi_at_dispatch(const char *name, enum rzi_at_operation operation, const char *argument)
{
	const struct rzi_at_command *command = find_command(name);
	struct rzi_at_request request = {
		.operation = operation,
		.argument = argument,
	};

	if (command == NULL) {
		return -RZI_ERR_NOT_FOUND;
	}
	if (operation == RZI_AT_OP_HELP) {
		return command->help == NULL
			       ? -RZI_ERR_NOT_SUPPORTED
			       : rzi_at_respond_value("AT+%s: %s", command->name, command->help);
	}
	if ((command->allowed_operations & (1U << operation)) == 0U) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	return command->handler(&request, command->user_data);
}

static int write_group_help(const struct rzi_at_command_group *group)
{
	char line[160];

	for (size_t i = 0; i < group->count; ++i) {
		const struct rzi_at_command *command = &group->commands[i];
		int n;
		int rc;

		if (command->help == NULL) {
			continue;
		}
		n = snprintk(line, sizeof(line), "AT+%s: %s\r\n", command->name, command->help);
		if (n < 0 || n >= (int)sizeof(line)) {
			return -RZI_ERR_OVERFLOW;
		}
		rc = rzi_at_write_raw(line);
		if (rc != 0) {
			return rc;
		}
	}
	return 0;
}

int rzi_at_registry_write_all_help(void)
{
	int rc;

	rc = rzi_at_write_raw(
		"\r\nAT+<CMD>?: help on <CMD>\r\nAT+<CMD>: run <CMD>\r\nAT+<CMD>=<value>: set the "
		"value\r\nAT+<CMD>=?: get the value\r\n");
	if (rc != 0) {
		return rc;
	}
	for (size_t i = 0; i < ARRAY_SIZE(command_groups); ++i) {
		rc = write_group_help(command_groups[i]);
		if (rc != 0) {
			return rc;
		}
	}
	return rzi_at_respond_status(RZI_AT_STATUS_OK);
}
