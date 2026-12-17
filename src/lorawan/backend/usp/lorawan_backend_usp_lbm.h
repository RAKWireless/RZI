/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief LoRa Basics Modem internals that the public modem API does not cover.
 *
 * The modem target compiles accesses to private types in lorawan_backend_usp_lbm.c.
 * lbm_checks.cmake verifies the LBM prototypes repeated below.
 */
#ifndef RZI_LORAWAN_BACKEND_USP_LBM_H
#define RZI_LORAWAN_BACKEND_USP_LBM_H

#include <stdbool.h>
#include <stdint.h>

#include <smtc_secure_element.h>

/* These operations require the modem's private headers and the USP lock. */
bool rzi_usp_lbm_clear_session(uint8_t stack_id);
void rzi_usp_lbm_select_otaa(uint8_t stack_id);
bool rzi_usp_lbm_join_running(uint8_t stack_id);
bool rzi_usp_lbm_duty_cycle_enabled(void);
uint16_t rzi_usp_region_rate_mask(uint8_t stack_id);

bool rzi_usp_lbm_otaa_net_id(uint8_t stack_id, uint32_t *net_id);
bool rzi_usp_lbm_active_channels(uint8_t stack_id, uint8_t *mask, uint8_t bytes);
uint8_t rzi_usp_lbm_delay_s(uint8_t stack_id, bool join);
uint8_t rzi_usp_lbm_rx2_dr(uint8_t stack_id);
uint32_t rzi_usp_lbm_rx2_frequency(uint8_t stack_id);

/* Beacon bytes stay private. No pointer to the radio planner escapes the lock. */
struct rzi_usp_beacon_frame {
	uint8_t sf;
	uint8_t size;
	uint8_t data[23];
};

uint8_t rzi_usp_lbm_beacon_dr(uint8_t stack_id);
uint32_t rzi_usp_lbm_beacon_frequency(uint8_t stack_id);
uint32_t rzi_usp_lbm_beacon_count(uint8_t stack_id);
bool rzi_usp_lbm_beacon_frame(uint8_t stack_id, struct rzi_usp_beacon_frame *frame);

/* smtc_modem_core/lorawan_api/lorawan_api.h */
uint8_t lorawan_api_next_power_get(uint8_t stack_id);
uint16_t lorawan_api_devnonce_get(uint8_t stack_id);
uint32_t lorawan_api_devaddr_get(uint8_t stack_id);
uint8_t lorawan_api_next_dr_get(uint8_t stack_id);
uint32_t lorawan_api_next_join_time_second_get(uint8_t stack_id);
void lorawan_api_set_no_rx_packet_threshold(uint16_t no_rx_packet_reset_threshold,
					    uint8_t stack_id);
uint16_t lorawan_api_get_no_rx_packet_threshold(uint8_t stack_id);

#ifdef CONFIG_LORA_BASICS_MODEM_FUOTA_V2
/* lorawan_packages/fragmented_data_block_transport/lorawan_fragmentation_package.h */
void lorawan_fragmentation_package_get_file_size(uint8_t stack_id, uint32_t *file_size);
#endif

#endif /* RZI_LORAWAN_BACKEND_USP_LBM_H */
