/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Double-reset entry into MCUboot serial recovery.
 */

#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/retention/bootmode.h>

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
	uint32_t cause;
	int rc;

	if (hwinfo_get_reset_cause(&cause) != 0 || cause != RESET_PIN) {
		return bootmode_clear();
	}

	if (bootmode_check(RESET_ARMED) == 1) {
		return bootmode_set(BOOT_MODE_TYPE_BOOTLOADER);
	}

	/* Keep other reset causes available to the application. Clearing a
	 * pin-only reset here makes the next reset cause unambiguous.
	 */
	rc = hwinfo_clear_reset_cause();
	if (rc != 0) {
		return rc;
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

SYS_INIT(detect_double_reset, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
