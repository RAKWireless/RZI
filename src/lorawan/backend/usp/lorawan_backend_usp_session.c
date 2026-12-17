/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief USP/LBM OTAA session identity readback.
 */

#include <stdint.h>

#include "lorawan_backend_usp_priv.h"
#include "lorawan_backend_usp_lbm.h"

static int usp_get_net_id(uint32_t *net_id)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	bool available = rzi_usp_lbm_otaa_net_id(RZI_LORAWAN_USP_STACK_ID, net_id);

	return rzi_lorawan_usp_unlock(available ? 0 : -RZI_ERR_NO_DATA);
}

static int usp_get_dev_addr(uint32_t *dev_addr)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	*dev_addr = lorawan_api_devaddr_get(RZI_LORAWAN_USP_STACK_ID);
	return rzi_lorawan_usp_unlock(0);
}

static int usp_copy_session_key(smtc_se_key_identifier_t key_id, uint8_t *key)
{
	smtc_se_return_code_t se_rc;
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	se_rc = smtc_secure_element_get_key(key_id, key, RZI_LORAWAN_USP_STACK_ID);
	if (se_rc == SMTC_SE_RC_SUCCESS) {
		return rzi_lorawan_usp_unlock(0);
	}
	if (se_rc == SMTC_SE_RC_ERROR) {
		return rzi_lorawan_usp_unlock(-RZI_ERR_NOT_SUPPORTED);
	}
	return rzi_lorawan_usp_unlock(-RZI_ERR_IO);
}

static int usp_get_nwk_skey(uint8_t *key)
{
	return usp_copy_session_key(SMTC_SE_NWK_S_ENC_KEY, key);
}

static int usp_get_app_skey(uint8_t *key)
{
	return usp_copy_session_key(SMTC_SE_APP_S_KEY, key);
}

const struct rzi_lorawan_session_ops usp_session_ops = {
	.get_net_id = usp_get_net_id,
	.get_dev_nonce = usp_get_dev_nonce,
	.get_dev_addr = usp_get_dev_addr,
	.get_nwk_skey = usp_get_nwk_skey,
	.get_app_skey = usp_get_app_skey,
};
