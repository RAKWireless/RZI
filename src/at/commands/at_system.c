/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Built-in system AT commands and persisted settings.
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/sys/util.h>

#if defined(CONFIG_RZI_AT_DFU)
#include <zephyr/retention/bootmode.h>
#endif

#if defined(CONFIG_PM) && defined(CONFIG_SOC_SERIES_STM32WLX)
#include <zephyr/init.h>
#include <zephyr/pm/policy.h>
#endif

#if defined(CONFIG_HWINFO)
#include <zephyr/drivers/hwinfo.h>
#endif
#include <rzi/version.h>

#if defined(CONFIG_RZI_AT_ADAPTER_UART)
#include <rzi/at/uart.h>
#endif
#if defined(CONFIG_RZI_AT_NVM)
#include <rzi/storage/storage.h>
#endif
#if defined(CONFIG_RZI_POWER)
#include <rzi/power/power.h>
#endif
#if defined(CONFIG_BT) && defined(CONFIG_BT_HCI_HOST)
#include <zephyr/bluetooth/bluetooth.h>
#endif

#include "../at_priv.h"
#include "../../boot/boot_version.h"

#define RZI_ATCMD_VER         "VER"
#define RZI_ATCMD_FIRMWAREVER "FIRMWAREVER"
#define RZI_ATCMD_CLIVER      "CLIVER"
#define RZI_ATCMD_APIVER      "APIVER"
#define RZI_ATCMD_HWMODEL     "HWMODEL"
#define RZI_ATCMD_HWID        "HWID"
#define RZI_ATCMD_UID         "UID"
#define RZI_ATCMD_SN          "SN"
#define RZI_ATCMD_FSN         "FSN"
#define RZI_ATCMD_ALIAS       "ALIAS"
#define RZI_ATCMD_BUILDTIME   "BUILDTIME"
#define RZI_ATCMD_REPOINFO    "REPOINFO"
#define RZI_ATCMD_BOOTVER     "BOOTVER"
#define RZI_ATCMD_DEBUG       "DEBUG"
#define RZI_ATCMD_LOCK        "LOCK"
#define RZI_ATCMD_PWORD       "PWORD"
#define RZI_ATCMD_BAUD        "BAUD"
#define RZI_ATCMD_LPM         "LPM"
#define RZI_ATCMD_LPMLVL      "LPMLVL"
#define RZI_ATCMD_BLEMAC      "BLEMAC"

static __maybe_unused void ignore_result(int result)
{
	ARG_UNUSED(result);
}

#define VERSION_STRING "RZI_" RZI_VERSION_STRING "_" CONFIG_BOARD
#define ALIAS_MAX      16U
#define SN_MAX         18U

static char alias_name[ALIAS_MAX + 1U];
static char serial_number[SN_MAX + 1U];
static uint8_t lpm_level = 1U;

#if defined(CONFIG_PM) && defined(CONFIG_SOC_SERIES_STM32WLX)
/* stm32wl.dtsi: stop1 is substate 2, stop2 is substate 3. */
#define STM32WL_STOP1_SUBSTATE 2U
#define STM32WL_STOP2_SUBSTATE 3U

static bool stop1_locked;
static bool stop2_locked;

static void stm32wl_stop_lock(uint8_t substate_id, bool *locked, bool lock)
{
	if (lock == *locked) {
		return;
	}
	if (lock) {
		pm_policy_state_lock_get(PM_STATE_SUSPEND_TO_IDLE, substate_id);
	} else {
		pm_policy_state_lock_put(PM_STATE_SUSPEND_TO_IDLE, substate_id);
	}
	*locked = lock;
}

/* Level 1 keeps only STOP1. Level 2 keeps only STOP2. */
static void stm32wl_apply_lpm_level(uint8_t level)
{
	stm32wl_stop_lock(STM32WL_STOP1_SUBSTATE, &stop1_locked, level != 1U);
	stm32wl_stop_lock(STM32WL_STOP2_SUBSTATE, &stop2_locked, level != 2U);
}

static int stm32wl_lpm_level_init(void)
{
	stm32wl_apply_lpm_level(lpm_level);
	return 0;
}

SYS_INIT(stm32wl_lpm_level_init, APPLICATION, 0);
#endif

static int load_string(const char *key, char *dst, size_t max_len)
{
#if defined(CONFIG_RZI_AT_NVM)
	char stored[ALIAS_MAX + 1U];
	int rc = rzi_storage_read("rzi", key, stored, sizeof(stored));

	if (rc == 0) {
		stored[sizeof(stored) - 1U] = '\0';
		strncpy(dst, stored, max_len);
		dst[max_len] = '\0';
	}
	return rc == -RZI_ERR_NOT_FOUND ? 0 : rc;
#else
	ARG_UNUSED(key);
	ARG_UNUSED(dst);
	ARG_UNUSED(max_len);
	return 0;
#endif
}

static int save_string(const char *key, const char *value, size_t max_len)
{
#if defined(CONFIG_RZI_AT_NVM)
	char stored[ALIAS_MAX + 1U] = {0};

	strncpy(stored, value, max_len);
	return rzi_storage_write("rzi", key, stored, sizeof(stored));
#else
	ARG_UNUSED(key);
	ARG_UNUSED(value);
	ARG_UNUSED(max_len);
	return 0;
#endif
}

#if defined(CONFIG_RZI_AT_NVM)
static void load_serial_number(void)
{
	/* RUI3 stores 18 bytes. Older RZI records used a 17-byte string slot. */
	char stored[SN_MAX + 1U] = {0};
	int rc = rzi_storage_read("rzi", "sn", stored, SN_MAX);

	if (rc == -RZI_ERR_TOO_LARGE) {
		rc = rzi_storage_read("rzi", "sn", stored, 17U);
	}
	if (rc == -RZI_ERR_TOO_LARGE) {
		/* Also accept an 18-character C string including its terminator. */
		rc = rzi_storage_read("rzi", "sn", stored, sizeof(stored));
	}
	serial_number[0] = '\0';
	if (rc == 0 && stored[SN_MAX] == '\0') {
		memcpy(serial_number, stored, sizeof(serial_number));
	}
}

static int extension_factory_reset(void)
{
	/* Preserve the factory serial number across both ATR and AT+FACTORY. */
	static const char *const keys[] = {
		"alias",
		"pword",
		"lpm",
#if defined(CONFIG_RZI_AT_DEBUG_LOG)
		RZI_AT_DEBUG_KEY,
#endif
	};
	int result = 0;

	for (size_t i = 0; i < ARRAY_SIZE(keys); ++i) {
		int rc = rzi_storage_delete("rzi", keys[i]);

		if (rc != 0 && rc != -RZI_ERR_NOT_FOUND && result == 0) {
			result = rc;
		}
	}
	return result;
}
#endif

static int handle_version(const struct rzi_at_request *request, void *user_data)
{
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_VER, "%s"), VERSION_STRING);
}

static int handle_firmwarever(const struct rzi_at_request *request, void *user_data)
{
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_FIRMWAREVER, "%s"), VERSION_STRING);
}

static int handle_cliver(const struct rzi_at_request *request, void *user_data)
{
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_CLIVER, "%s"), RZI_VERSION_STRING);
}

static int handle_apiver(const struct rzi_at_request *request, void *user_data)
{
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_APIVER, "%s"), RZI_VERSION_STRING);
}

static int handle_hwmodel(const struct rzi_at_request *request, void *user_data)
{
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_HWMODEL, "%s"), CONFIG_BOARD);
}

static int handle_hwid(const struct rzi_at_request *request, void *user_data)
{
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_HWID, "%s"), CONFIG_SOC);
}

#if defined(CONFIG_RZI_AT_UID)
static int handle_uid(const struct rzi_at_request *request, void *user_data)
{
	uint8_t uid[CONFIG_RZI_AT_UID_SIZE];
	char hex[2 * sizeof(uid) + 1];

	ARG_UNUSED(user_data);
	if (request->operation != RZI_AT_OP_READ) {
		return -RZI_ERR_INVALID;
	}

	/* Both STM32 and Nordic HWINFO return the most significant word first. */
	if (hwinfo_get_device_id(uid, sizeof(uid)) != sizeof(uid)) {
		return -RZI_ERR_IO;
	}
	bin2hex(uid, sizeof(uid), hex, sizeof(hex));
	return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_UID, "%s"), hex);
}
#endif

static int handle_sn(const struct rzi_at_request *request, void *user_data)
{
	const char *name = user_data;

	ARG_UNUSED(request);
	return rzi_at_respond_value("AT+%s=%s", name, serial_number);
}

static int handle_alias(const struct rzi_at_request *request, void *user_data)
{
	size_t len;
	int rc;

	ARG_UNUSED(user_data);
	if (request->operation == RZI_AT_OP_READ) {
		return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_ALIAS, "%s"), alias_name);
	}
	len = strlen(request->argument);
	if (len == 0U || len > ALIAS_MAX) {
		return -RZI_ERR_INVALID;
	}
	rc = save_string("alias", request->argument, ALIAS_MAX);
	if (rc == 0) {
		memcpy(alias_name, request->argument, len + 1U);
	}
	return rc != 0 ? rc : rzi_at_respond_status(RZI_AT_STATUS_OK);
}

static int handle_buildtime(const struct rzi_at_request *request, void *user_data)
{
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_BUILDTIME, "%s-%s"), __DATE__, __TIME__);
}

static int handle_repoinfo(const struct rzi_at_request *request, void *user_data)
{
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_REPOINFO, "%s:0:0:0:0:0:0:0"),
				    RZI_VERSION_STRING);
}

#if defined(CONFIG_RZI_AT_DFU)
static int handle_boot(const struct rzi_at_request *request, void *user_data)
{
	int rc;

	ARG_UNUSED(request);
	ARG_UNUSED(user_data);

	/* STM32 reset flags accumulate. Isolate the upcoming software reset. */
	if (hwinfo_clear_reset_cause() != 0) {
		return -RZI_ERR_IO;
	}
	if (bootmode_set(BOOT_MODE_TYPE_BOOTLOADER) != 0) {
		(void)bootmode_clear();
		return -RZI_ERR_IO;
	}
	rc = rzi_at_respond_status(RZI_AT_STATUS_OK);
	if (rc != 0) {
		(void)bootmode_clear();
		return rc;
	}

#if defined(CONFIG_RZI_AT_ADAPTER_UART)
	/* Allow the full six-byte OK response to drain at 10 bits per byte. */
	const uint32_t response_bits = 6U * 10U;
	uint32_t baud;

	if (rzi_at_uart_get_baud(&baud) == 0 && baud != 0U) {
		k_sleep(K_MSEC(DIV_ROUND_UP(response_bits * MSEC_PER_SEC, baud)));
	}
#endif
	sys_reboot(SYS_REBOOT_WARM);
}
#endif

static int handle_bootver(const struct rzi_at_request *request, void *user_data)
{
	const char *version = rzi_boot_version_get();

	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	if (version == NULL) {
		return -RZI_ERR_NO_DATA;
	}
	return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_BOOTVER, "%s"), version);
}

static int handle_debug(const struct rzi_at_request *request, void *user_data)
{
	ARG_UNUSED(user_data);
#if defined(CONFIG_RZI_AT_DEBUG_LOG)
	if (request->operation == RZI_AT_OP_READ) {
		return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_DEBUG, "%u"),
					    rzi_at_debug_log_enabled() ? 1U : 0U);
	}
	if (request->operation == RZI_AT_OP_WRITE) {
		const char *value = request->argument;

		if (strcmp(value, "0") != 0 && strcmp(value, "1") != 0) {
			return -RZI_ERR_INVALID;
		}
		int rc = rzi_at_debug_log_set(value[0] == '1');

		return rc != 0 ? rc : rzi_at_respond_status(RZI_AT_STATUS_OK);
	}
#else
	ARG_UNUSED(request);
#endif
	return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_DEBUG, "%s locked=%d echo=%d"),
				    VERSION_STRING, rzi_at_is_locked() ? 1 : 0,
				    rzi_at_echo_enabled() ? 1 : 0);
}

static int handle_factory(const struct rzi_at_request *request, void *user_data)
{
	int rc;

	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	rc = rzi_at_registry_factory_reset();
	if (rc != 0) {
		return rc;
	}
	ignore_result(rzi_at_respond_status(RZI_AT_STATUS_OK));
	sys_reboot(SYS_REBOOT_COLD);
	return 0;
}

static int handle_lock(const struct rzi_at_request *request, void *user_data)
{
	ARG_UNUSED(user_data);
	if (request->operation == RZI_AT_OP_READ) {
		return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_LOCK, "%s"),
					    rzi_at_is_locked() ? "locked" : "unlocked");
	}
	rzi_at_set_locked(true);
	return rzi_at_respond_status(RZI_AT_STATUS_OK);
}

static int handle_pword(const struct rzi_at_request *request, void *user_data)
{
	int rc;

	ARG_UNUSED(user_data);
	if (request->operation == RZI_AT_OP_READ) {
		if (rzi_at_is_locked()) {
			return rzi_at_respond_status(RZI_AT_STATUS_ERROR);
		}
		return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_PWORD, "%s"), rzi_at_password());
	}
	if (rzi_at_is_locked()) {
		if (!rzi_at_password_matches(request->argument)) {
			return -RZI_ERR_INVALID;
		}
		rzi_at_set_locked(false);
		return rzi_at_respond_status(RZI_AT_STATUS_OK);
	}
	if (strlen(request->argument) == 0U || strlen(request->argument) > 8U) {
		return -RZI_ERR_INVALID;
	}
	rc = save_string("pword", request->argument, 8U);
	if (rc == 0) {
		rc = rzi_at_set_password(request->argument);
	}
	return rc != 0 ? rc : rzi_at_respond_status(RZI_AT_STATUS_OK);
}

static int handle_baud(const struct rzi_at_request *request, void *user_data)
{
#if defined(CONFIG_RZI_AT_ADAPTER_UART)
	uint32_t baud = 0;
	char *end;
	unsigned long parsed;
	int rc;

	ARG_UNUSED(user_data);
	if (request->operation == RZI_AT_OP_READ) {
		rc = rzi_at_uart_get_baud(&baud);
		return rc != 0 ? rc
			       : rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_BAUD, "%u"), baud);
	}
	parsed = strtoul(request->argument, &end, 10);
	if (end == request->argument || *end != '\0' || parsed == 0UL) {
		return -RZI_ERR_INVALID;
	}
	rc = rzi_at_uart_set_baud((uint32_t)parsed);
	return rc != 0 ? rc : rzi_at_respond_status(RZI_AT_STATUS_OK);
#else
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	return -RZI_ERR_NOT_SUPPORTED;
#endif
}

static int handle_atm(const struct rzi_at_request *request, void *user_data)
{
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	return rzi_at_respond_status(RZI_AT_STATUS_OK);
}

static int handle_sleep(const struct rzi_at_request *request, void *user_data)
{
#if defined(CONFIG_RZI_POWER)
	char *end;
	long parsed;

	ARG_UNUSED(user_data);
	parsed = strtol(request->argument, &end, 10);
	if (end == request->argument || *end != '\0' || parsed <= 0 || parsed > INT32_MAX) {
		return -RZI_ERR_INVALID;
	}
	ignore_result(rzi_at_respond_status(RZI_AT_STATUS_OK));
	return rzi_power_sleep((int32_t)parsed);
#else
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	return -RZI_ERR_NOT_SUPPORTED;
#endif
}

static int handle_lpm(const struct rzi_at_request *request, void *user_data)
{
#if defined(CONFIG_RZI_POWER)
	bool enabled;
	int rc;

	ARG_UNUSED(user_data);
	if (request->operation == RZI_AT_OP_READ) {
		rc = rzi_power_get_pm_enabled(&enabled);
		if (rc != 0) {
			return rc;
		}
		return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_LPM, "%u"), enabled ? 1U : 0U);
	}
	if (strcmp(request->argument, "0") == 0) {
		enabled = false;
	} else if (strcmp(request->argument, "1") == 0) {
		enabled = true;
	} else {
		return -RZI_ERR_INVALID;
	}
	rc = rzi_power_set_pm_enabled(enabled);
	return rc != 0 ? rc : rzi_at_respond_status(RZI_AT_STATUS_OK);
#else
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	return -RZI_ERR_NOT_SUPPORTED;
#endif
}

static int handle_lpmlvl(const struct rzi_at_request *request, void *user_data)
{
	ARG_UNUSED(user_data);
	if (request->operation == RZI_AT_OP_READ) {
		return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_LPMLVL, "%u"), lpm_level);
	}
	if (strcmp(request->argument, "1") == 0) {
		lpm_level = 1U;
	} else if (strcmp(request->argument, "2") == 0) {
		lpm_level = 2U;
	} else {
		return -RZI_ERR_INVALID;
	}
#if defined(CONFIG_PM) && defined(CONFIG_SOC_SERIES_STM32WLX)
	stm32wl_apply_lpm_level(lpm_level);
#endif
	return rzi_at_respond_status(RZI_AT_STATUS_OK);
}

static int handle_bat(const struct rzi_at_request *request, void *user_data)
{
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	return -RZI_ERR_NOT_SUPPORTED;
}

static int handle_blemac(const struct rzi_at_request *request, void *user_data)
{
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
#if defined(CONFIG_BT) && defined(CONFIG_BT_HCI_HOST)
	bt_addr_le_t addrs[CONFIG_BT_ID_MAX];
	size_t count = ARRAY_SIZE(addrs);

	bt_id_get(addrs, &count);
	if (count == 0U) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	return rzi_at_respond_value(RZI_AT_VALUE(RZI_ATCMD_BLEMAC, "%02X:%02X:%02X:%02X:%02X:%02X"),
				    addrs[0].a.val[5], addrs[0].a.val[4], addrs[0].a.val[3],
				    addrs[0].a.val[2], addrs[0].a.val[1], addrs[0].a.val[0]);
#else
	return -RZI_ERR_NOT_SUPPORTED;
#endif
}

static const struct rzi_at_command commands[] = {
	{
		.name = RZI_ATCMD_VER,
		.help = "get the version of the firmware",
		.allowed_operations = RZI_AT_ALLOW_READ,
		.handler = handle_version,
	},
	{
		.name = RZI_ATCMD_FIRMWAREVER,
		.help = "get the custom firmware version",
		.allowed_operations = RZI_AT_ALLOW_READ,
		.handler = handle_firmwarever,
	},
	{
		.name = RZI_ATCMD_CLIVER,
		.help = "get the version of the AT command",
		.allowed_operations = RZI_AT_ALLOW_READ,
		.handler = handle_cliver,
	},
	{
		.name = RZI_ATCMD_APIVER,
		.help = "get the version of the RZI API",
		.allowed_operations = RZI_AT_ALLOW_READ,
		.handler = handle_apiver,
	},
	{
		.name = RZI_ATCMD_HWMODEL,
		.help = "get the string of the hardware model",
		.allowed_operations = RZI_AT_ALLOW_READ,
		.handler = handle_hwmodel,
	},
	{
		.name = RZI_ATCMD_HWID,
		.help = "get the string of the hardware ID",
		.allowed_operations = RZI_AT_ALLOW_READ,
		.handler = handle_hwid,
	},
#if defined(CONFIG_RZI_AT_UID)
	{
		.name = RZI_ATCMD_UID,
		/* Hidden from AT? and reject run/write with RUI3's AT_PARAM_ERROR. */
		.allowed_operations = RZI_AT_ALLOW_READ | RZI_AT_ALLOW_RUN | RZI_AT_ALLOW_WRITE,
		.handler = handle_uid,
	},
#endif
	{
		.name = RZI_ATCMD_SN,
		.help = "get the serial number of the device (max 18 char)",
		.allowed_operations = RZI_AT_ALLOW_READ,
		.handler = handle_sn,
		.user_data = RZI_ATCMD_SN,
	},
	{
		.name = RZI_ATCMD_FSN,
		.help = NULL, /* Keep the factory query out of AT? like RUI3. */
		.allowed_operations = RZI_AT_ALLOW_READ,
		.handler = handle_sn,
		.user_data = RZI_ATCMD_FSN,
	},
	{
		.name = RZI_ATCMD_ALIAS,
		.help = "add an alias name to the device",
		.allowed_operations = RZI_AT_ALLOW_READ | RZI_AT_ALLOW_WRITE,
		.handler = handle_alias,
	},
	{
		.name = "BAT",
		.help = "get the battery level (volt)",
		.allowed_operations = RZI_AT_ALLOW_READ,
		.handler = handle_bat,
	},
	{
		.name = "SYSV",
		.help = "get the System Voltage",
		.allowed_operations = RZI_AT_ALLOW_READ,
		.handler = handle_bat,
	},
	{
		.name = RZI_ATCMD_BUILDTIME,
		.help = "get the build time of the firmware",
		.allowed_operations = RZI_AT_ALLOW_READ,
		.handler = handle_buildtime,
	},
	{
		.name = RZI_ATCMD_REPOINFO,
		.help = "get the commit ID of the firmware",
		.allowed_operations = RZI_AT_ALLOW_READ,
		.handler = handle_repoinfo,
	},
#if defined(CONFIG_RZI_AT_DFU)
	{
		.name = "BOOT",
		.help = "reboot into MCUboot serial recovery",
		.allowed_operations = RZI_AT_ALLOW_RUN,
		.handler = handle_boot,
	},
#endif
	{
		.name = RZI_ATCMD_BOOTVER,
		.help = "get the installed MCUboot version",
		.allowed_operations = RZI_AT_ALLOW_READ,
		.handler = handle_bootver,
	},
	{
		.name = RZI_ATCMD_DEBUG,
#if defined(CONFIG_RZI_AT_DEBUG_LOG)
		.help = "dump AT debug information; =? read, =0/1 disable/enable diagnostic logs",
		.allowed_operations = RZI_AT_ALLOW_RUN | RZI_AT_ALLOW_READ | RZI_AT_ALLOW_WRITE,
#else
		.help = "dump AT debug information",
		.allowed_operations = RZI_AT_ALLOW_RUN,
#endif
		.handler = handle_debug,
	},
	{
		.name = "FACTORY",
		.help = "restore default parameters",
		.allowed_operations = RZI_AT_ALLOW_RUN,
		.handler = handle_factory,
	},
	{
		.name = RZI_ATCMD_LOCK,
		.help = "lock the serial port",
		.allowed_operations = RZI_AT_ALLOW_RUN | RZI_AT_ALLOW_READ,
		.handler = handle_lock,
	},
	{
		.name = RZI_ATCMD_PWORD,
		.help = "set the serial port locking password (max 8 char)",
		.allowed_operations = RZI_AT_ALLOW_READ | RZI_AT_ALLOW_WRITE,
		.handler = handle_pword,
	},
	{
		.name = RZI_ATCMD_BAUD,
		.help = "get or set the serial port baudrate",
		.allowed_operations = RZI_AT_ALLOW_READ | RZI_AT_ALLOW_WRITE,
		.handler = handle_baud,
	},
	{
		.name = "ATM",
		.help = "switch to AT command mode",
		.allowed_operations = RZI_AT_ALLOW_RUN,
		.handler = handle_atm,
	},
	{
		.name = "SLEEP",
		.help = "enter sleep mode for a period of time (ms)",
		.allowed_operations = RZI_AT_ALLOW_WRITE,
		.handler = handle_sleep,
	},
	{
		.name = RZI_ATCMD_LPM,
		.help = "get or set the low power mode (0 = off, 1 = on)",
		.allowed_operations = RZI_AT_ALLOW_READ | RZI_AT_ALLOW_WRITE,
		.handler = handle_lpm,
	},
	{
		.name = RZI_ATCMD_LPMLVL,
		.help = "get or set the low power mode level",
		.allowed_operations = RZI_AT_ALLOW_READ | RZI_AT_ALLOW_WRITE,
		.handler = handle_lpmlvl,
	},
	{
		.name = RZI_ATCMD_BLEMAC,
		.help = "get the BLE MAC address",
		.allowed_operations = RZI_AT_ALLOW_READ,
		.handler = handle_blemac,
	},
};

const struct rzi_at_command_group rzi_at_system_group = {
	.commands = commands,
	.count = ARRAY_SIZE(commands),
};

static int load_system_settings(void)
{
	char stored[9] = {0};

	(void)load_string("alias", alias_name, ALIAS_MAX);
#if defined(CONFIG_RZI_AT_NVM)
	load_serial_number();
#endif
	if (load_string("pword", stored, 8U) == 0 && stored[0] != '\0') {
		ignore_result(rzi_at_set_password(stored));
	}
	return 0;
}

const struct rzi_at_extension rzi_at_system_extension = {
	.init = load_system_settings,
#if defined(CONFIG_RZI_AT_NVM)
	.factory_reset = extension_factory_reset,
#endif
};
