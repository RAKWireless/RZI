/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Preserve reset causes and honor application-requested serial recovery.
 */

#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/retention/bootmode.h>
#include <zephyr/retention/retention.h>

/* Application-private boot mode, distinct from the MCUboot recovery request. */
#define RESET_ARMED     0xa7U
#define RESET_WINDOW_MS 500

static void indicate_reset_window(bool active)
{
#if defined(CONFIG_MCUBOOT_INDICATION_LED)
	static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(DT_ALIAS(mcuboot_led0), gpios);

	(void)gpio_pin_configure_dt(&led, active ? GPIO_OUTPUT_ACTIVE : GPIO_OUTPUT_INACTIVE);
#else
	ARG_UNUSED(active);
#endif
}

static int detect_double_reset(void)
{
	int rc;

	if (bootmode_check(RESET_ARMED) == 1) {
		return bootmode_set(BOOT_MODE_TYPE_BOOTLOADER);
	}

	rc = bootmode_set(RESET_ARMED);
	if (rc != 0) {
		return rc;
	}

	indicate_reset_window(true);
	k_sleep(K_MSEC(RESET_WINDOW_MS));
	indicate_reset_window(false);
	return bootmode_clear();
}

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
	if (IS_ENABLED(CONFIG_RZI_MCUBOOT_DOUBLE_RESET) && cause == RESET_PIN) {
		return detect_double_reset();
	}
	/* STM32 may also report PINRST for a software-triggered reset. */
	if ((cause == RESET_SOFTWARE || cause == (RESET_SOFTWARE | RESET_PIN)) &&
	    bootmode_check(BOOT_MODE_TYPE_BOOTLOADER) == 1) {
		return 0; /* MCUboot consumes and clears this one-shot request. */
	}
	return bootmode_clear();
}

SYS_INIT(capture_reset_cause, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
