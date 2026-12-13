/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Access LBM structures and enums with the modem target's private configuration.
 */

#include "lorawan_api.h"
#include "modem_supervisor_light.h"
#include "smtc_real.h"
#include "smtc_duty_cycle.h"

#include "lorawan_backend_usp_lbm.h"

void rzi_usp_lbm_select_otaa(uint8_t stack_id)
{
	lorawan_api_set_activation_mode(ACTIVATION_MODE_OTAA, stack_id);
}

bool rzi_usp_lbm_join_running(uint8_t stack_id)
{
	const stask_manager *supervisor = modem_supervisor_get_task();

	/*
	 * Under the engine lock, next_task_id identifies the launched task through
	 * its update (including RX1/RX2). A future retry leaves it idle or owned
	 * by another task, even though the modem still reports JOINING.
	 */
	return supervisor->next_task_id == JOIN_TASK + stack_id * NUMBER_OF_TASKS;
}

bool rzi_usp_lbm_duty_cycle_enabled(void)
{
	return smtc_duty_cycle_enable_get() == SMTC_DTC_ENABLED;
}

uint16_t rzi_usp_region_rate_mask(uint8_t stack_id)
{
	lr1_stack_mac_t *mac = lorawan_api_stack_mac_get(stack_id);
	uint16_t mask = 0;

	for (uint8_t dr = 0; dr < 16; ++dr) {
		if (smtc_real_is_tx_dr_valid(mac->real, dr) == OKLORAWAN) {
			mask |= (uint16_t)(1U << dr);
		}
	}
	return mask;
}
