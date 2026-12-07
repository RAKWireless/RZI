/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Read-only region capability bridge compiled with the modem's private configuration.
 */

#include "lorawan_api.h"
#include "smtc_real.h"

uint16_t rzi_usp_region_rate_mask(void)
{
	lr1_stack_mac_t *mac = lorawan_api_stack_mac_get(0);
	uint16_t mask = 0;

	for (uint8_t dr = 0; dr < 16; ++dr) {
		if (smtc_real_is_tx_dr_valid(mac->real, dr) == OKLORAWAN) {
			mask |= (uint16_t)(1U << dr);
		}
	}
	return mask;
}
