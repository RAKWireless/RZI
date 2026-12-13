/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <zephyr/ztest.h>
#include <smtc_modem_api.h>
#include <smtc_modem_hal.h>
#include <smtc_rac_api.h>

#include "backend/usp/lorawan_backend_usp_priv.h"
#include "backend/usp/lorawan_backend_usp_lbm.h"
#include "usp_platform.h"

uint32_t smtc_modem_hal_get_time_in_ms(void)
{
	return k_uptime_get_32();
}

bool fail_rx_open;
unsigned int open_count;

uint8_t smtc_rac_open_radio(smtc_rac_priority_t priority)
{
	zassert_true(rzi_usp_is_ready(), "P2P allocated a radio before rzi_init()");
	if (fail_rx_open && priority == RAC_VERY_LOW_PRIORITY) {
		return UINT8_MAX;
	}
	open_count++;
	return priority;
}

smtc_rac_context_t *smtc_rac_get_context(uint8_t id)
{
	static smtc_rac_context_t tx, rx;

	return id == RAC_LOW_PRIORITY ? &tx : &rx;
}

smtc_rac_return_code_t smtc_rac_submit_radio_transaction(uint8_t id)
{
	ARG_UNUSED(id);
	return SMTC_RAC_SUCCESS;
}

smtc_rac_return_code_t smtc_rac_abort_radio_submit(uint8_t id)
{
	smtc_rac_get_context(id)->scheduler_config.callback_post_radio_transaction(
		RP_STATUS_TASK_ABORTED);
	return SMTC_RAC_SUCCESS;
}

smtc_rac_return_code_t smtc_rac_close_radio(uint8_t id)
{
	open_count--;
	ARG_UNUSED(id);
	return SMTC_RAC_SUCCESS;
}

uint16_t rzi_usp_region_rate_mask(uint8_t stack_id)
{
	ARG_UNUSED(stack_id);
	/* The simulated modem supports DR0 through DR5. */
	return BIT_MASK(6);
}

const struct rzi_lorawan_network_ops usp_network_ops;
const struct rzi_lorawan_session_ops usp_session_ops;

smtc_modem_return_code_t smtc_modem_set_deveui(uint8_t stack, const uint8_t eui[8])
{
	ARG_UNUSED(stack);
	ARG_UNUSED(eui);
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_set_joineui(uint8_t stack, const uint8_t eui[8])
{
	ARG_UNUSED(stack);
	ARG_UNUSED(eui);
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_set_appkey(uint8_t stack, const uint8_t key[16])
{
	ARG_UNUSED(stack);
	ARG_UNUSED(key);
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_set_nwkkey(uint8_t stack, const uint8_t key[16])
{
	ARG_UNUSED(stack);
	ARG_UNUSED(key);
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_set_channel_mask(uint8_t stack, const uint8_t *mask,
						     uint8_t size)
{
	ARG_UNUSED(stack);
	ARG_UNUSED(mask);
	ARG_UNUSED(size);
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_debug_connect_with_abp(uint8_t stack, uint32_t addr,
							   uint8_t nwk[16], uint8_t app[16])
{
	ARG_UNUSED(stack);
	ARG_UNUSED(addr);
	ARG_UNUSED(nwk);
	ARG_UNUSED(app);
	return SMTC_MODEM_RC_OK;
}

void rzi_usp_lbm_select_otaa(uint8_t stack)
{
	ARG_UNUSED(stack);
}

smtc_modem_return_code_t smtc_modem_join_network(uint8_t stack)
{
	ARG_UNUSED(stack);
	return SMTC_MODEM_RC_OK;
}

unsigned int leave_calls;

smtc_modem_return_code_t smtc_modem_leave_network(uint8_t stack)
{
	ARG_UNUSED(stack);
	leave_calls++;
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t
smtc_modem_class_b_set_ping_slot_periodicity(uint8_t stack,
					     smtc_modem_class_b_ping_slot_periodicity_t periodicity)
{
	ARG_UNUSED(stack);
	ARG_UNUSED(periodicity);
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_class_b_get_ping_slot_periodicity(
	uint8_t stack, smtc_modem_class_b_ping_slot_periodicity_t *periodicity)
{
	ARG_UNUSED(stack);
	*periodicity = 0;
	return SMTC_MODEM_RC_OK;
}
