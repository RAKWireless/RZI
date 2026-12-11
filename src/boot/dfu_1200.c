/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Request MCUboot serial recovery when a 1200-baud trigger is detected.
 */

#include <errno.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/pm/policy.h>
#include <zephyr/retention/bootmode.h>
#include <zephyr/sys/reboot.h>

static void request_recovery(struct k_work *work)
{
	ARG_UNUSED(work);
	if (bootmode_set(BOOT_MODE_TYPE_BOOTLOADER) == 0) {
		sys_reboot(SYS_REBOOT_WARM);
	}
}

#ifndef CONFIG_RZI_DFU_1200_CDC
#include "dfu_1200_frame.h"

static K_WORK_DEFINE(recovery_work, request_recovery);

static const struct gpio_dt_spec rx = GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), rzi_dfu_rx_gpios);
static struct gpio_callback callback;
static struct dfu_frame frame;

static uint64_t now_us(void)
{
#ifdef CONFIG_TIMER_HAS_64BIT_CYCLE_COUNTER
	return k_cyc_to_us_floor64(k_cycle_get_64());
#else
	/* Short intervals use the wrapping hardware counter. After a long idle
	 * interval only the fact that the line was idle matters to the decoder.
	 * All callers serialize access with irq_lock or run before IRQ setup.
	 */
	static uint32_t last_cycles;
	static int64_t last_ms;
	static uint64_t timestamp;
	int64_t ms = k_uptime_get();
	uint32_t cycles = k_cycle_get_32();

	if (ms - last_ms > 1000) {
		timestamp += (uint64_t)(ms - last_ms) * 1000U;
	} else {
		timestamp += k_cyc_to_us_floor64((uint32_t)(cycles - last_cycles));
	}
	last_ms = ms;
	last_cycles = cycles;
	return timestamp;
#endif
}

static void sample_stop(struct k_timer *timer)
{
	ARG_UNUSED(timer);
	unsigned int key = irq_lock();

	if (dfu_frame_complete(&frame, now_us()) && gpio_pin_get_raw(rx.port, rx.pin) == 1) {
		frame.active = false;
		k_work_submit(&recovery_work);
	}
	irq_unlock(key);
}
static K_TIMER_DEFINE(stop_timer, sample_stop, NULL);

static void rx_edge(const struct device *dev, struct gpio_callback *cb, gpio_port_pins_t pins)
{
	ARG_UNUSED(cb);
	ARG_UNUSED(pins);
	unsigned int key = irq_lock();
	uint64_t now = now_us();
	bool high = gpio_pin_get_raw(dev, rx.pin) == 1;
	/* Another character may start before the stop timer is serviced. */
	if (!high && dfu_frame_complete(&frame, now)) {
		k_work_submit(&recovery_work);
	}
	dfu_frame_edge(&frame, now, high);
	if (dfu_stop_pending(&frame)) {
		k_timer_start(&stop_timer, K_USEC(DFU_STOP_HALF_US), K_NO_WAIT);
	}
	irq_unlock(key);
}

static int dfu_1200_init(void)
{
	const bool stm32_uart_rx = IS_ENABLED(CONFIG_SOC_SERIES_STM32WLX) &&
				   IS_ENABLED(CONFIG_UART_STM32) &&
				   (DT_NODE_HAS_STATUS_OKAY(DT_NODELABEL(lpuart1)) ||
				    DT_NODE_HAS_STATUS_OKAY(DT_NODELABEL(usart2)));
	int rc;

	if (!gpio_is_ready_dt(&rx)) {
		return -ENODEV;
	}
	/* Preserve STM32 alternate-function mode while EXTI observes the pin.
	 * Nordic UARTE uses PSEL independently of the GPIO input buffer.
	 */
	if (!stm32_uart_rx) {
		rc = gpio_pin_configure_dt(&rx, GPIO_INPUT | GPIO_PULL_UP);
		if (rc != 0) {
			return rc;
		}
	}
	gpio_init_callback(&callback, rx_edge, BIT(rx.pin));
	frame.high = gpio_pin_get_raw(rx.port, rx.pin) == 1;
	frame.last_edge_us = now_us();
	rc = gpio_add_callback(rx.port, &callback);

	if (rc != 0) {
		return rc;
	}
	/* STOP resume can mask several edges. Keep timing deterministic in bench mode. */
	pm_policy_state_all_lock_get();
	rc = gpio_pin_interrupt_configure_dt(&rx, GPIO_INT_EDGE_BOTH);
	if (rc != 0) {
		pm_policy_state_all_lock_put();
		gpio_remove_callback(rx.port, &callback);
	}
	return rc;
}

SYS_INIT(dfu_1200_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
#else
#include "dfu_1200_cdc.h"

static K_WORK_DELAYABLE_DEFINE(cdc_recovery_work, request_recovery);

/* SET_LINE_CODING is independent of the AT and console RX callbacks. */
void rzi_dfu_cdc_line_coding(const struct device *dev, uint32_t previous, uint32_t current)
{
	if (dev == DEVICE_DT_GET(DT_ALIAS(rzi_at_uart)) && dfu_cdc_enter(previous, current)) {
		/* Let EP0 complete the line-coding status stage before USB disconnects. */
		k_work_schedule(&cdc_recovery_work, K_MSEC(50));
	}
}
#endif
