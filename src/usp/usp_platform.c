/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Shared Semtech USP platform layer used by the RZI USP backends.
 */

#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/lorawan_lbm/lorawan_hal_init.h>
#include <zephyr/usp/smtc_sw_platform_helper.h>
#include <smtc_modem_api.h>
#include <smtc_modem_utilities.h>
#include <smtc_rac_api.h>
#include <rzi/err.h>

#include "usp_platform.h"

/* usp_zephyr v1.2.1 registers the usp log module in smtc_sw_platform_helper.c. */
LOG_MODULE_DECLARE(usp, CONFIG_USP_LOG_LEVEL);
BUILD_ASSERT(CONFIG_USP_THREADS_MUTEXES, "RZI needs USP serialization");

/* Take usp_lifecycle_lock before rac_api_mutex when both are needed. */
static K_MUTEX_DEFINE(usp_lifecycle_lock);
static bool initialized;

/* Event delivery and handler registration are serialized by rac_api_mutex. */
static bool has_seen_reset;
static bool has_buffered_reset;
static smtc_modem_event_t buffered_reset_event;
static rzi_usp_event_handler_t handler;

/* Tests override this check to exercise initialization with an unavailable radio. */
__weak bool rzi_usp_radio_is_ready(const struct device *radio)
{
	return device_is_ready(radio);
}

int rzi_usp_result(smtc_modem_return_code_t rc)
{
	switch (rc) {
	case SMTC_MODEM_RC_OK:
		return RZI_SUCCESS;
	case SMTC_MODEM_RC_NOT_INIT:
		return -RZI_ERR_NOT_READY;
	case SMTC_MODEM_RC_INVALID:
	case SMTC_MODEM_RC_INVALID_STACK_ID:
		return -RZI_ERR_INVALID;
	case SMTC_MODEM_RC_BUSY:
		return -RZI_ERR_BUSY;
	case SMTC_MODEM_RC_NO_TIME:
	case SMTC_MODEM_RC_NO_EVENT:
		return -RZI_ERR_NO_DATA;
	case SMTC_MODEM_RC_FAIL:
	default:
		return -RZI_ERR_IO;
	}
}

void rzi_usp_lock(void)
{
	k_mutex_lock(&rac_api_mutex, K_FOREVER);
}

void rzi_usp_unlock(void)
{
	k_mutex_unlock(&rac_api_mutex);
	smtc_modem_hal_wake_up();
}

/* Drain the modem queue; a single notification can cover several events. */
static void modem_event_callback(void)
{
	smtc_modem_event_t event;
	uint8_t pending = 0;

	do {
		smtc_modem_return_code_t rc = smtc_modem_get_event(&event, &pending);

		if (rc == SMTC_MODEM_RC_NO_EVENT) {
			break;
		}
		if (rc != SMTC_MODEM_RC_OK) {
			if (handler != NULL) {
				handler(NULL, rzi_usp_result(rc));
			}
			break;
		}
		if (event.event_type == SMTC_MODEM_EVENT_RESET) {
			has_seen_reset = true;
			if (handler == NULL) {
				/* RESET can arrive before the LoRaWAN backend attaches. */
				buffered_reset_event = event;
				has_buffered_reset = true;
			}
		}
		if (handler != NULL) {
			handler(&event, 0);
		}
	} while (pending > 0);
}

bool rzi_usp_set_event_handler(rzi_usp_event_handler_t next)
{
	handler = next;
	if (handler == NULL) {
		return false;
	}
	if (has_buffered_reset) {
		has_buffered_reset = false;
		handler(&buffered_reset_event, 0);
		return false;
	}
	/* No replay: tell the backend whether the modem has already reset. */
	return has_seen_reset;
}

/* Platform lifetime: initialize once, then share the engine across backend users. */
int rzi_usp_init(void)
{
	const struct device *radio = DEVICE_DT_GET(DT_CHOSEN(zephyr_lorawan_transceiver));
	smtc_modem_status_mask_t status;
	int rc = 0;

	if (k_is_in_isr()) {
		return -RZI_ERR_ISR;
	}
	if (!rzi_usp_radio_is_ready(radio)) {
		return -RZI_ERR_NO_DEVICE;
	}

	k_mutex_lock(&usp_lifecycle_lock, K_FOREVER);
	if (!initialized) {
		SMTC_SW_PLATFORM_INIT();
		rzi_usp_lock();
		has_seen_reset = false;
		has_buffered_reset = false;
		smtc_rac_init();
		smtc_modem_init(modem_event_callback);
		if (!smtc_is_modem_initialized()) {
			rc = -RZI_ERR_IO;
		} else {
			rc = rzi_usp_result(smtc_modem_get_status(0, &status));
		}
		initialized = rc == 0;
		if (rc != 0) {
			has_seen_reset = false;
		}
		rzi_usp_unlock();
	}
	k_mutex_unlock(&usp_lifecycle_lock);
	return rc;
}
