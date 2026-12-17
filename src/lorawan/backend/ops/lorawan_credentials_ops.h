/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Backend operations for LoRaWAN identity and provisioning.
 */
#ifndef RZI_LORAWAN_CREDENTIALS_OPS_H
#define RZI_LORAWAN_CREDENTIALS_OPS_H

#include <stdint.h>

struct rzi_lorawan_join_otaa;

/**
 * All members are optional. Missing EUI readers use the stored value.
 * Clearing credentials requires the OTAA setter to recover a partial clear.
 */
struct rzi_lorawan_credentials_ops {
	/** Read the active DevEUI in network registration byte order. */
	int (*get_dev_eui)(uint8_t eui[8]);
	/** Read the active JoinEUI in network registration byte order. */
	int (*get_join_eui)(uint8_t eui[8]);
	/** Synchronously apply only the selected rzi_lorawan_otaa_field bits. */
	int (*set_otaa_credentials)(const struct rzi_lorawan_join_otaa *otaa, uint8_t fields);
	/** Clear the idle backend identity and unicast keys without activating ABP. */
	int (*clear_credentials)(void);
};

#endif /* RZI_LORAWAN_CREDENTIALS_OPS_H */
