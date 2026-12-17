/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief RZI LoRaWAN certification-mode API.
 */
#ifndef RZI_LORAWAN_CERTIFICATION_H
#define RZI_LORAWAN_CERTIFICATION_H

#include <stdbool.h>
#include <zephyr/toolchain.h>

#include <rzi/err.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @ingroup rzi_lorawan
 *  @{
 */

/**
 * @brief Read whether LoRaWAN certification mode is enabled.
 *
 * @param[out] enabled True when certification mode is running.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID enabled is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support certification mode.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_certification_mode(bool *enabled);

/**
 * @brief Enable or disable LoRaWAN certification mode.
 *
 * @param enabled True to enable certification mode.
 *
 * @retval 0 Setting applied.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support certification mode.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_set_certification_mode(bool enabled);

/**
 * @brief Read whether the LoRaWAN certification FPort is enabled.
 *
 * The port permission is independent of certification mode. Both must be
 * enabled for the modem to process new certification commands.
 *
 * @param[out] enabled FPort 224 permission on success.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID enabled is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this setting.
 * @retval -RZI_ERR_BUSY The modem is busy.
 * @retval -RZI_ERR_IO The backend operation failed.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_certification_port_enabled(bool *enabled);

/**
 * @brief Enable or disable the LoRaWAN certification FPort.
 *
 * The permission defaults to true at modem service startup. Changing it
 * does not start or stop certification mode. While in certification mode,
 * a disabled port discards new FPort 224 commands before parsing.
 *
 * @param enabled True to allow new certification commands on FPort 224.
 *
 * @retval 0 Setting applied.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this setting.
 * @retval -RZI_ERR_BUSY The modem is busy.
 * @retval -RZI_ERR_IO The backend operation failed.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_set_certification_port_enabled(bool enabled);

/** @} */

#ifdef __cplusplus
}
#endif

#endif /* RZI_LORAWAN_CERTIFICATION_H */
