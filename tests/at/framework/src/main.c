/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <string.h>
#include <sys/types.h>

#include <zephyr/irq_offload.h>
#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

#include <rzi/init.h>
#include <rzi/version.h>
#include <rzi/at/at.h>
#include "../../../../src/at/at_priv.h"
#include "../../../../src/boot/boot_version.h"
#if defined(CONFIG_RZI_AT_NVM)
#include <rzi/storage/storage.h>
#endif
#if defined(CONFIG_RZI_POWER)
#include <rzi/power/power.h>
#ifdef CONFIG_PM
#include <zephyr/pm/pm.h>
#endif
#endif

#define RZI_ATCMD_CUSTOM "CUSTOM"

K_SEM_DEFINE(response_ready, 0, 16);
K_MUTEX_DEFINE(output_lock);

static char output[8192];
static size_t output_size;
static char last_argument[32];
static K_SEM_DEFINE(group_in_use, 0, 1);
static K_SEM_DEFINE(resume_group, 0, 1);

static int wait_for_unregister_attempt(void)
{
	k_sem_give(&group_in_use);
	return k_sem_take(&resume_group, K_SECONDS(1)) == 0 ? 0 : -RZI_ERR_TIMEOUT;
}

static int io_write(const uint8_t *data, size_t size, void *user_data)
{
	static const char hold_help[] = "AT+HOLD: wait\r\n";
	const size_t hold_len = sizeof(hold_help) - 1;
	bool hold;

	ARG_UNUSED(user_data);

	k_mutex_lock(&output_lock, K_FOREVER);
	if (output_size + size >= sizeof(output)) {
		k_mutex_unlock(&output_lock);
		return -RZI_ERR_OVERFLOW;
	}
	memcpy(output + output_size, data, size);
	output_size += size;
	output[output_size] = '\0';
	/* A help line can arrive in several writes. */
	hold = output_size >= hold_len &&
	       memcmp(output + output_size - hold_len, hold_help, hold_len) == 0;
	k_mutex_unlock(&output_lock);
	if (hold) {
		return wait_for_unregister_attempt();
	}
	k_sem_give(&response_ready);
	return 0;
}

static int custom_handler(const struct rzi_at_request *request, void *user_data)
{
	ARG_UNUSED(user_data);
	if (request->operation == RZI_AT_OP_WRITE) {
		strncpy(last_argument, request->argument, sizeof(last_argument) - 1U);
		last_argument[sizeof(last_argument) - 1U] = '\0';
		if (strcmp(request->argument, "LARGE") == 0) {
			return -RZI_ERR_TOO_LARGE;
		}
		if (strcmp(request->argument, "OVER") == 0) {
			return -RZI_ERR_OVERFLOW;
		}
		return rzi_at_respond_status(RZI_AT_STATUS_OK);
	}
	return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_CUSTOM, "value"));
}

static int handle_deferred(const struct rzi_at_request *request, void *user_data);

static const struct rzi_at_command custom_commands[] = {
	{
		.name = RZI_ATCMD_CUSTOM,
		.help = "test command",
		.allowed_operations = RZI_AT_ALLOW_READ | RZI_AT_ALLOW_WRITE,
		.handler = custom_handler,
	},
	{
		.name = "DEFERRED",
		.allowed_operations = RZI_AT_ALLOW_RUN,
		.handler = handle_deferred,
	},
};

static const struct rzi_at_command module_commands[] = {
	{
		.name = "EXTRA",
		.help = "module command",
		.allowed_operations = RZI_AT_ALLOW_WRITE,
		.handler = custom_handler,
	},
	{
		.name = "EXTRA_2",
		.help = "second command",
		.allowed_operations = RZI_AT_ALLOW_WRITE,
		.handler = custom_handler,
	},
};

static void reset_output(void)
{
	k_mutex_lock(&output_lock, K_FOREVER);
	output_size = 0;
	output[0] = '\0';
	k_mutex_unlock(&output_lock);
	k_sem_reset(&response_ready);
}

static void send_command(const char *command)
{
	reset_output();
	zassert_ok(rzi_at_receive((const uint8_t *)command, strlen(command)));
	zassert_ok(k_sem_take(&response_ready, K_SECONDS(1)));
}

static void send_command_until(const char *command, const char *expected)
{
	int64_t deadline = k_uptime_get() + 1000;

	reset_output();
	zassert_ok(rzi_at_receive((const uint8_t *)command, strlen(command)));
	for (;;) {
		bool found;
		int64_t remaining = deadline - k_uptime_get();

		zassert_true(remaining > 0);
		zassert_ok(k_sem_take(&response_ready, K_MSEC(remaining)));
		k_mutex_lock(&output_lock, K_FOREVER);
		found = strstr(output, expected) != NULL;
		k_mutex_unlock(&output_lock);
		if (found) {
			return;
		}
	}
}

static K_SEM_DEFINE(startup_processed, 0, 1);

static void *setup(void)
{
	static const struct rzi_at_io io = {
		.write = io_write,
	};

	struct rzi_at_command invalid[] = {custom_commands[0], custom_commands[0]};

	zassert_ok(rzi_init());
	zassert_ok(rzi_at_register_commands(module_commands, ARRAY_SIZE(module_commands)));
	zassert_ok(rzi_at_unregister_commands(module_commands));
	zassert_ok(rzi_at_register_commands(module_commands, ARRAY_SIZE(module_commands)));
	/* Failed validation must leave the service available for another attempt. */
	zassert_equal(rzi_at_init(&io, module_commands, ARRAY_SIZE(module_commands)),
		      -RZI_ERR_ALREADY);
	zassert_equal(rzi_at_init(&io, NULL, 1), -RZI_ERR_INVALID);
	zassert_equal(rzi_at_init(&io, invalid, ARRAY_SIZE(invalid)), -RZI_ERR_ALREADY);
	invalid[1].name = "VER";
	zassert_equal(rzi_at_init(&io, invalid, ARRAY_SIZE(invalid)), -RZI_ERR_ALREADY);
	invalid[1].name = "lowercase";
	zassert_equal(rzi_at_init(&io, invalid, ARRAY_SIZE(invalid)), -RZI_ERR_INVALID);
	invalid[1].name = "NO_HANDLER";
	invalid[1].handler = NULL;
	zassert_equal(rzi_at_init(&io, invalid, ARRAY_SIZE(invalid)), -RZI_ERR_INVALID);

	zassert_ok(rzi_at_init(&io, custom_commands, ARRAY_SIZE(custom_commands)));
	zassert_equal(rzi_at_init(&io, NULL, 0), -RZI_ERR_ALREADY);
	zassert_ok(k_sem_take(&startup_processed, K_SECONDS(1)),
		   "Extensions must run before the first serial input");
	send_command_until("AT+EXTRA?\r", "AT+EXTRA: module command\r\nOK\r\n");
	send_command_until("AT\r", "\r\nOK\r\n");
	zassert_ok(rzi_at_unregister_commands(module_commands));
#if defined(CONFIG_RZI_POWER)
	/* Read native PM support before any test takes a runtime-switch lock. */
	send_command_until("AT+LPM=?\r",
			   IS_ENABLED(CONFIG_PM) ? "AT+LPM=1\r\nOK\r\n" : "AT+LPM=0\r\nOK\r\n");
#endif
	return NULL;
}

ZTEST(rzi_at_framework, test_attention_and_crlf)
{
	send_command("AT\r\n");
	zassert_equal(strcmp(output, "\r\nOK\r\n"), 0);
}

ZTEST(rzi_at_framework, test_boot_requires_serial_recovery)
{
	send_command_until("AT+DFU\r", "\r\nAT_ERROR\r\n");
	send_command_until("AT+BOOT=?\r", "\r\nAT_ERROR\r\n");
	send_command_until("AT+BOOT=1\r", "\r\nAT_ERROR\r\n");
#if defined(CONFIG_RZI_AT_DFU)
	send_command_until("AT+BOOT?\r", "AT+BOOT: reboot into MCUboot serial recovery\r\nOK\r\n");
#else
	send_command_until("AT+BOOT?\r", "\r\nAT_ERROR\r\n");
	send_command_until("AT+BOOT\r", "\r\nAT_ERROR\r\n");
#endif
	rzi_at_set_locked(true);
	send_command_until("AT+BOOT\r", "\r\nAT_ERROR\r\n");
}

#if defined(CONFIG_RZI_AT_UID)
static ssize_t uid_result;

ssize_t __wrap_z_impl_hwinfo_get_device_id(uint8_t *buffer, size_t length)
{
	static const uint8_t uid[] = {
		0x00, 0x01, 0xab, 0xcd, 0x12, 0x34, 0x56, 0x78, 0x90, 0xef, 0x00, 0xff,
	};

	if (uid_result < 0) {
		return uid_result;
	}
	size_t count = MIN(sizeof(uid), MIN(length, (size_t)uid_result));

	memcpy(buffer, uid, count);
	return count;
}
#endif

ZTEST(rzi_at_framework, test_uid_query)
{
#if defined(CONFIG_RZI_AT_UID)
	uid_result = CONFIG_RZI_AT_UID_SIZE;
	send_command("AT+UID=?\r");
#if CONFIG_RZI_AT_UID_SIZE == 8
	zassert_str_equal(output, "\r\nAT+UID=0001abcd12345678\r\nOK\r\n");
#else
	zassert_str_equal(output, "\r\nAT+UID=0001abcd1234567890ef00ff\r\nOK\r\n");
#endif
	send_command_until("AT+UID\r", "\r\nAT_PARAM_ERROR\r\n");
	send_command_until("AT+UID=1\r", "\r\nAT_PARAM_ERROR\r\n");
	send_command_until("AT?\r", "\r\nOK\r\n");
	zassert_is_null(strstr(output, "AT+UID"));

	uid_result = CONFIG_RZI_AT_UID_SIZE - 4;
	send_command_until("AT+UID=?\r", "\r\nAT_ERROR\r\n");
	uid_result = -EIO;
	send_command_until("AT+UID=?\r", "\r\nAT_ERROR\r\n");
#else
	send_command_until("AT+UID=?\r", "\r\nAT_ERROR\r\n");
#endif
}

/* Zephyr binary descriptors from a simulated MCUboot image. */
static uint8_t boot_descriptors[] = {
	0x46, 0x60, 0xa4, 0x7e, 0x5a, 0x3e, 0x86, 0xb9, 0x00, 0x18, 0x06, 0x00,
	'2',  '.',  '5',  '.',  '0',  0,    0,    0,    0xff, 0xff, 0x00, 0x00,
};

const char *__wrap_rzi_boot_version_get(void)
{
	return rzi_boot_version_parse(boot_descriptors, sizeof(boot_descriptors));
}

ZTEST(rzi_at_framework, test_installed_boot_version)
{
	send_command_until("AT+BOOTVER=?\r", "\r\nAT+BOOTVER=2.5.0\r\nOK\r\n");
	memcpy(boot_descriptors + 12, "2.4.1", 6);
	send_command_until("AT+BOOTVER=?\r", "\r\nAT+BOOTVER=2.4.1\r\nOK\r\n");
	memcpy(boot_descriptors + 12, "2.5.0", 6);
	boot_descriptors[0] = 0;
	send_command_until("AT+BOOTVER=?\r", "\r\nAT_ERROR\r\n");
	boot_descriptors[0] = 0x46;
	send_command_until("AT+BOOTVER=1\r", "\r\nAT_ERROR\r\n");
}

ZTEST(rzi_at_framework, test_invalid_boot_version)
{
	uint8_t data[sizeof(boot_descriptors)];

	memcpy(data, boot_descriptors, sizeof(data));
	zassert_is_null(rzi_boot_version_parse(data, 7));
	zassert_is_null(rzi_boot_version_parse(data, 17));
	data[17] = 'x';
	zassert_is_null(rzi_boot_version_parse(data, sizeof(data)));
	data[17] = 0;
	data[12] = '\r';
	zassert_is_null(rzi_boot_version_parse(data, sizeof(data)));
	data[12] = '2';
	data[9] = 0x19;
	zassert_is_null(rzi_boot_version_parse(data, sizeof(data)));
}

ZTEST(rzi_at_framework, test_debug_legacy_operations)
{
	send_command_until("AT+DEBUG\r", " locked=0 echo=0\r\nOK\r\n");
	send_command_until("AT+DEBUG=?\r", "\r\nAT_ERROR\r\n");
	send_command_until("AT+DEBUG=1\r", "\r\nAT_ERROR\r\n");
}

ZTEST(rzi_at_framework, test_command_name_is_case_insensitive)
{
	send_command("at+ver=?\r");
	zassert_not_null(strstr(output, "AT+VER=RZI_" RZI_VERSION_STRING "_" CONFIG_BOARD));
}

ZTEST(rzi_at_framework, test_factory_serial_hidden_but_readable)
{
	send_command_until("AT?\r", "\r\nOK\r\n");
	zassert_not_null(strstr(output, "AT+SN: "));
	zassert_is_null(strstr(output, "AT+FSN"));
	send_command_until("AT+FSN?\r", "\r\nAT_ERROR\r\n");
	send_command_until("AT+FSN=?\r", "\r\nOK\r\n");
	zassert_not_null(strstr(output, "\r\nAT+FSN="));
}

ZTEST(rzi_at_framework, test_application_commands_and_help)
{
	send_command_until("AT+CUSTOM=?\r", "AT+CUSTOM=value\r\nOK\r\n");
	send_command_until("AT+CUSTOM?\r", "AT+CUSTOM: test command\r\nOK\r\n");
	send_command_until("AT?\r", "\r\nOK\r\n");
	const char *custom = strstr(output, "AT+CUSTOM: test command\r\n");
	const char *builtin = strstr(output, "AT+VER: ");

	zassert_not_null(custom);
	zassert_not_null(builtin);
	zassert_true(custom < builtin);
	zassert_is_null(strstr(custom + 1, "AT+CUSTOM: "));
	zassert_is_null(strstr(output, "AT+DEFERRED: "));
#if defined(CONFIG_RZI_AT_COMMAND_LORA)
	zassert_not_null(strstr(output, "AT+NWM: "));
	zassert_not_null(strstr(output, "AT+P2P: "));
#endif
}

ZTEST(rzi_at_framework, test_register_and_unregister_group)
{
	zassert_ok(rzi_at_register_commands(module_commands, ARRAY_SIZE(module_commands)));
	zassert_equal(rzi_at_unregister_commands(&module_commands[1]), -RZI_ERR_NOT_FOUND);
	send_command_until("at+extra_2=Mixed\r", "\r\nOK\r\n");
	zassert_equal(strcmp(last_argument, "Mixed"), 0);
	send_command_until("AT?\r", "\r\nOK\r\n");
	zassert_not_null(strstr(output, "AT+EXTRA: module command\r\n"));
	zassert_not_null(strstr(output, "AT+EXTRA_2: second command\r\n"));

	zassert_ok(rzi_at_unregister_commands(module_commands));
	zassert_equal(rzi_at_unregister_commands(module_commands), -RZI_ERR_NOT_FOUND);
	send_command_until("AT+EXTRA?\r", "\r\nAT_ERROR\r\n");
	send_command_until("AT+EXTRA_2=X\r", "\r\nAT_ERROR\r\n");
	send_command_until("AT?\r", "\r\nOK\r\n");
	zassert_is_null(strstr(output, "AT+EXTRA"));
	zassert_not_null(strstr(output, "AT+CUSTOM: "));
	zassert_ok(rzi_at_register_commands(module_commands, ARRAY_SIZE(module_commands)));
	zassert_ok(rzi_at_unregister_commands(module_commands));
}

ZTEST(rzi_at_framework, test_group_validation_is_atomic)
{
	struct rzi_at_command group[] = {module_commands[0], module_commands[0]};

	zassert_equal(rzi_at_register_commands(NULL, 1), -RZI_ERR_INVALID);
	zassert_equal(rzi_at_register_commands(group, 0), -RZI_ERR_INVALID);
	zassert_equal(rzi_at_unregister_commands(NULL), -RZI_ERR_INVALID);
	zassert_equal(rzi_at_unregister_commands(custom_commands), -RZI_ERR_NOT_FOUND);
	zassert_equal(rzi_at_register_commands(group, 2), -RZI_ERR_ALREADY);
	group[1].name = "VER";
	zassert_equal(rzi_at_register_commands(group, 2), -RZI_ERR_ALREADY);
	group[1].name = "CUSTOM";
	zassert_equal(rzi_at_register_commands(group, 2), -RZI_ERR_ALREADY);
	group[1].name = "bad";
	zassert_equal(rzi_at_register_commands(group, 2), -RZI_ERR_INVALID);
	group[1].name = "MISSING";
	group[1].handler = NULL;
	zassert_equal(rzi_at_register_commands(group, 2), -RZI_ERR_INVALID);
	zassert_ok(rzi_at_register_commands(module_commands, ARRAY_SIZE(module_commands)));
	zassert_equal(rzi_at_register_commands(module_commands, 1), -RZI_ERR_ALREADY);
	zassert_ok(rzi_at_unregister_commands(module_commands));
}

ZTEST(rzi_at_framework, test_group_capacity_and_slot_reuse)
{
	static struct rzi_at_command groups[CONFIG_RZI_AT_MAX_COMMAND_GROUPS + 1];
	static char names[ARRAY_SIZE(groups)][12];
	const size_t limit = CONFIG_RZI_AT_MAX_COMMAND_GROUPS;

	for (size_t i = 0; i <= limit; ++i) {
		snprintk(names[i], sizeof(names[i]), "SLOT%zu", i);
		groups[i].name = names[i];
		groups[i].handler = custom_handler;
	}
	for (size_t i = 0; i < limit; ++i) {
		zassert_ok(rzi_at_register_commands(&groups[i], 1));
	}
	zassert_equal(rzi_at_register_commands(&groups[limit], 1), -RZI_ERR_NO_RESOURCE);
	zassert_ok(rzi_at_unregister_commands(&groups[0]));
	zassert_ok(rzi_at_register_commands(&groups[limit], 1));
	for (size_t i = 1; i <= limit; ++i) {
		zassert_ok(rzi_at_unregister_commands(&groups[i]));
	}
}

static int handle_hold(const struct rzi_at_request *request, void *user_data)
{
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	return wait_for_unregister_attempt();
}

ZTEST(rzi_at_framework, test_unregister_busy_during_handler_and_listing)
{
	static const struct rzi_at_command group[] = {
		{.name = "HOLD",
		 .help = "wait",
		 .allowed_operations = RZI_AT_ALLOW_RUN,
		 .handler = handle_hold},
	};
	const char *const requests[] = {"AT+HOLD\r", "AT?\r"};

	zassert_ok(rzi_at_register_commands(group, ARRAY_SIZE(group)));
	for (size_t i = 0; i < ARRAY_SIZE(requests); ++i) {
		reset_output();
		zassert_ok(rzi_at_receive((const uint8_t *)requests[i], strlen(requests[i])));
		zassert_ok(k_sem_take(&group_in_use, K_SECONDS(1)));
		int rc = rzi_at_unregister_commands(group);

		k_sem_give(&resume_group);
		zassert_equal(rc, -RZI_ERR_BUSY);
		/* A later reply proves the AT thread has released the group. */
		send_command_until("AT+CUSTOM=?\r", "AT+CUSTOM=value\r\nOK\r\n");
	}
	zassert_ok(rzi_at_unregister_commands(group));
}

static void registry_from_isr(const void *arg)
{
	ARG_UNUSED(arg);
	zassert_equal(rzi_at_register_commands(module_commands, 1), -RZI_ERR_ISR);
	zassert_equal(rzi_at_unregister_commands(module_commands), -RZI_ERR_ISR);
}

ZTEST(rzi_at_framework, test_registry_rejects_isr)
{
	irq_offload(registry_from_isr, NULL);
}

ZTEST(rzi_at_framework, test_argument_case_is_preserved)
{
	send_command("AT+CUSTOM=AbCd12\r");
	zassert_equal(strcmp(last_argument, "AbCd12"), 0);
	zassert_not_null(strstr(output, "\r\nOK\r\n"));
}

ZTEST(rzi_at_framework, test_size_errors_map_to_rui3_overflow)
{
	send_command_until("AT+CUSTOM=LARGE\r", "\r\nAT_TEST_PARAM_OVERFLOW\r\n");
	send_command_until("AT+CUSTOM=OVER\r", "\r\nAT_TEST_PARAM_OVERFLOW\r\n");
}

ZTEST(rzi_at_framework, test_operation_validation)
{
	send_command("AT+CUSTOM\r");
	zassert_not_null(strstr(output, "\r\nAT_ERROR\r\n"));
}

#if defined(CONFIG_PM) && defined(CONFIG_RZI_POWER)
/* Test states are lockable but are not assigned to a CPU. */
void pm_state_set(enum pm_state state, uint8_t substate_id)
{
	ARG_UNUSED(state);
	ARG_UNUSED(substate_id);
	zassert_unreachable("No CPU PM states are assigned in this test");
}

void pm_state_exit_post_ops(enum pm_state state, uint8_t substate_id)
{
	ARG_UNUSED(state);
	ARG_UNUSED(substate_id);
	zassert_unreachable("No CPU PM states are assigned in this test");
}

ZTEST(rzi_at_framework, test_lpm_query_tracks_api_switch)
{
	zassert_ok(rzi_power_set_pm_enabled(false));
	send_command_until("AT+LPM=?\r", "AT+LPM=0\r\nOK\r\n");
	zassert_ok(rzi_power_set_pm_enabled(true));
	send_command_until("AT+LPM=?\r", "AT+LPM=1\r\nOK\r\n");
	zassert_ok(rzi_power_lock_get(RZI_POWER_LOCK_APP));
	send_command_until("AT+LPM=?\r", "AT+LPM=1\r\nOK\r\n");
	zassert_ok(rzi_power_lock_put(RZI_POWER_LOCK_APP));
}

ZTEST(rzi_at_framework, test_lpm_write_updates_api_switch)
{
	bool enabled;

	send_command_until("AT+LPM=0\r", "\r\nOK\r\n");
	zassert_ok(rzi_power_get_pm_enabled(&enabled));
	zassert_false(enabled);
	send_command_until("AT+LPM=1\r", "\r\nOK\r\n");
	zassert_ok(rzi_power_get_pm_enabled(&enabled));
	zassert_true(enabled);
	send_command_until("AT+LPM=2\r", "\r\nAT_PARAM_ERROR\r\n");
	send_command_until("AT+LPM=abc\r", "\r\nAT_PARAM_ERROR\r\n");
	zassert_ok(rzi_power_get_pm_enabled(&enabled));
	zassert_true(enabled);
	send_command_until("AT+LPM=?\r", "AT+LPM=1\r\nOK\r\n");
}
#else
ZTEST(rzi_at_framework, test_lpm_without_system_pm)
{
#if defined(CONFIG_RZI_POWER)
	send_command_until("AT+LPM=?\r", "AT+LPM=0\r\nOK\r\n");
#else
	send_command_until("AT+LPM=?\r", "\r\nAT_ERROR\r\n");
#endif
	send_command_until("AT+LPM=0\r", "\r\nAT_ERROR\r\n");
	send_command_until("AT+LPM=1\r", "\r\nAT_ERROR\r\n");
}
#endif

ZTEST(rzi_at_framework, test_system_lock_and_sleep)
{
	send_command_until("AT+PWORD=secret123\r", "AT_PARAM_ERROR");
	send_command_until("AT+PWORD=secret\r", "\r\nOK\r\n");
	send_command_until("AT+LOCK\r", "\r\nOK\r\n");
	send_command_until("AT+VER=?\r", "AT_ERROR");
	send_command_until("AT+PWORD=secret\r", "\r\nOK\r\n");
	send_command_until("AT+VER=?\r", "AT+VER=RZI_");
#if defined(CONFIG_RZI_POWER)
	send_command_until("AT+SLEEP=10\r", "\r\nOK\r\n");
#else
	send_command_until("AT+SLEEP=10\r", "AT_ERROR");
#endif
	send_command_until("AT+BLEMAC=?\r", "AT_ERROR");
}

ZTEST(rzi_at_framework, test_api_lock_hides_password)
{
	bool leaked;

	zassert_ok(rzi_at_set_password("hidden"));
	rzi_at_set_locked(true);
	zassert_true(rzi_at_is_locked());
	send_command_until("AT+VER=?\r", "AT_ERROR");
	send_command_until("AT+PWORD=?\r", "AT_ERROR");
	k_mutex_lock(&output_lock, K_FOREVER);
	leaked = strstr(output, "hidden") != NULL;
	k_mutex_unlock(&output_lock);
	zassert_false(leaked);
	send_command_until("AT+PWORD=hidden\r", "\r\nOK\r\n");
	zassert_false(rzi_at_is_locked());
	send_command_until("AT+PWORD=?\r", "AT+PWORD=hidden");
}

/* AT+PWORD cannot send a '?', so a password that has one could never unlock the port. */
ZTEST(rzi_at_framework, test_password_refuses_question_mark)
{
	static const char *const passwords[] = {"ab?cd", "?abc", "abc?", "?"};

	zassert_ok(rzi_at_set_password("abcd"));
	for (size_t i = 0; i < ARRAY_SIZE(passwords); ++i) {
		zassert_equal(rzi_at_set_password(passwords[i]), -RZI_ERR_INVALID, "%s",
			      passwords[i]);
	}
	send_command_until("AT+PWORD=ab?cd\r", "AT_ERROR");
	send_command_until("AT+PWORD=?\r", "AT+PWORD=abcd\r\n");
	rzi_at_set_locked(true);
	send_command_until("AT+PWORD=ab?cd\r", "AT_ERROR");
	zassert_true(rzi_at_is_locked());
	send_command_until("AT+PWORD=abcd\r", "\r\nOK\r\n");
	zassert_false(rzi_at_is_locked());
}

/*
 * ATZ and ATR themselves are not sent: if this regressed they would reboot or
 * factory-reset the test. Their help forms take the same path through the parser.
 */
ZTEST(rzi_at_framework, test_lock_refuses_bare_commands)
{
	rzi_at_set_locked(true);
	send_command_until("AT\r", "\r\nOK\r\n");
	send_command_until("ATE\r", "AT_ERROR");
	send_command_until("AT?\r", "AT_ERROR");
	send_command_until("ATZ?\r", "AT_ERROR");
	send_command_until("ATR?\r", "AT_ERROR");
	zassert_true(rzi_at_is_locked());
}

ZTEST(rzi_at_framework, test_unprovisioned_serial_number_is_empty)
{
#if defined(CONFIG_RZI_AT_NVM)
	int rc = rzi_storage_delete("rzi", "sn");

	zassert_true(rc == 0 || rc == -RZI_ERR_NOT_FOUND);
	zassert_ok(rzi_at_system_extension.init());
#endif
	send_command_until("AT+SN=?\r", "\r\nAT+SN=\r\nOK\r\n");
	send_command_until("AT+FSN=?\r", "\r\nAT+FSN=\r\nOK\r\n");
}

#if defined(CONFIG_RZI_AT_NVM)
ZTEST(rzi_at_framework, test_serial_number_storage_lengths)
{
	static const char serial[] = "Ab123456789012345Z";
	static const char legacy[17] = "0123456789ABCDEF";
	static const char overlong[] = "Ab123456789012345ZX";

	/* Exercise the same settings load used when the AT service starts. */
	for (size_t size = 18; size <= sizeof(serial); ++size) {
		zassert_ok(rzi_storage_write("rzi", "sn", serial, size));
		zassert_ok(rzi_at_system_extension.init());
		send_command_until("AT+SN=?\r", "\r\nAT+SN=Ab123456789012345Z\r\nOK\r\n");
		send_command_until("AT+FSN=?\r", "\r\nAT+FSN=Ab123456789012345Z\r\nOK\r\n");
	}

	zassert_ok(rzi_storage_write("rzi", "sn", legacy, sizeof(legacy)));
	zassert_ok(rzi_at_system_extension.init());
	send_command_until("AT+SN=?\r", "\r\nAT+SN=0123456789ABCDEF\r\nOK\r\n");
	send_command_until("AT+FSN=?\r", "\r\nAT+FSN=0123456789ABCDEF\r\nOK\r\n");

	zassert_ok(rzi_storage_write("rzi", "sn", overlong, strlen(overlong)));
	zassert_ok(rzi_at_system_extension.init());
	send_command_until("AT+SN=?\r", "\r\nAT+SN=\r\nOK\r\n");
	zassert_ok(rzi_storage_delete("rzi", "sn"));
}

ZTEST(rzi_at_framework, test_alias_still_limited_to_16_characters)
{
	send_command_until("AT+ALIAS=0123456789ABCDEF\r", "\r\nOK\r\n");
	send_command_until("AT+ALIAS=0123456789ABCDEFG\r", "\r\nAT_PARAM_ERROR\r\n");
	zassert_ok(rzi_at_system_extension.init());
	send_command_until("AT+ALIAS=?\r", "\r\nAT+ALIAS=0123456789ABCDEF\r\nOK\r\n");
	zassert_ok(rzi_storage_delete("rzi", "alias"));
}

ZTEST(rzi_at_framework, test_factory_reset_preserves_serial_number)
{
	static const char serial[18] = "Ab123456789012345Z";
	char stored[sizeof(serial)];

	zassert_ok(rzi_storage_write("rzi", "sn", serial, sizeof(serial)));
	zassert_ok(rzi_at_registry_factory_reset());
	zassert_ok(rzi_storage_read("rzi", "sn", stored, sizeof(stored)));
	zassert_mem_equal(stored, serial, sizeof(serial));

	zassert_ok(rzi_at_system_extension.init());
	send_command_until("AT+SN=?\r", "\r\nAT+SN=Ab123456789012345Z\r\nOK\r\n");
	send_command_until("AT+FSN=?\r", "\r\nAT+FSN=Ab123456789012345Z\r\nOK\r\n");
	zassert_ok(rzi_storage_delete("rzi", "sn"));
	zassert_ok(rzi_at_system_extension.init());
}

ZTEST(rzi_at_framework, test_factory_reset_deletes_system_settings)
{
	static const char *const keys[] = {"alias", "pword", "lpm"};
	char value[17] = "x";

	for (size_t i = 0; i < ARRAY_SIZE(keys); ++i) {
		zassert_ok(rzi_storage_write("rzi", keys[i], value, sizeof(value)));
	}
	zassert_ok(rzi_at_registry_factory_reset());
	for (size_t i = 0; i < ARRAY_SIZE(keys); ++i) {
		zassert_equal(rzi_storage_read("rzi", keys[i], value, sizeof(value)),
			      -RZI_ERR_NOT_FOUND, "%s survived the factory reset", keys[i]);
	}
}
#endif

#if defined(CONFIG_RZI_AT_COMMAND_LORA)
ZTEST(rzi_at_framework, test_p2p_and_radio_test_commands)
{
	send_command_until("AT+P2P=868000000:7:0:0:8:14\r", "\r\nOK\r\n");
	send_command_until("AT+PFREQ=?\r", "AT+PFREQ=868000000");
	send_command_until("AT+PSEND=AABB\r", "TXP2P DONE");
	send_command_until("AT+PRECV=1000\r", "RXP2P:");
	send_command_until("AT+TRSSI\r", "\r\nOK\r\n");
	send_command_until("AT+TTX=1\r", "\r\nOK\r\n");
	send_command_until("AT+TOFF\r", "\r\nOK\r\n");
	send_command_until("AT+TTX=4294967296\r", "\r\nAT_PARAM_ERROR\r\n");
	send_command_until("AT+TRX=-1\r", "\r\nAT_PARAM_ERROR\r\n");
	send_command_until("AT+CW=868000000:14:4294967296\r", "\r\nAT_PARAM_ERROR\r\n");
	send_command_until("AT+CW=868000000:270:100\r", "\r\nAT_PARAM_ERROR\r\n");
	send_command_until("AT+CW=868000000:14:100\r", "\r\nOK\r\n");
}
#endif

/* A deferred completion woken by rzi_at_wake() must run with no UART input. */
static atomic_t deferred_ready;
static K_SEM_DEFINE(deferred_done, 0, 1);

static void deferred_timer_expiry(struct k_timer *timer)
{
	ARG_UNUSED(timer);
	atomic_set(&deferred_ready, 1);
	rzi_at_wake();
}

static K_TIMER_DEFINE(deferred_timer, deferred_timer_expiry, NULL);

/* Observe the real worker without registering a test extension at runtime. */
void __real_rzi_at_registry_process_extensions(void);

void __wrap_rzi_at_registry_process_extensions(void)
{
	__real_rzi_at_registry_process_extensions();
	k_sem_give(&startup_processed);
	if (atomic_cas(&deferred_ready, 1, 0)) {
		k_sem_give(&deferred_done);
	}
}

static int handle_deferred(const struct rzi_at_request *request, void *user_data)
{
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	k_timer_start(&deferred_timer, K_MSEC(30), K_NO_WAIT);
	return rzi_at_respond_status(RZI_AT_STATUS_OK);
}

ZTEST(rzi_at_framework, test_deferred_processing_without_next_uart_byte)
{
	send_command_until("AT+DEFERRED\r", "\r\nOK\r\n");
	zassert_ok(k_sem_take(&deferred_done, K_SECONDS(1)));
}

/* Unlock after every test, so that one failing while locked does not fail the rest. */
static void after(void *fixture)
{
	ARG_UNUSED(fixture);
	rzi_at_set_locked(false);
}

ZTEST_SUITE(rzi_at_framework, NULL, setup, NULL, after, NULL);
