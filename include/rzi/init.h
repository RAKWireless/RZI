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
 * P2P services. No join, send, receive or test is started by this call.
 * Start the AT worker separately after successful initialization.
 *
 * With MCUboot scratch swap and image management enabled, the last step
 * confirms the running image before the application joins a network unless
 * CONFIG_RZI_MCUBOOT_DEFER_CONFIRM delegates confirmation to the application.
 * Failures before confirmation leave a test image eligible for rollback.
 *
 * Repeated calls preserve sessions, settings and callbacks. Retry this
 * entry point if startup fails. Check for success before using radio APIs.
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
