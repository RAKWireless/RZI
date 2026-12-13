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
#include <rzi/at/uart.h>
#include <rzi/err.h>
#include <rzi/init.h>
#include <rzi/lorawan/lorawan.h>
#include <rzi/version.h>

#define AT_UART_NODE DT_ALIAS(rzi_at_uart)

#if !DT_NODE_EXISTS(AT_UART_NODE)
#error "The board overlay must define the rzi-at-uart alias"
#endif

static const struct device *const at_uart = DEVICE_DT_GET(AT_UART_NODE);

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

#if defined(CONFIG_RZI_AT_COMMAND_LORAWAN)
static int init_lorawan(void)
{
	enum rzi_lorawan_region region;
	int rc;

	rc = rzi_lorawan_get_region(&region);
	return rc != 0 ? rc : rzi_lorawan_init(region);
}
#endif

int main(void)
{
	if (!device_is_ready(at_uart)) {
		return -RZI_ERR_NO_DEVICE;
	}

	/* Give a USB CDC host time to open the port before the service
	 * starts; on a plain UART this returns immediately.
	 */
	if (DT_NODE_HAS_COMPAT(AT_UART_NODE, zephyr_cdc_acm_uart)) {
		uint32_t dtr = 0;

		for (int i = 0; i < 100 && dtr == 0; i++) {
			(void)uart_line_ctrl_get(at_uart, UART_LINE_CTRL_DTR, &dtr);
			k_msleep(100);
		}
	}

	int rc = rzi_init();

	if (rc != 0) {
		return rc;
	}

	/* AT extensions may use the radio as soon as the worker starts. */
	rc = rzi_at_uart_init(at_uart, user_commands, ARRAY_SIZE(user_commands));
	if (rc != 0) {
		return rc;
	}

#if defined(CONFIG_RZI_AT_COMMAND_LORAWAN)
	rc = init_lorawan();
	if (rc != 0) {
		return rc;
	}
#endif

	/* One unsolicited line in the +EVT form that RUI3 hosts already skip;
	 * the value matches AT+VER.
	 */
	return rzi_at_publish_event("BOOT:RZI_%s_%s", rzi_version_get_string(), CONFIG_BOARD);
}
