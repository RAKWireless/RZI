/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Internal startup contract for radio services selected at build time.
 */
#ifndef RZI_RADIO_SERVICES_H
#define RZI_RADIO_SERVICES_H

#include <stdbool.h>

int rzi_lora_prepare(void);
int rzi_lorawan_prepare(void);
bool rzi_radio_services_ready(void);

#endif /* RZI_RADIO_SERVICES_H */
