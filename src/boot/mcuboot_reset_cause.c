/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Preserve reset causes and honor application-requested serial recovery.
 */

#include <zephyr/device.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/init.h>
#include <zephyr/retention/bootmode.h>
#include <zephyr/retention/retention.h>

static int capture_reset_cause(void)
{
	const struct device *snapshot = DEVICE_DT_GET(DT_NODELABEL(rzi_reset_cause));
	uint32_t cause;
	int rc;

	if (hwinfo_get_reset_cause(&cause) != 0) {
		(void)retention_clear(snapshot);
		return bootmode_clear();
	}

	if (retention_write(snapshot, 0, (const uint8_t *)&cause, sizeof(cause)) != 0) {
		(void)retention_clear(snapshot);
	}

	/* STM32 reset flags accumulate until cleared. Use this boot's snapshot. */
	rc = hwinfo_clear_reset_cause();
	if (rc != 0) {
		(void)bootmode_clear();
		return rc;
	}
	/* STM32 may also report PINRST for a software-triggered reset. */
	if ((cause == RESET_SOFTWARE || cause == (RESET_SOFTWARE | RESET_PIN)) &&
	    bootmode_check(BOOT_MODE_TYPE_BOOTLOADER) == 1) {
		return 0; /* MCUboot consumes and clears this one-shot request. */
	}
	return bootmode_clear();
}

SYS_INIT(capture_reset_cause, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
