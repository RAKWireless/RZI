/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Backend operations for LoRaWAN MAC requests.
 */
#ifndef RZI_LORAWAN_MAC_OPS_H
#define RZI_LORAWAN_MAC_OPS_H

#include <rzi/lorawan/lorawan.h>

/** Optional MAC-request operations. NULL members return -RZI_ERR_NOT_SUPPORTED. */
struct rzi_lorawan_mac_ops {
	int (*request_link_check)(void);
	int (*request_device_time)(void);
	int (*get_network_time)(struct rzi_lorawan_network_time *time);
	int (*request_ping_slot_info)(void);
};

#endif /* RZI_LORAWAN_MAC_OPS_H */
