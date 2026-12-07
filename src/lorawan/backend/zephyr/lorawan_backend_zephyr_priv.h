/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Private helpers shared by the Zephyr LoRaWAN backend.
 */
#ifndef RZI_LORAWAN_BACKEND_ZEPHYR_PRIV_H
#define RZI_LORAWAN_BACKEND_ZEPHYR_PRIV_H

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <rzi/err.h>

#include "../lorawan_backend.h"

/**
 * Map a Zephyr LoRaWAN return value.
 *
 * The native stack uses ENETDOWN when no session is active. That conversion
 * stays in this backend; the generic mapper treats ENETDOWN as not ready.
 */
static inline int rzi_lorawan_zephyr_err(int rc)
{
	if (rc == -ENETDOWN) {
		return -RZI_ERR_NOT_JOINED;
	}
	return rzi_err_from_errno(rc);
}

int rzi_lorawan_zephyr_mib_dev_addr(uint32_t *dev_addr);
int rzi_lorawan_zephyr_mib_nwk_skey(uint8_t key[16]);
int rzi_lorawan_zephyr_mib_app_skey(uint8_t key[16]);
int rzi_lorawan_zephyr_mib_set_channels(uint16_t mask[6]);
int rzi_lorawan_zephyr_lock_active(void);
void rzi_lorawan_zephyr_unlock(void);
bool rzi_lorawan_zephyr_busy(void);
enum rzi_lorawan_region rzi_lorawan_zephyr_region(void);
uint16_t rzi_lorawan_zephyr_dev_nonce(void);
void rzi_lorawan_zephyr_set_dev_nonce(uint16_t dev_nonce);
void rzi_lorawan_zephyr_set_class(enum rzi_lorawan_class device_class);
void rzi_lorawan_zephyr_publish(const struct rzi_lorawan_backend_event *event);

int zephyr_get_class(enum rzi_lorawan_class *device_class);
int zephyr_region_rates(uint16_t *mask);
int zephyr_is_busy(bool *busy);

extern const struct rzi_lorawan_network_ops zephyr_network_ops;
extern const struct rzi_lorawan_session_ops zephyr_session_ops;
extern const struct rzi_lorawan_mac_ops zephyr_mac_ops;

#endif /* RZI_LORAWAN_BACKEND_ZEPHYR_PRIV_H */
