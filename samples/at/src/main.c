/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <rzi/at/at.h>
#include <rzi/at/uart.h>
#include <rzi/err.h>
#include <rzi/lorawan/lorawan.h>
#include <rzi/network_mode.h>
#include <rzi/version.h>

#define AT_UART_NODE DT_ALIAS(rzi_at_uart)

#if !DT_NODE_EXISTS(AT_UART_NODE)
#error "The board overlay must define the rzi-at-uart alias"
#endif

static const struct device *const at_uart = DEVICE_DT_GET(AT_UART_NODE);

#if defined(CONFIG_RZI_AT_COMMAND_LORAWAN)
static int init_lorawan(void)
{
	enum rzi_lorawan_region region;
	int rc;

#if defined(CONFIG_RZI_AT_NVM)
	enum rzi_network_mode mode;

	rc = rzi_get_network_mode(&mode);
	if (rc == 0 && mode != RZI_NETWORK_MODE_LORAWAN) {
		return 0;
	}
	if (rc != 0 && rc != -RZI_ERR_NOT_FOUND) {
		return rc;
	}
#endif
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

	/* The AT service owns the UART from here on. */
	int rc = rzi_at_uart_init(at_uart);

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
