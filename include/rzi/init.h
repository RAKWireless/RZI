/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Eager initialization of shared RZI infrastructure.
 */
#ifndef RZI_INIT_H
#define RZI_INIT_H

#include <zephyr/toolchain.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @defgroup rzi_init RZI shared infrastructure
 * @brief Parameter-free infrastructure shared by RZI services.
 * @since 0.1.0
 * @version 0.1.0
 * @{
 */

/**
 * @brief Eagerly initialize compiled-in shared RZI infrastructure.
 *
 * Prepares storage, the shared radio engine and all enabled LoRaWAN and
 * P2P services. With CONFIG_RZI_AT_ADAPTER_UART, starts the AT worker on
 * the rzi-at-uart devicetree alias after the radio services are ready.
 * Register commands needed from the first request before calling this API.
 *
 * With MCUboot scratch swap and image management enabled, this call
 * confirms the running image before starting UART AT unless
 * CONFIG_RZI_MCUBOOT_DEFER_CONFIRM delegates confirmation to the application.
 * Failures before confirmation leave a test image eligible for rollback.
 *
 * Repeated calls preserve sessions, settings and callbacks. Retry this
 * entry point if startup fails. A UART failure after image confirmation
 * leaves the image confirmed. Check for success before using radio APIs.
 *
 * @retval 0 Shared infrastructure initialized.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @retval negative The first initialization or image confirmation error.
 *
 * @note Thread context only.
 */
__must_check int rzi_init(void);

/** @} */

#ifdef __cplusplus
}
#endif

#endif /* RZI_INIT_H */
