/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief This sample's port of the uplink log library onto RZI and Zephyr.
 *
 * Provides send, uptime, locking and TX-result bridging only. The library
 * keeps no flash state; cross-reboot records belong to the application.
 */
#ifndef UPLINK_LOG_RZI_H
#define UPLINK_LOG_RZI_H

#include <stdint.h>
#include <rzi/lorawan/lorawan.h>

#include <uplink_log.h>

/** Register the RZI port with the library. Call once from the main thread. */
int uplink_log_rzi_init(const struct uplink_log_options *options);

/** Pause sample-originated business and log uplinks. Safe from service callbacks. */
void uplink_log_rzi_set_paused(bool pause);
/** True while the sample's radio traffic is paused for FUOTA. */
bool uplink_log_rzi_paused(void);

/**
 * Forward every LoRaWAN event. Runs in the RZI dispatcher thread; it only
 * records state and wakes the thread blocked in uplink_log_rzi_wait().
 */
void uplink_log_rzi_on_lorawan_event(const struct rzi_lorawan_event *event);

/** Process due log transmissions; return milliseconds to the next deadline or UINT32_MAX. */
uint32_t uplink_log_rzi_process(void);

/** Wait up to wait_ms for a radio, journal or FUOTA service event. */
void uplink_log_rzi_wait(uint32_t wait_ms);

/** Wake the thread blocked in uplink_log_rzi_wait(). */
void uplink_log_rzi_wakeup(void);

/** RSSI in dBm of the last downlink, or -180 before any downlink. */
int16_t uplink_log_rzi_last_rssi(void);

/** SNR in dB of the last downlink. */
int8_t uplink_log_rzi_last_snr(void);

/** Uplinks reported as not sent since boot, saturating at 255. */
uint8_t uplink_log_rzi_tx_fail_count(void);

#endif /* UPLINK_LOG_RZI_H */
