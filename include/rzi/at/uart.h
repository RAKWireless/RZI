/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Interrupt-driven UART I/O adapter for the RZI AT service.
 */
#ifndef RZI_AT_UART_H
#define RZI_AT_UART_H

#include <stdint.h>
#include <zephyr/device.h>
#include <zephyr/toolchain.h>

#include <rzi/at/at.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @defgroup rzi_at_uart RZI AT UART adapter
 * @ingroup rzi_at
 * @brief UART binding for the RZI AT service.
 * @since 0.1.0
 * @version 0.1.0
 * @{
 */

/**
 * @brief Initialize the AT service on an interrupt-driven UART.
 *
 * With CONFIG_RZI_AT_ADAPTER_UART, rzi_init() calls this function for the
 * rzi-at-uart alias. Applications should register their command arrays with
 * rzi_at_register_commands() and call rzi_init() once. A second UART
 * initialization returns -RZI_ERR_ALREADY. RZI takes exclusive ownership
 * of the UART receive callback on success.
 *
 * @param uart Ready UART device with interrupt-driven API support.
 * @param commands Optional application commands with the lifetime required by rzi_at_init().
 * @param count Number of commands. Pass NULL and 0 to omit the startup array.
 *
 * @return Zero when initialized, otherwise a negative RZI_ERR_* from device
 *         validation, the UART driver, or the AT service.
 *
 * @pre UART interrupt support is enabled and selected radio services are ready.
 * @note Thread context only.
 */
__must_check int rzi_at_uart_init(const struct device *uart, const struct rzi_at_command *commands,
				  size_t count);

/**
 * @brief Read the current AT UART baud rate.
 *
 * @param[out] baud_rate Destination.
 *
 * @retval 0 Baud rate stored.
 * @retval -RZI_ERR_NOT_READY The UART adapter is not initialized.
 * @retval -RZI_ERR_INVALID baud_rate is NULL.
 */
__must_check int rzi_at_uart_get_baud(uint32_t *baud_rate);

/**
 * @brief Set the AT UART baud rate.
 *
 * @param baud_rate Requested baud rate.
 *
 * @retval 0 Baud rate applied.
 * @retval -RZI_ERR_NOT_READY The UART adapter is not initialized.
 * @retval -RZI_ERR_INVALID baud_rate is zero.
 */
__must_check int rzi_at_uart_set_baud(uint32_t baud_rate);

/** @} */

#ifdef __cplusplus
}
#endif

#endif /* RZI_AT_UART_H */
