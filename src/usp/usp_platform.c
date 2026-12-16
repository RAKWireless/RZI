/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Shared Semtech USP platform for LoRaWAN and raw LoRa.
 *
 * rzi_init() starts the radio access controller (RAC) and LoRa Basics
 * Modem (LBM) once. Both backends share the engine and its mutex and
 * attach their services before rzi_init() returns.
 */

#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/lorawan_lbm/lorawan_hal_init.h>
#include <zephyr/usp/smtc_sw_platform_helper.h>
#include <smtc_modem_api.h>
#include <smtc_modem_utilities.h>
#include <smtc_rac_api.h>
#include <rzi/err.h>

#include "usp_platform.h"

LOG_MODULE_REGISTER(rzi_usp, LOG_LEVEL_ERR);
BUILD_ASSERT(CONFIG_USP_THREADS_MUTEXES, "RZI needs USP serialization");

/* --- Startup state and radio readiness ------------------------------------ */

/* Readiness is atomic. The current attempt's error is protected by rac_api_mutex. */
static atomic_t usp_platform_ready;
static int startup_event_error;

/* Tests override this check to exercise initialization with an unavailable radio. */
__weak bool rzi_usp_radio_is_ready(const struct device *radio)
{
	return device_is_ready(radio);
}

/* --- Shared backend helpers ----------------------------------------------- */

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
	default:
		return -RZI_ERR_IO;
	}
}

/* The USP thread holds this same mutex while running the modem and RAC engines. */
void rzi_usp_lock(void)
{
	k_mutex_lock(&rac_api_mutex, K_FOREVER);
}

void rzi_usp_unlock(void)
{
	/* Release the shared mutex before waking the engine to process queued work. */
	k_mutex_unlock(&rac_api_mutex);
	smtc_modem_hal_wake_up();
}

bool rzi_usp_is_ready(void)
{
	return atomic_get(&usp_platform_ready) != 0;
}

/* --- Modem event delivery ------------------------------------------------- */

/*
 * The caller holds rac_api_mutex during startup and normal engine processing.
 * Drain all pending events even when the LoRaWAN backend is disabled.
 */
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
			int error = rzi_usp_result(rc);

			/* Save errors from synchronous callbacks for start_modem(). */
			if (!rzi_usp_is_ready()) {
				startup_event_error = error;
			}
			LOG_ERR("LBM event read failed (%d)", error);
			break;
		}

#ifdef CONFIG_RZI_LORAWAN_BACKEND_USP
		/* RESET belongs to the modem and has no LoRaWAN subscriber. */
		if (event.event_type != SMTC_MODEM_EVENT_RESET) {
			rzi_lorawan_usp_on_event(&event);
		}
#endif
	} while (pending > 0);
}

/* --- Platform initialization ---------------------------------------------- */

/* Called with rac_api_mutex held. Each retry starts with a clean error state. */
static int start_modem(void)
{
	smtc_modem_status_mask_t status;
	smtc_modem_return_code_t result;

	startup_event_error = 0;
	smtc_rac_init();
	smtc_modem_init(modem_event_callback);
	if (!smtc_is_modem_initialized()) {
		return -RZI_ERR_IO;
	}

	/* Probe the modem directly because a RESET event may arrive later. */
	result = smtc_modem_get_status(0, &status);
	if (result != SMTC_MODEM_RC_OK) {
		return rzi_usp_result(result);
	}
	return startup_event_error;
}

int rzi_usp_init(void)
{
	const struct device *radio = DEVICE_DT_GET(DT_CHOSEN(zephyr_lorawan_transceiver));
	int rc = 0;

	if (k_is_in_isr()) {
		return -RZI_ERR_ISR;
	}
	if (!rzi_usp_radio_is_ready(radio)) {
		return -RZI_ERR_NO_DEVICE;
	}

	if (rzi_usp_is_ready()) {
		return 0;
	}

	/* Wait for the USP thread to finish HAL setup before taking its engine lock. */
	SMTC_SW_PLATFORM_INIT();

	/* A concurrent caller may have completed startup while we waited. */
	rzi_usp_lock();
	if (!rzi_usp_is_ready()) {
		rc = start_modem();
		if (rc == 0) {
			atomic_set(&usp_platform_ready, 1);
		}
	}
	rzi_usp_unlock();
	return rc;
}
