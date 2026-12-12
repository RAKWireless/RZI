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
 * Prepares storage when enabled and initializes the shared USP radio engine
 * when a USP backend is built. It does not start the LoRaWAN, raw LoRa, or
 * AT service, join a network, or start a radio transaction.
 *
 * Call this during application startup before starting a USP radio service
 * or an AT worker that uses one. Neither radio service initializes the
 * engine on the caller's behalf.
 *
 * Repeated calls are idempotent. After a failed call, a later call retries
 * initialization.
 *
 * @retval 0 Shared infrastructure initialized.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @retval negative The first infrastructure initialization error.
 *
 * @note Thread context only.
 */
__must_check int rzi_init(void);

/** @} */

#ifdef __cplusplus
}
#endif

#endif /* RZI_INIT_H */
