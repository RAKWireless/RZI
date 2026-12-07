/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/sys/util.h>
#include <smtc_modem_api.h>

#include "backend/usp/lorawan_backend_usp_priv.h"
#include "backend/usp/lorawan_backend_usp_lbm.h"

uint16_t rzi_usp_region_rate_mask(void)
{
	/* The simulated modem supports DR0 through DR5. */
	return BIT_MASK(6);
}

const struct rzi_lorawan_network_ops usp_network_ops;
const struct rzi_lorawan_session_ops usp_session_ops;

int usp_is_busy(bool *busy)
{
	*busy = false;
	return 0;
}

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

smtc_modem_return_code_t smtc_modem_set_join_duty_cycle_backoff_bypass(uint8_t stack, bool enable)
{
	ARG_UNUSED(stack);
	ARG_UNUSED(enable);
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

void lorawan_api_set_activation_mode(int mode, uint8_t stack)
{
	ARG_UNUSED(mode);
	ARG_UNUSED(stack);
}

smtc_modem_return_code_t smtc_modem_join_network(uint8_t stack)
{
	ARG_UNUSED(stack);
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_leave_network(uint8_t stack)
{
	ARG_UNUSED(stack);
	return SMTC_MODEM_RC_OK;
}

smtc_modem_return_code_t smtc_modem_get_modem_version(smtc_modem_version_t *version)
{
	*version = (smtc_modem_version_t){0};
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
