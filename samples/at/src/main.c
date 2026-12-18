/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <string.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include <rzi/at/at.h>
#include <rzi/err.h>
#include <rzi/init.h>
#include <rzi/version.h>

#define AT_UART_NODE DT_ALIAS(rzi_at_uart)

/* --- Application commands ------------------------------------------------- */

static int handle_led(const struct rzi_at_request *request, void *user_data)
{
	static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET_OR(DT_ALIAS(led0), gpios, {0});
	gpio_flags_t flags;
	int rc;

	ARG_UNUSED(user_data);
	if (strcmp(request->argument, "1") == 0) {
		flags = GPIO_OUTPUT_ACTIVE;
	} else if (strcmp(request->argument, "0") == 0) {
		flags = GPIO_OUTPUT_INACTIVE;
	} else {
		return -RZI_ERR_INVALID;
	}

	/* Only touch the pin on request. Some boards have no led0 alias. */
	if (led.port == NULL || !gpio_is_ready_dt(&led)) {
		return -RZI_ERR_NO_DEVICE;
	}
	rc = gpio_pin_configure_dt(&led, flags);
	if (rc != 0) {
		return rzi_err_from_errno(rc);
	}
	return rzi_at_respond_status(RZI_AT_STATUS_OK);
}

static const struct rzi_at_command user_commands[] = {
	{
		.name = "LED",
		.help = "set the board LED (0 = off, 1 = on)",
		.allowed_operations = RZI_AT_ALLOW_WRITE,
		.handler = handle_led,
	},
};

/* --- AT service startup --------------------------------------------------- */

int main(void)
{
	int rc = rzi_at_register_commands(user_commands, ARRAY_SIZE(user_commands));

	if (rc != 0) {
		return rc;
	}

	/* Give a USB host time to open the port for the boot event. */
#if DT_NODE_HAS_COMPAT(AT_UART_NODE, zephyr_cdc_acm_uart)
	const struct device *uart = DEVICE_DT_GET(AT_UART_NODE);
	uint32_t dtr = 0;

	for (int i = 0; i < 100 && device_is_ready(uart) && dtr == 0; ++i) {
		(void)uart_line_ctrl_get(uart, UART_LINE_CTRL_DTR, &dtr);
		k_msleep(100);
	}
#endif

	rc = rzi_init();
	if (rc != 0) {
		return rc;
	}

	/* One unsolicited line in the +EVT form that RUI3 hosts already skip;
	 * the value matches AT+VER.
	 */
	return rzi_at_publish_event("BOOT:RZI_%s_%s", rzi_version_get_string(), CONFIG_BOARD);
}
