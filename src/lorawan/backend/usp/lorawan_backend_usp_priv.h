/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Private helpers shared by the USP LoRaWAN backend.
 */
#ifndef RZI_LORAWAN_BACKEND_USP_PRIV_H
#define RZI_LORAWAN_BACKEND_USP_PRIV_H

#include <stdbool.h>

#include <smtc_modem_api.h>

#include "../lorawan_backend.h"
#include "usp_platform.h"

#define RZI_LORAWAN_USP_STACK_ID 0

/** Take the USP lock; fails with -RZI_ERR_NOT_READY before LBM reported RESET. */
int rzi_lorawan_usp_enter(void);
/** Release the lock taken by rzi_lorawan_usp_enter() and return rc. */
int rzi_lorawan_usp_finish(int rc);
/** With the lock held: -RZI_ERR_NOT_JOINED unless a session is active. */
int rzi_lorawan_usp_require_joined(void);
void rzi_lorawan_usp_publish(const struct rzi_lorawan_backend_event *event);
void rzi_lorawan_usp_handle_mac_result(const smtc_modem_event_t *source);
bool rzi_lorawan_usp_tx_pending(void);
/* Called under the USP lock after LBM accepts an uplink. */
void rzi_lorawan_usp_uplink_accepted(void);
enum rzi_lorawan_class_b_state rzi_lorawan_usp_class_b_state(void);

int usp_get_class(enum rzi_lorawan_class *device_class);
uint16_t rzi_usp_region_rate_mask(void);

int usp_set_class(enum rzi_lorawan_class device_class);
int usp_is_busy(bool *busy);

extern const struct rzi_lorawan_network_ops usp_network_ops;
extern const struct rzi_lorawan_session_ops usp_session_ops;
extern const struct rzi_lorawan_class_b_ops usp_class_b_ops;
extern const struct rzi_lorawan_mac_ops usp_mac_ops;
extern const struct rzi_lorawan_multicast_ops usp_multicast_ops;
extern const struct rzi_lorawan_certification_ops usp_cert_ops;

#endif /* RZI_LORAWAN_BACKEND_USP_PRIV_H */
