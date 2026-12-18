/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Internal startup and event delivery for the enabled radio services.
 */
#ifndef RZI_RADIO_SERVICES_H
#define RZI_RADIO_SERVICES_H

#include <stdbool.h>

int rzi_lora_prepare(void);
int rzi_lorawan_prepare(void);
bool rzi_radio_services_ready(void);

/* Producers store the result before waking the shared callback thread. */
void rzi_radio_dispatch_wake(void);
bool rzi_lorawan_dispatch_one(void);
bool rzi_lora_dispatch_one(void);

#endif /* RZI_RADIO_SERVICES_H */
