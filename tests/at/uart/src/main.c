/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/serial/uart_emul.h>
#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

#include <rzi/at/at.h>
#include <rzi/at/uart.h>
#include <rzi/init.h>

#if defined(CONFIG_RZI_AT_COMMAND_LORA)
#include <rzi/lora/lora.h>

int __real_rzi_lora_set_modulation(enum rzi_lora_modulation modulation);

int __wrap_rzi_lora_set_modulation(enum rzi_lora_modulation modulation)
{
	static bool fail_once = true;

	if (fail_once) {
		fail_once = false;
		return -RZI_ERR_BUSY;
	}
	return __real_rzi_lora_set_modulation(modulation);
}
#endif

static const struct device *const uart = DEVICE_DT_GET(DT_ALIAS(rzi_at_uart));

static int handle_product(const struct rzi_at_request *request, void *user_data)
{
	ARG_UNUSED(request);
	ARG_UNUSED(user_data);
	return rzi_at_respond_value("AT+PRODUCT=sensor");
}

static const struct rzi_at_command commands[] = {
	{
		.name = "PRODUCT",
		.allowed_operations = RZI_AT_ALLOW_READ,
		.handler = handle_product,
	},
};

static void expect_reply(const char *request, const char *expected)
{
	char reply[128] = {0};
	size_t received = 0;
	int64_t deadline = k_uptime_get() + 1000;

	zassert_equal(uart_emul_put_rx_data(uart, (const uint8_t *)request, strlen(request)),
		      strlen(request));
	while (received < strlen(expected) && k_uptime_get() < deadline) {
		k_msleep(1);
		received += uart_emul_get_tx_data(uart, (uint8_t *)reply + received,
						  sizeof(reply) - 1 - received);
	}
	zassert_str_equal(reply, expected);
}

ZTEST(rzi_at_uart, test_startup_retry_and_repeated_init)
{
	uint32_t baud;

	zassert_ok(rzi_at_register_commands(commands, ARRAY_SIZE(commands)));
	/* The alias exists, but the emulated device has deferred initialization. */
	zassert_equal(rzi_init(), -RZI_ERR_NO_DEVICE);
	zassert_equal(rzi_at_uart_get_baud(&baud), -RZI_ERR_NOT_READY);
	zassert_ok(device_init(uart));
#if defined(CONFIG_RZI_AT_COMMAND_LORA)
	/* A failed mode restore must not leave a duplicate LoRaWAN subscriber. */
	zassert_equal(rzi_init(), -RZI_ERR_BUSY);
	zassert_equal(rzi_at_uart_get_baud(&baud), -RZI_ERR_NOT_READY);
#endif
	zassert_ok(rzi_init());
	expect_reply("AT+PRODUCT=?\r", "\r\nAT+PRODUCT=sensor\r\nOK\r\n");
	zassert_ok(rzi_init());
	expect_reply("AT\r", "\r\nOK\r\n");
#if defined(CONFIG_RZI_AT_COMMAND_LORAWAN)
	expect_reply("AT+NWM=?\r", "\r\nAT+NWM=1\r\nOK\r\n");
#endif
	zassert_ok(rzi_at_unregister_commands(commands));
	expect_reply("AT+PRODUCT=?\r", "\r\nAT_ERROR\r\n");
}

ZTEST_SUITE(rzi_at_uart, NULL, NULL, NULL, NULL, NULL);
