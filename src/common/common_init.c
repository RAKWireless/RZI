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

#if defined(CONFIG_RZI_LORA) || defined(CONFIG_RZI_LORAWAN) || CONFIRM_ON_INIT
/* Serialize startup attempts and publish success for all enabled services together. */
static K_MUTEX_DEFINE(init_lock);
static atomic_t services_ready;
static bool confirm_pending;

bool rzi_radio_services_ready(void)
{
	return atomic_get(&services_ready) != 0;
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

#if defined(CONFIG_RZI_LORA) || defined(CONFIG_RZI_LORAWAN) || CONFIRM_ON_INIT
	int rc = 0;

	if (rzi_radio_services_ready()) {
		return 0;
	}
	/* Publish readiness only after every selected service has attached. */
	k_mutex_lock(&init_lock, K_FOREVER);
	if (!rzi_radio_services_ready()) {
		/* Retry a failed flash write without attaching the services again. */
		if (!confirm_pending) {
			rc = prepare_services();
		}
		if (CONFIRM_ON_INIT && rc == 0) {
			rc = rzi_boot_confirm();
			confirm_pending = rc != 0;
		}
		if (rc == 0) {
			atomic_set(&services_ready, 1);
		}
	}
	k_mutex_unlock(&init_lock);
	return rc;
#else
	return prepare_services();
#endif
}
