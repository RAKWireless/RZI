/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Private LoRaWAN callback snapshots and dispatch.
 */
#ifndef RZI_LORAWAN_CALLBACKS_H
#define RZI_LORAWAN_CALLBACKS_H

#include <rzi/lorawan/lorawan.h>

struct rzi_lorawan_subscribers {
	struct rzi_lorawan_callbacks entries[CONFIG_RZI_LORAWAN_MAX_CALLBACKS];
	size_t count;
};

void rzi_lorawan_callbacks_snapshot(struct rzi_lorawan_subscribers *snapshot);
void rzi_lorawan_callbacks_clear(void);

#endif /* RZI_LORAWAN_CALLBACKS_H */
