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

/** Acquire the USP lock and check service readiness under it.
 * Returns 0 with the lock held, or -RZI_ERR_NOT_READY with the lock released.
 */
int rzi_lorawan_usp_lock(void);
/** Release the held USP lock and return rc unchanged. */
int rzi_lorawan_usp_unlock(int rc);
/** With the lock held: -RZI_ERR_NOT_JOINED unless a session is active. */
int rzi_lorawan_usp_require_joined(void);

/* Event state and routing. Call under the USP lock, except for the FIFO reader. */
void rzi_lorawan_usp_reset_traffic(void);
rzi_lorawan_event_sink_t rzi_lorawan_usp_set_event_sink(rzi_lorawan_event_sink_t sink);
void rzi_lorawan_usp_publish(const struct rzi_lorawan_backend_event *event);
bool rzi_lorawan_usp_tx_pending(void);
void rzi_lorawan_usp_uplink_accepted(enum rzi_lorawan_message_type type, uint32_t id);
int usp_get_downlink(struct rzi_lorawan_downlink *downlink, uint8_t *data, uint8_t *remaining);

/* Live modem parameters and radio configuration. */
int usp_get_active_channel_mask(uint16_t *mask);
int usp_get_tx_power(uint8_t *tx_power);
int usp_get_rx_delay(bool join, bool second, uint32_t *delay_ms);
int usp_get_rx2_data_rate(enum rzi_lorawan_data_rate *data_rate);
int usp_get_rx2_frequency(uint32_t *frequency_hz);
int usp_get_dev_nonce(uint16_t *dev_nonce);
int usp_get_join_backoff_bypass(bool *enabled);
int usp_set_join_backoff_bypass(bool enabled);
int usp_get_public_network(bool *enabled);
int usp_set_public_network(bool enabled);
int usp_get_lbt(bool *enabled);
int usp_set_lbt(bool enabled);
int usp_get_lbt_rssi(int16_t *rssi_dbm);
int usp_set_lbt_rssi(int16_t rssi_dbm);
int usp_get_lbt_scan_time(uint32_t *time_ms);
int usp_set_lbt_scan_time(uint32_t time_ms);

/* Device class operations and modem notifications. */
int usp_get_class(enum rzi_lorawan_class *device_class);
int usp_set_class(enum rzi_lorawan_class device_class);
void rzi_lorawan_usp_reset_class(void);
void rzi_lorawan_usp_handle_class_b_status(const smtc_modem_event_t *source);
void rzi_lorawan_usp_handle_mac_result(const smtc_modem_event_t *source);

#ifdef CONFIG_RZI_LORAWAN_FUOTA
void rzi_lorawan_usp_fuota_register(bool enable);
void rzi_lorawan_usp_fuota_reset_image(void);
void rzi_lorawan_usp_handle_fuota_event(const smtc_modem_event_t *source);
extern const struct rzi_lorawan_fuota_ops usp_fuota_ops;
#endif

/* Operation tables assembled in lorawan_backend_usp.c. */
extern const struct rzi_lorawan_network_ops usp_network_ops;
extern const struct rzi_lorawan_session_ops usp_session_ops;
extern const struct rzi_lorawan_class_b_ops usp_class_b_ops;
extern const struct rzi_lorawan_mac_ops usp_mac_ops;
extern const struct rzi_lorawan_multicast_ops usp_multicast_ops;
extern const struct rzi_lorawan_certification_ops usp_cert_ops;

#endif /* RZI_LORAWAN_BACKEND_USP_PRIV_H */
