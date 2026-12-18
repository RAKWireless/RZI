/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Eager initialization of shared RZI infrastructure.
 */

#include <rzi/init.h>

#include <zephyr/kernel.h>

#include <rzi/boot.h>
#include <rzi/err.h>

#if defined(CONFIG_RZI_AT_ADAPTER_UART)
#include <rzi/at/uart.h>

#if !DT_NODE_HAS_STATUS_OKAY(DT_ALIAS(rzi_at_uart))
#error "CONFIG_RZI_AT_ADAPTER_UART requires an enabled rzi-at-uart devicetree alias"
#endif
#endif

#if defined(CONFIG_RZI_USP)
#include "usp_platform.h"
#endif

#if defined(CONFIG_RZI_STORAGE)
#include <rzi/storage/storage.h>
#endif

#include "radio_services.h"

#define CONFIRM_ON_INIT                                                                            \
	(!IS_ENABLED(CONFIG_RZI_MCUBOOT_DEFER_CONFIRM) &&                                          \
	 IS_ENABLED(CONFIG_MCUBOOT_IMG_MANAGER) &&                                                 \
	 IS_ENABLED(CONFIG_MCUBOOT_BOOTLOADER_MODE_SWAP_SCRATCH))

#if defined(CONFIG_RZI_LORA) || defined(CONFIG_RZI_LORAWAN) || CONFIRM_ON_INIT ||                  \
	defined(CONFIG_RZI_AT_ADAPTER_UART)
/* Only rzi_init() advances startup. AT extensions use the radio during startup. */
enum init_stage {
	INIT_COLD,
	INIT_PREPARED,
	INIT_RADIO_READY,
	INIT_COMPLETE,
};

static K_MUTEX_DEFINE(init_lock);
static atomic_t stage;

bool rzi_radio_services_ready(void)
{
	return atomic_get(&stage) >= INIT_RADIO_READY;
}
#endif

static int prepare_services(void)
{
	int rc = 0;

#if defined(CONFIG_RZI_STORAGE)
	rc = rzi_storage_init();
#endif
#if defined(CONFIG_RZI_USP)
	if (rc == 0) {
		rc = rzi_usp_init();
	}
#endif
#if defined(CONFIG_RZI_LORA)
	if (rc == 0) {
		rc = rzi_lora_prepare();
	}
#endif
#if defined(CONFIG_RZI_LORAWAN)
	if (rc == 0) {
		rc = rzi_lorawan_prepare();
	}
#endif
	return rc;
}

int rzi_init(void)
{
	if (k_is_in_isr()) {
		return -RZI_ERR_ISR;
	}

#if defined(CONFIG_RZI_LORA) || defined(CONFIG_RZI_LORAWAN) || CONFIRM_ON_INIT ||                  \
	defined(CONFIG_RZI_AT_ADAPTER_UART)
	int rc = 0;

	if (atomic_get(&stage) == INIT_COMPLETE) {
		return 0;
	}
	/* Retry only the failed step, without reattaching radios or confirming twice. */
	k_mutex_lock(&init_lock, K_FOREVER);
	if (atomic_get(&stage) == INIT_COLD) {
		rc = prepare_services();
		if (rc == 0) {
			atomic_set(&stage, INIT_PREPARED);
		}
	}
	if (atomic_get(&stage) == INIT_PREPARED) {
		if (CONFIRM_ON_INIT) {
			rc = rzi_boot_confirm();
		}
		if (rc == 0) {
			atomic_set(&stage, INIT_RADIO_READY);
		}
	}
	if (atomic_get(&stage) == INIT_RADIO_READY) {
#if defined(CONFIG_RZI_AT_ADAPTER_UART)
		rc = rzi_at_uart_init(DEVICE_DT_GET(DT_ALIAS(rzi_at_uart)), NULL, 0);
#endif
		if (rc == 0) {
			atomic_set(&stage, INIT_COMPLETE);
		}
	}
	k_mutex_unlock(&init_lock);
	return rc;
#else
	return prepare_services();
#endif
}
