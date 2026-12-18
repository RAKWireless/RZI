/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief AT command registration, dispatch and package lifecycle hooks.
 */

#include <string.h>

#include <zephyr/kernel.h>

#include "at_priv.h"

/* Startup and built-in groups stay fixed once the AT thread starts. */
static struct rzi_at_command_group application_group;

static const struct rzi_at_command_group *const fixed_groups[] = {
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

/*
 * The lock protects group changes and the single AT thread's borrowed references.
 * Handlers and transport writes run unlocked. During AT? the listed prefix stays
 * in place, but modules can still append new groups.
 */
static K_MUTEX_DEFINE(registry_lock);
static struct rzi_at_command_group registered_groups[CONFIG_RZI_AT_MAX_COMMAND_GROUPS];
static size_t registered_count;
static size_t listed_count;
static const struct rzi_at_command *active_commands;

/* Restore the working mode before either radio package initializes. */
static const struct rzi_at_extension *const extensions[] = {
	&rzi_at_system_extension,
#if defined(CONFIG_RZI_AT_COMMAND_LORAWAN) || defined(CONFIG_RZI_AT_COMMAND_LORA)
	&rzi_at_network_mode_extension,
#endif
#if defined(CONFIG_RZI_AT_COMMAND_LORA)
	&rzi_at_lora_extension,
#endif
#if defined(CONFIG_RZI_AT_COMMAND_LORAWAN)
	/* Subscribe last so a failed earlier extension can be retried. */
	&rzi_at_lorawan_extension,
#endif
};

static const struct rzi_at_command *find_in_group(const struct rzi_at_command_group *group,
						  const char *name)
{
	for (size_t i = 0; i < group->count; ++i) {
		if (strcmp(name, group->commands[i].name) == 0) {
			return &group->commands[i];
		}
	}
	return NULL;
}

static const struct rzi_at_command *find_fixed_command(const char *name)
{
	for (size_t i = 0; i < ARRAY_SIZE(fixed_groups); ++i) {
		const struct rzi_at_command *cmd = find_in_group(fixed_groups[i], name);

		if (cmd != NULL) {
			return cmd;
		}
	}
	return NULL;
}

static const struct rzi_at_command *find_registered_command(const char *name,
							    const struct rzi_at_command **owner)
{
	for (size_t i = 0; i < registered_count; ++i) {
		const struct rzi_at_command *cmd = find_in_group(&registered_groups[i], name);

		if (cmd != NULL) {
			if (owner != NULL) {
				*owner = registered_groups[i].commands;
			}
			return cmd;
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
	for (size_t i = 0; i < ARRAY_SIZE(fixed_groups); ++i) {
		const struct rzi_at_command_group *group = fixed_groups[i];

		for (size_t j = 0; j < group->count; ++j) {
			const struct rzi_at_command *cmd = &group->commands[j];

			__ASSERT(valid_name(cmd->name) && cmd->handler,
				 "Invalid built-in AT command");
			__ASSERT(find_fixed_command(cmd->name) == cmd, "Duplicate AT+%s",
				 cmd->name);
		}
	}
#endif
}

/* Validate the entire array under registry_lock before publishing any entry. */
static int validate_commands(const struct rzi_at_command *commands, size_t count)
{
	for (size_t i = 0; i < count; ++i) {
		if (!valid_name(commands[i].name) || commands[i].handler == NULL) {
			return -RZI_ERR_INVALID;
		}
		if (find_fixed_command(commands[i].name) != NULL ||
		    find_registered_command(commands[i].name, NULL) != NULL) {
			return -RZI_ERR_ALREADY;
		}
		for (size_t j = 0; j < i; ++j) {
			if (strcmp(commands[i].name, commands[j].name) == 0) {
				return -RZI_ERR_ALREADY;
			}
		}
	}

	return 0;
}

int rzi_at_register_commands(const struct rzi_at_command *commands, size_t count)
{
	int rc;

	if (k_is_in_isr()) {
		return -RZI_ERR_ISR;
	}
	if (commands == NULL || count == 0U) {
		return -RZI_ERR_INVALID;
	}

	k_mutex_lock(&registry_lock, K_FOREVER);
	rc = validate_commands(commands, count);
	if (rc == 0) {
		if (registered_count == ARRAY_SIZE(registered_groups)) {
			rc = -RZI_ERR_NO_RESOURCE;
		} else {
			registered_groups[registered_count++] = (struct rzi_at_command_group){
				.commands = commands,
				.count = count,
			};
		}
	}
	k_mutex_unlock(&registry_lock);
	return rc;
}

int rzi_at_unregister_commands(const struct rzi_at_command *commands)
{
	int rc = -RZI_ERR_NOT_FOUND;

	if (k_is_in_isr()) {
		return -RZI_ERR_ISR;
	}
	if (commands == NULL) {
		return -RZI_ERR_INVALID;
	}

	k_mutex_lock(&registry_lock, K_FOREVER);
	for (size_t i = 0; i < registered_count; ++i) {
		if (registered_groups[i].commands != commands) {
			continue;
		}
		if (commands == active_commands || i < listed_count) {
			rc = -RZI_ERR_BUSY;
			break;
		}
		registered_count--;
		memmove(&registered_groups[i], &registered_groups[i + 1],
			(registered_count - i) * sizeof(registered_groups[0]));
		rc = 0;
		break;
	}
	k_mutex_unlock(&registry_lock);
	return rc;
}

int rzi_at_registry_init(const struct rzi_at_command *commands, size_t count)
{
	int rc;

	if (commands == NULL && count != 0U) {
		return -RZI_ERR_INVALID;
	}
	check_builtin_commands();
	k_mutex_lock(&registry_lock, K_FOREVER);
	rc = validate_commands(commands, count);
	if (rc == 0) {
		application_group =
			(struct rzi_at_command_group){.commands = commands, .count = count};
	}
	k_mutex_unlock(&registry_lock);
	if (rc != 0) {
		return rc;
	}

	for (size_t i = 0; i < ARRAY_SIZE(extensions); ++i) {
		if (extensions[i]->init != NULL) {
			rc = extensions[i]->init();
			if (rc != 0) {
				k_mutex_lock(&registry_lock, K_FOREVER);
				application_group = (struct rzi_at_command_group){0};
				k_mutex_unlock(&registry_lock);
				return rc;
			}
		}
	}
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

static int execute_command(const struct rzi_at_command *command, enum rzi_at_operation operation,
			   const char *argument)
{
	struct rzi_at_request request = {
		.operation = operation,
		.argument = argument,
	};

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

int rzi_at_dispatch(const char *name, enum rzi_at_operation operation, const char *argument)
{
	const struct rzi_at_command *command = find_fixed_command(name);
	int rc;

	if (command != NULL) {
		return execute_command(command, operation, argument);
	}

	k_mutex_lock(&registry_lock, K_FOREVER);
	command = find_registered_command(name, &active_commands);
	k_mutex_unlock(&registry_lock);
	if (command == NULL) {
		return -RZI_ERR_NOT_FOUND;
	}

	rc = execute_command(command, operation, argument);
	k_mutex_lock(&registry_lock, K_FOREVER);
	active_commands = NULL;
	k_mutex_unlock(&registry_lock);
	return rc;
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
	for (size_t i = 0; i < ARRAY_SIZE(fixed_groups); ++i) {
		rc = write_group_help(fixed_groups[i]);
		if (rc != 0) {
			return rc;
		}
	}

	k_mutex_lock(&registry_lock, K_FOREVER);
	listed_count = registered_count;
	k_mutex_unlock(&registry_lock);
	for (size_t i = 0; i < listed_count; ++i) {
		rc = write_group_help(&registered_groups[i]);
		if (rc != 0) {
			break;
		}
	}
	k_mutex_lock(&registry_lock, K_FOREVER);
	listed_count = 0;
	k_mutex_unlock(&registry_lock);
	return rc != 0 ? rc : rzi_at_respond_status(RZI_AT_STATUS_OK);
}
