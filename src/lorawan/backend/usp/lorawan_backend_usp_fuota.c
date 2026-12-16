/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief USP FUOTA events, firmware management and image access.
 */

#include <zephyr/logging/log.h>
#include <zephyr/lorawan_lbm/lorawan_hal_init.h>
#include <smtc_modem_hal.h>
#include <rzi/version.h>

#include "lorawan_backend_usp_priv.h"
#include "lorawan_backend_usp_lbm.h"

LOG_MODULE_DECLARE(rzi_lorawan, LOG_LEVEL_WRN);

#define STACK_ID RZI_LORAWAN_USP_STACK_ID

#define FMP_IMAGE_VALID 3U
static bool modem_fuota_image_ready;

void rzi_lorawan_usp_fuota_reset_image(void)
{
	modem_fuota_image_ready = false;
}

/* --- Modem events for the FUOTA service ----------------------------------- */

/* FUOTA progress goes to the internal service through its own event type. */
static void publish_fuota(enum rzi_lorawan_backend_fuota_kind kind, bool successful,
			  uint32_t image_size)
{
	const struct rzi_lorawan_backend_event event = {
		.kind = RZI_LORAWAN_BACKEND_FUOTA,
		.payload.fuota.kind = kind,
		.payload.fuota.successful = successful,
		.payload.fuota.image_size = image_size,
	};

	rzi_lorawan_usp_publish(&event);
}

void rzi_lorawan_usp_handle_fuota_event(const smtc_modem_event_t *source)
{
	switch (source->event_type) {
	case SMTC_MODEM_EVENT_LORAWAN_MAC_TIME:
		if (source->event_data.lorawan_mac_time.status ==
		    SMTC_MODEM_EVENT_MAC_REQUEST_ANSWERED) {
			publish_fuota(RZI_LORAWAN_BACKEND_FUOTA_MAC_TIME_SYNCED, true, 0);
		}
		break;
	case SMTC_MODEM_EVENT_ALCSYNC_TIME:
		publish_fuota(RZI_LORAWAN_BACKEND_FUOTA_CLOCK_SYNCED, true, 0);
		break;
	case SMTC_MODEM_EVENT_NEW_MULTICAST_SESSION_CLASS_C:
	case SMTC_MODEM_EVENT_NEW_MULTICAST_SESSION_CLASS_B:
		publish_fuota(RZI_LORAWAN_BACKEND_FUOTA_SESSION_STARTED, true, 0);
		break;
	case SMTC_MODEM_EVENT_NO_MORE_MULTICAST_SESSION_CLASS_C:
	case SMTC_MODEM_EVENT_NO_MORE_MULTICAST_SESSION_CLASS_B:
		publish_fuota(RZI_LORAWAN_BACKEND_FUOTA_SESSION_ENDED, true, 0);
		break;
	case SMTC_MODEM_EVENT_LORAWAN_FUOTA_DONE: {
		uint32_t size = 0;

		modem_fuota_image_ready = source->event_data.fuota_status.successful;
#ifdef CONFIG_LORA_BASICS_MODEM_FUOTA_V2
		if (modem_fuota_image_ready) {
			lorawan_fragmentation_package_get_file_size(STACK_ID, &size);
		}
#endif
		publish_fuota(RZI_LORAWAN_BACKEND_FUOTA_TRANSFER_DONE, modem_fuota_image_ready,
			      size);
		break;
	}
	case SMTC_MODEM_EVENT_FIRMWARE_MANAGEMENT:
		if (source->event_data.fmp.status == SMTC_MODEM_EVENT_FMP_REBOOT_IMMEDIATELY) {
			publish_fuota(RZI_LORAWAN_BACKEND_FUOTA_REBOOT_REQUESTED, true, 0);
		} else if (source->event_data.fmp.status != SMTC_MODEM_EVENT_FMP_CANCEL_REBOOT) {
			LOG_ERR("Invalid LBM firmware management status %u",
				(unsigned int)source->event_data.fmp.status);
		}
		break;
	default:
		break;
	}
}

/* --- Firmware management callbacks ---------------------------------------- */

/* LBM queries these callbacks for firmware management responses. */
static uint32_t usp_fuota_hw_version(void)
{
	return CONFIG_RZI_LORAWAN_FUOTA_HW_VERSION;
}

static uint32_t usp_fuota_fw_version(void)
{
	return ((uint32_t)RZI_VERSION_MAJOR << 16) | ((uint32_t)RZI_VERSION_MINOR << 8) |
	       RZI_VERSION_PATCH;
}

static uint8_t usp_fuota_fw_status(void)
{
	return modem_fuota_image_ready ? FMP_IMAGE_VALID : 0U;
}

static uint32_t usp_fuota_next_fw_version(void)
{
	return usp_fuota_fw_version() + 1U;
}

static uint8_t usp_fuota_delete_status(uint32_t version)
{
	ARG_UNUSED(version);
	return 0U;
}

static struct lorawan_fuota_cb usp_fuota_cb = {
	.get_hw_version = usp_fuota_hw_version,
	.get_fw_version = usp_fuota_fw_version,
	.get_fw_status_available = usp_fuota_fw_status,
	.get_next_fw_version = usp_fuota_next_fw_version,
	.get_fw_delete_status = usp_fuota_delete_status,
};

void rzi_lorawan_usp_fuota_register(bool enable)
{
	lorawan_register_fuota_callbacks(enable ? &usp_fuota_cb : NULL);
}

/* --- Clock synchronization and image access ------------------------------- */

static int usp_fuota_start_clock_sync(void)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_start_alcsync_service(STACK_ID));
	if (rc == 0) {
		/* LBM's multicast scheduler prefers valid MAC time over ALCSync time. */
		(void)smtc_modem_trig_lorawan_mac_request(STACK_ID,
							  SMTC_MODEM_LORAWAN_MAC_REQ_DEVICE_TIME);
	}
	return rzi_lorawan_usp_unlock(rc);
}

static int usp_fuota_get_image_size(size_t *size)
{
#ifdef CONFIG_LORA_BASICS_MODEM_FUOTA_V2
	uint32_t file_size = 0;

	if (size == NULL) {
		return -RZI_ERR_INVALID;
	}
	lorawan_fragmentation_package_get_file_size(STACK_ID, &file_size);
	if (file_size == 0U) {
		return -RZI_ERR_NO_DATA;
	}
	*size = file_size;
	return 0;
#else
	ARG_UNUSED(size);
	return -RZI_ERR_NO_DATA;
#endif
}

static int usp_fuota_read_image(uint32_t offset, uint8_t *buffer, size_t size)
{
	smtc_modem_hal_context_restore(CONTEXT_FUOTA, offset, buffer, (uint32_t)size);
	return 0;
}

static int usp_fuota_reboot(void)
{
	smtc_modem_hal_reset_mcu();
	return 0;
}

static int usp_fuota_stop_multicast(uint8_t group_id)
{
	bool active = false;
	uint32_t frequency = 0U;
	uint8_t data_rate = 0U;
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_multicast_class_c_stop_session(
		STACK_ID, (smtc_modem_mc_grp_id_t)group_id));
	if (rc == 0) {
		rc = rzi_usp_result(smtc_modem_multicast_class_c_get_session_status(
			STACK_ID, (smtc_modem_mc_grp_id_t)group_id, &active, &frequency,
			&data_rate));
		if (rc == 0 && active) {
			rc = -RZI_ERR_BUSY;
		}
	}
	return rzi_lorawan_usp_unlock(rc);
}

const struct rzi_lorawan_fuota_ops usp_fuota_ops = {
	.start_clock_sync = usp_fuota_start_clock_sync,
	.get_image_size = usp_fuota_get_image_size,
	.read_image = usp_fuota_read_image,
	.reboot = usp_fuota_reboot,
	.stop_multicast = usp_fuota_stop_multicast,
};

static enum rzi_lorawan_class map_smtc_class(uint8_t lorawan_class)
{
	if (lorawan_class == SMTC_MODEM_CLASS_C) {
		return RZI_LORAWAN_CLASS_C;
	}
	if (lorawan_class == SMTC_MODEM_CLASS_B) {
		return RZI_LORAWAN_CLASS_B;
	}
	return RZI_LORAWAN_CLASS_A;
}

void smtc_modem_fuota_notify_setup(const struct smtc_modem_fuota_setup *setup)
{
	struct rzi_lorawan_backend_event event = {0};

	if (setup == NULL) {
		return;
	}
	event.kind = RZI_LORAWAN_BACKEND_FUOTA;
	event.payload.fuota.kind = RZI_LORAWAN_BACKEND_FUOTA_SETUP_ACCEPTED;
	event.payload.fuota.successful = true;
	event.payload.fuota.generation = setup->generation;
	event.payload.fuota.descriptor = setup->descriptor;
	event.payload.fuota.frag_nb = setup->frag_nb;
	event.payload.fuota.frag_size = setup->frag_size;
	event.payload.fuota.padding = setup->padding;
	event.payload.fuota.frag_index = setup->frag_index;
	event.payload.fuota.mc_group_bit_mask = setup->mc_group_bit_mask;
	event.payload.fuota.frag_algo = setup->frag_algo;
	event.payload.fuota.block_ack_delay = setup->block_ack_delay;
	rzi_lorawan_usp_publish(&event);
}

void smtc_modem_fuota_notify_class(uint8_t lorawan_class, uint8_t group_id)
{
	struct rzi_lorawan_backend_event event = {0};

	event.kind = RZI_LORAWAN_BACKEND_FUOTA;
	event.payload.fuota.kind = RZI_LORAWAN_BACKEND_FUOTA_CLASS_CAPTURED;
	event.payload.fuota.successful = true;
	event.payload.fuota.original_class = map_smtc_class(lorawan_class);
	event.payload.fuota.multicast_group = group_id;
	rzi_lorawan_usp_publish(&event);
}

void smtc_modem_fuota_notify_control(uint32_t generation, uint8_t control)
{
	struct rzi_lorawan_backend_event event = {0};

	event.kind = RZI_LORAWAN_BACKEND_FUOTA;
	event.payload.fuota.kind = RZI_LORAWAN_BACKEND_FUOTA_CONTROL_DONE;
	event.payload.fuota.successful = true;
	event.payload.fuota.generation = generation;
	event.payload.fuota.control = control;
	rzi_lorawan_usp_publish(&event);
}
