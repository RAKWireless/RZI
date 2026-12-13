/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Sample the module's RF matching network strap before application startup.
 */
#include "radio_band.h"

#if RZI_HAS_BAND_STRAP
#include <errno.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/init.h>

static const struct gpio_dt_spec strap =
	GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), rzi_high_band_gpios);
static enum rzi_radio_band band = RZI_BAND_UNKNOWN;

static int detect_radio_band(void)
{
	int level;
	int rc;

	if (!gpio_is_ready_dt(&strap)) {
		return -ENODEV;
	}

	/* The external resistor sets the level. Leave both internal pulls off. */
	rc = gpio_pin_configure_dt(&strap, GPIO_INPUT);
	if (rc != 0) {
		return rc;
	}
	level = gpio_pin_get_dt(&strap);
	rc = gpio_pin_configure_dt(&strap, GPIO_DISCONNECTED);
	if (level < 0 || rc != 0) {
		return level < 0 ? level : rc;
	}

	band = level ? RZI_BAND_HIGH : RZI_BAND_LOW;
	return 0;
}

SYS_INIT(detect_radio_band, POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEVICE);

enum rzi_radio_band rzi_radio_band_get(void)
{
	return band;
}
#endif /* RZI_HAS_BAND_STRAP */
