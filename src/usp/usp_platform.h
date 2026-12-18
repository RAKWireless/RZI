/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Shared Semtech USP platform layer used by the RZI USP backends.
 */
#ifndef RZI_USP_PLATFORM_H
#define RZI_USP_PLATFORM_H

#include <stdbool.h>
#include <stdint.h>

#include <smtc_modem_api.h>

struct device;

/**
 * Initialize the USP platform, the radio access controller and LoRa Basics
 * Modem and verify device/modem readiness before committing initialization.
 * Return 0 on success or a negative RZI_ERR_* value. Failed calls may be
 * retried; later calls after success return immediately. Thread context only.
 */
int rzi_usp_init(void);

/** Board readiness seam; weak default calls device_is_ready(). */
bool rzi_usp_radio_is_ready(const struct device *radio);

/** Serialize USP API calls with the USP engine thread. Recursive. */
void rzi_usp_lock(void);

/** Release rzi_usp_lock() and wake the engine to process queued work. */
void rzi_usp_unlock(void);

/** True only after the public initializer has successfully started the platform. */
bool rzi_usp_is_ready(void);

/** True while a P2P test excludes network activation. Caller holds the USP lock. */
bool rzi_lora_usp_test_active(void);

/** Built-in LoRaWAN consumer, called under the USP lock. */
void rzi_lorawan_usp_on_event(const smtc_modem_event_t *event);
/** Map an LBM return code to 0 or a negative RZI_ERR_* value. */
int rzi_usp_result(smtc_modem_return_code_t rc);

#endif /* RZI_USP_PLATFORM_H */
