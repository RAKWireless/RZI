/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Semtech USP and LoRa Basics Modem backend for RZI LoRaWAN.
 */

#include <errno.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>
#include <zephyr/lorawan_lbm/lorawan_hal_init.h>
#include <smtc_modem_api.h>
#include <smtc_modem_utilities.h>
#include <smtc_modem_hal.h>
#include <rzi/lorawan/lorawan.h>
#include <rzi/version.h>

#include "../../lorawan_priv.h"
#include "../lorawan_backend.h"
#include "lorawan_backend_usp_priv.h"
#include "lorawan_backend_usp_lbm.h"

#define STACK_ID RZI_LORAWAN_USP_STACK_ID

/* lr1mac_activation_mode_t value for OTAA. leave_network() does not restore it. */
#define LBM_ACTIVATION_OTAA 0

/* "LoRaWAN 1.0.4 (LBM 255.255.255)" plus a terminator fits. */
#define USP_PROTOCOL_VERSION_SIZE 40

#ifdef CONFIG_RZI_LORAWAN_FUOTA
#define FMP_IMAGE_VALID 3U
#endif

/* Optional packages follow the LBM build options. */
#define USP_CAPABILITIES                                                                           \
	((IS_ENABLED(CONFIG_LORA_BASICS_MODEM_CLASS_B) ? RZI_LORAWAN_CAP_CLASS_B : 0U) |           \
	 (IS_ENABLED(CONFIG_LORA_BASICS_MODEM_CLASS_C) ? RZI_LORAWAN_CAP_CLASS_C : 0U) |           \
	 (IS_ENABLED(CONFIG_LORA_BASICS_MODEM_MULTICAST) ? RZI_LORAWAN_CAP_MULTICAST : 0U) |       \
	 (IS_ENABLED(CONFIG_RZI_LORAWAN_FUOTA) ? RZI_LORAWAN_CAP_FUOTA : 0U))

/* usp_zephyr v1.2.1 registers the usp log module in smtc_sw_platform_helper.c. */
LOG_MODULE_DECLARE(usp, CONFIG_USP_LOG_LEVEL);
BUILD_ASSERT(RZI_LORAWAN_MAX_PAYLOAD == SMTC_MODEM_MAX_LORAWAN_PAYLOAD_LENGTH);
BUILD_ASSERT(SMTC_MODEM_CHANNEL_MASK_MAX_LENGTH == 2 * RZI_LORAWAN_CHANNEL_MASK_WORDS);

/* Protected by the USP lock, also held by the USP engine callback. */
static bool ready;
static bool tx_pending;
static struct rzi_lorawan_join_config join_settings;
static bool join_backoff_bypass;
static smtc_modem_region_t region;
static rzi_lorawan_event_sink_t event_sink;
static bool class_b_selected;
static bool class_b_ready;
#ifdef CONFIG_RZI_LORAWAN_FUOTA
static bool fuota_image_ready;
#endif

static bool init_waiting;
static int init_configure_result;
static uint16_t init_reset_count;

/* Gives init() the result of the configuration that follows the first RESET. */
static K_SEM_DEFINE(init_configured, 0, 1);

static char protocol_version[USP_PROTOCOL_VERSION_SIZE];
static bool protocol_version_ready;
static K_MUTEX_DEFINE(protocol_version_lock);

/* Region mapping and modem configuration. */
static const smtc_modem_region_t regions[] = {
	[RZI_LORAWAN_REGION_EU_868] = SMTC_MODEM_REGION_EU_868,
	[RZI_LORAWAN_REGION_AS_923_GRP1] = SMTC_MODEM_REGION_AS_923_GRP1,
	[RZI_LORAWAN_REGION_US_915] = SMTC_MODEM_REGION_US_915,
	[RZI_LORAWAN_REGION_AU_915] = SMTC_MODEM_REGION_AU_915,
	[RZI_LORAWAN_REGION_CN_470] = SMTC_MODEM_REGION_CN_470,
	[RZI_LORAWAN_REGION_AS_923_GRP2] = SMTC_MODEM_REGION_AS_923_GRP2,
	[RZI_LORAWAN_REGION_AS_923_GRP3] = SMTC_MODEM_REGION_AS_923_GRP3,
	[RZI_LORAWAN_REGION_IN_865] = SMTC_MODEM_REGION_IN_865,
	[RZI_LORAWAN_REGION_KR_920] = SMTC_MODEM_REGION_KR_920,
	[RZI_LORAWAN_REGION_RU_864] = SMTC_MODEM_REGION_RU_864,
	[RZI_LORAWAN_REGION_AS_923_GRP4] = SMTC_MODEM_REGION_AS_923_GRP4,
};

static int map_region(enum rzi_lorawan_region value, smtc_modem_region_t *out)
{
	if ((unsigned int)value >= ARRAY_SIZE(regions)) {
		return -RZI_ERR_INVALID;
	}

	*out = regions[value];
	return 0;
}

static int check_region_built(void)
{
	uint8_t built[32];
	uint8_t count = 0;
	int rc = rzi_usp_result(smtc_modem_get_list_region(STACK_ID, built, &count));

	if (rc != 0) {
		return rc;
	}
	for (uint8_t i = 0; i < MIN(count, sizeof(built)); ++i) {
		if (built[i] == region) {
			return 0;
		}
	}
	LOG_ERR("Region %d is not enabled in the LoRa Basics Modem build", region);
	return -RZI_ERR_NOT_SUPPORTED;
}

static int configure_service(void)
{
	int rc;

	rc = check_region_built();
	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_set_region(STACK_ID, region));
	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(
		smtc_modem_set_join_duty_cycle_backoff_bypass(STACK_ID, join_backoff_bypass));
	if (rc != 0) {
		return rc;
	}

	return 0;
}

static int configure_after_reset(void)
{
	int rc;

	ready = false;
	class_b_selected = false;
	class_b_ready = false;
	tx_pending = false;
#ifdef CONFIG_RZI_LORAWAN_FUOTA
	fuota_image_ready = false;
#endif
	/* Credentials are applied by join(), which always carries the current values. */
	rc = configure_service();
	if (rc == 0) {
		ready = true;
	}
	return rc;
}

/* Modem events: translate and publish to the LoRaWAN core. */
void rzi_lorawan_usp_publish(const struct rzi_lorawan_backend_event *event)
{
	if (event_sink != NULL) {
		event_sink(event);
	}
}

static void publish_error(int error)
{
	struct rzi_lorawan_backend_event event = {
		.type = RZI_LORAWAN_BACKEND_ERROR,
		.error = error,
	};

	rzi_lorawan_usp_publish(&event);
}

static enum rzi_lorawan_rx_window map_window(smtc_modem_dl_window_t window, uint32_t *flags,
					     uint8_t *group)
{
	switch (window) {
	case SMTC_MODEM_DL_WINDOW_RX1:
		return RZI_LORAWAN_RX_WINDOW_RX1;
	case SMTC_MODEM_DL_WINDOW_RX2:
		return RZI_LORAWAN_RX_WINDOW_RX2;
	case SMTC_MODEM_DL_WINDOW_RXC:
		return RZI_LORAWAN_RX_WINDOW_RXC;
	case SMTC_MODEM_DL_WINDOW_RXC_MC_GRP0:
	case SMTC_MODEM_DL_WINDOW_RXC_MC_GRP1:
	case SMTC_MODEM_DL_WINDOW_RXC_MC_GRP2:
	case SMTC_MODEM_DL_WINDOW_RXC_MC_GRP3:
		*flags |= RZI_LORAWAN_DOWNLINK_MULTICAST;
		*group = window - SMTC_MODEM_DL_WINDOW_RXC_MC_GRP0;
		return RZI_LORAWAN_RX_WINDOW_RXC;
	case SMTC_MODEM_DL_WINDOW_RXB:
		return RZI_LORAWAN_RX_WINDOW_RXB;
	case SMTC_MODEM_DL_WINDOW_RXB_MC_GRP0:
	case SMTC_MODEM_DL_WINDOW_RXB_MC_GRP1:
	case SMTC_MODEM_DL_WINDOW_RXB_MC_GRP2:
	case SMTC_MODEM_DL_WINDOW_RXB_MC_GRP3:
		*flags |= RZI_LORAWAN_DOWNLINK_MULTICAST;
		*group = window - SMTC_MODEM_DL_WINDOW_RXB_MC_GRP0;
		return RZI_LORAWAN_RX_WINDOW_RXB;
	default:
		return RZI_LORAWAN_RX_WINDOW_UNKNOWN;
	}
}

static void publish_downlinks(uint8_t missed_notifications)
{
	struct rzi_lorawan_backend_event event = {
		.type = RZI_LORAWAN_BACKEND_DOWNDATA,
	};
	uint8_t remaining = 0;
	unsigned int frames = 0;

	do {
		smtc_modem_dl_metadata_t meta = {0};
		smtc_modem_return_code_t rc;

		rc = smtc_modem_get_downlink_data(event.downlink.data, &event.downlink.size, &meta,
						  &remaining);
		if (rc != SMTC_MODEM_RC_OK) {
			publish_error(rzi_usp_result(rc));
			return;
		}
		event.downlink.port = meta.fport;
		event.downlink.rssi_dbm = (int16_t)meta.rssi - 64;
		event.downlink.snr_quarter_db = meta.snr;
		event.downlink.flags = meta.fpending_bit != 0U ? RZI_LORAWAN_DOWNLINK_FPENDING : 0U;
		event.downlink.multicast_group = 0U;
		event.downlink.window = map_window(meta.window, &event.downlink.flags,
						   &event.downlink.multicast_group);
		event.downlink.data_rate = (enum rzi_lorawan_data_rate)meta.datarate;
		event.downlink.frequency_hz = meta.frequency_hz;
		rzi_lorawan_usp_publish(&event);
		frames++;
	} while (remaining > 0);

	/* A coalesced DOWNDATA notification can still have every payload in the FIFO. */
	if (frames <= missed_notifications) {
		LOG_WRN("LBM downlink FIFO held %u of %u indicated frames", frames,
			(unsigned int)missed_notifications + 1U);
		publish_error(-RZI_ERR_OVERFLOW);
	}
}

/* LBM clears its pending send tasks on reset, without issuing their TXDONE. */
static void handle_reset(struct rzi_lorawan_backend_event *reset)
{
	reset->reset_aborted_uplink = tx_pending;
	reset->error = configure_after_reset();

	if (init_waiting) {
		/* init() publishes this RESET only after configuration succeeds. */
		init_configure_result = reset->error;
		init_reset_count = reset->modem_reset_count;
		k_sem_give(&init_configured);
	} else {
		rzi_lorawan_usp_publish(reset);
	}
}

/* The USP lock keeps state changes and their callback submissions in order. */
static void update_class_b_readiness(bool is_ready)
{
	const struct rzi_lorawan_backend_event event = {
		.type = RZI_LORAWAN_BACKEND_CLASS_B_STATUS,
		.class_b = is_ready ? RZI_LORAWAN_CLASS_B_ACTIVE : RZI_LORAWAN_CLASS_B_IDLE,
	};

	if (class_b_ready != is_ready) {
		class_b_ready = is_ready;
		rzi_lorawan_usp_publish(&event);
	}
}

static void handle_event(const smtc_modem_event_t *source, int error)
{
	struct rzi_lorawan_backend_event event = {0};

	if (source == NULL) {
		publish_error(error);
		return;
	}
	if (source->missed_events > 0U && source->event_type != SMTC_MODEM_EVENT_DOWNDATA) {
		LOG_WRN("LBM dropped %u events of type %d", source->missed_events,
			source->event_type);
		publish_error(-RZI_ERR_OVERFLOW);
	}
	switch (source->event_type) {
	case SMTC_MODEM_EVENT_RESET:
		event.type = RZI_LORAWAN_BACKEND_RESET;
		event.modem_reset_count = source->event_data.reset.count;
		handle_reset(&event);
		break;
	case SMTC_MODEM_EVENT_TEST_MODE: {
		static const enum rzi_lorawan_event_test_mode_status statuses[] = {
			[SMTC_MODEM_EVENT_TEST_MODE_ENDED] = RZI_LORAWAN_EVENT_TEST_MODE_ENDED,
			[SMTC_MODEM_EVENT_TEST_MODE_TX_COMPLETED] =
				RZI_LORAWAN_EVENT_TEST_MODE_TX_COMPLETED,
			[SMTC_MODEM_EVENT_TEST_MODE_TX_DONE] = RZI_LORAWAN_EVENT_TEST_MODE_TX_DONE,
			[SMTC_MODEM_EVENT_TEST_MODE_RX_DONE] = RZI_LORAWAN_EVENT_TEST_MODE_RX_DONE,
			[SMTC_MODEM_EVENT_TEST_MODE_RX_ABORTED] =
				RZI_LORAWAN_EVENT_TEST_MODE_RX_ABORTED,
		};
		unsigned int status = source->event_data.test_mode_status.status;

		if (status < ARRAY_SIZE(statuses)) {
			event.type = RZI_LORAWAN_BACKEND_TEST_MODE;
			event.test_mode_status = statuses[status];
			rzi_lorawan_usp_publish(&event);
		}
		break;
	}
	case SMTC_MODEM_EVENT_JOINED:
#ifdef CONFIG_RZI_LORAWAN_FUOTA
		fuota_image_ready = false;
#endif
		event.type = RZI_LORAWAN_BACKEND_JOINED;
		rzi_lorawan_usp_publish(&event);
		break;
	case SMTC_MODEM_EVENT_JOINFAIL:
		/* LBM schedules the next attempt and supplies no failure reason. */
		event.type = RZI_LORAWAN_BACKEND_JOINFAIL;
		rzi_lorawan_usp_publish(&event);
		break;
	case SMTC_MODEM_EVENT_TXDONE:
		if (!tx_pending) {
			break;
		}
		tx_pending = false;
		event.type = RZI_LORAWAN_BACKEND_TXDONE;
		switch (source->event_data.txdone.status) {
		case SMTC_MODEM_EVENT_TXDONE_CONFIRMED:
			event.tx_status = RZI_LORAWAN_EVENT_TXDONE_CONFIRMED;
			break;
		case SMTC_MODEM_EVENT_TXDONE_SENT:
			event.tx_status = RZI_LORAWAN_EVENT_TXDONE_SENT;
			break;
		case SMTC_MODEM_EVENT_TXDONE_NOT_SENT:
			event.tx_status = RZI_LORAWAN_EVENT_TXDONE_NOT_SENT;
			event.error = -RZI_ERR_IO;
			break;
		default:
			publish_error(-RZI_ERR_BAD_MESSAGE);
			return;
		}
		rzi_lorawan_usp_publish(&event);
		break;
	case SMTC_MODEM_EVENT_DOWNDATA:
		publish_downlinks(source->missed_events);
		break;
	case SMTC_MODEM_EVENT_REGIONAL_DUTY_CYCLE:
		event.type = RZI_LORAWAN_BACKEND_REGIONAL_DUTY_CYCLE;
		event.duty_cycle_limited = source->event_data.regional_duty_cycle.status != 0U;
		rzi_lorawan_usp_publish(&event);
		break;
	case SMTC_MODEM_EVENT_NO_DOWNLINK_THRESHOLD:
		event.type = RZI_LORAWAN_BACKEND_NO_DOWNLINK_THRESHOLD;
		if ((source->event_data.no_downlink.status &
		     SMTC_MODEM_EVENT_NO_RX_THRESHOLD_ADR_BACKOFF_END) != 0U) {
			event.no_downlink |= RZI_LORAWAN_EVENT_NO_RX_THRESHOLD_ADR_BACKOFF_END;
		}
		if ((source->event_data.no_downlink.status &
		     SMTC_MODEM_EVENT_NO_RX_THRESHOLD_USER_THRESHOLD) != 0U) {
			event.no_downlink |= RZI_LORAWAN_EVENT_NO_RX_THRESHOLD_USER_THRESHOLD;
		}
		rzi_lorawan_usp_publish(&event);
		break;
	case SMTC_MODEM_EVENT_LINK_CHECK:
	case SMTC_MODEM_EVENT_CLASS_B_PING_SLOT_INFO:
		rzi_lorawan_usp_handle_mac_result(source);
		break;
	case SMTC_MODEM_EVENT_LORAWAN_MAC_TIME:
		event.type = RZI_LORAWAN_BACKEND_LORAWAN_MAC_TIME;
		switch (source->event_data.lorawan_mac_time.status) {
		case SMTC_MODEM_EVENT_MAC_REQUEST_ANSWERED:
			event.lorawan_mac_time.status = RZI_LORAWAN_EVENT_MAC_REQUEST_ANSWERED;
			break;
		case SMTC_MODEM_EVENT_MAC_REQUEST_NOT_ANSWERED:
			event.lorawan_mac_time.status = RZI_LORAWAN_EVENT_MAC_REQUEST_NOT_ANSWERED;
			break;
		default:
			publish_error(-RZI_ERR_BAD_MESSAGE);
			return;
		}
		rzi_lorawan_usp_publish(&event);
#ifdef CONFIG_RZI_LORAWAN_FUOTA
		if (event.lorawan_mac_time.status == RZI_LORAWAN_EVENT_MAC_REQUEST_ANSWERED) {
			event.type = RZI_LORAWAN_BACKEND_FUOTA;
			event.fuota.kind = RZI_LORAWAN_BACKEND_FUOTA_MAC_TIME_SYNCED;
			event.fuota.successful = true;
			rzi_lorawan_usp_publish(&event);
		}
#endif
		break;
	case SMTC_MODEM_EVENT_CLASS_B_STATUS:
		if (!class_b_selected) {
			break;
		}
		if (source->event_data.class_b_status.status == SMTC_MODEM_EVENT_CLASS_B_READY) {
			update_class_b_readiness(true);
		} else if (source->event_data.class_b_status.status ==
			   SMTC_MODEM_EVENT_CLASS_B_NOT_READY) {
			update_class_b_readiness(false);
		}
		break;
#ifdef CONFIG_RZI_LORAWAN_FUOTA
	case SMTC_MODEM_EVENT_ALCSYNC_TIME:
		event.type = RZI_LORAWAN_BACKEND_FUOTA;
		event.fuota.kind = RZI_LORAWAN_BACKEND_FUOTA_CLOCK_SYNCED;
		event.fuota.successful = true;
		rzi_lorawan_usp_publish(&event);
		break;
	case SMTC_MODEM_EVENT_NEW_MULTICAST_SESSION_CLASS_C:
	case SMTC_MODEM_EVENT_NEW_MULTICAST_SESSION_CLASS_B:
		event.type = RZI_LORAWAN_BACKEND_FUOTA;
		event.fuota.kind = RZI_LORAWAN_BACKEND_FUOTA_SESSION_STARTED;
		event.fuota.successful = true;
		rzi_lorawan_usp_publish(&event);
		break;
	case SMTC_MODEM_EVENT_NO_MORE_MULTICAST_SESSION_CLASS_C:
	case SMTC_MODEM_EVENT_NO_MORE_MULTICAST_SESSION_CLASS_B:
		event.type = RZI_LORAWAN_BACKEND_FUOTA;
		event.fuota.kind = RZI_LORAWAN_BACKEND_FUOTA_SESSION_ENDED;
		event.fuota.successful = true;
		rzi_lorawan_usp_publish(&event);
		break;
	case SMTC_MODEM_EVENT_LORAWAN_FUOTA_DONE:
		event.type = RZI_LORAWAN_BACKEND_FUOTA;
		event.fuota.kind = RZI_LORAWAN_BACKEND_FUOTA_TRANSFER_DONE;
		event.fuota.successful = source->event_data.fuota_status.successful;
		fuota_image_ready = event.fuota.successful;
#ifdef CONFIG_LORA_BASICS_MODEM_FUOTA_V2
		if (event.fuota.successful) {
			lorawan_fragmentation_package_get_file_size(STACK_ID,
								    &event.fuota.image_size);
		}
#endif
		rzi_lorawan_usp_publish(&event);
		break;
	case SMTC_MODEM_EVENT_FIRMWARE_MANAGEMENT:
		if (source->event_data.fmp.status == SMTC_MODEM_EVENT_FMP_REBOOT_IMMEDIATELY) {
			event.type = RZI_LORAWAN_BACKEND_FUOTA;
			event.fuota.kind = RZI_LORAWAN_BACKEND_FUOTA_REBOOT_REQUESTED;
			event.fuota.successful = true;
			rzi_lorawan_usp_publish(&event);
		}
		break;
#endif
	default:
		break;
	}
}

/* Helpers shared with the other USP backend operations. */
int rzi_lorawan_usp_enter(void)
{
	rzi_usp_lock();
	if (!ready) {
		rzi_usp_unlock();
		return -RZI_ERR_NOT_READY;
	}
	return 0;
}

int rzi_lorawan_usp_finish(int rc)
{
	rzi_usp_unlock();
	return rc;
}

int rzi_lorawan_usp_require_joined(void)
{
	smtc_modem_status_mask_t status = 0;
	int rc = rzi_usp_result(smtc_modem_get_status(STACK_ID, &status));

	if (rc != 0) {
		return rc;
	}
	return (status & SMTC_MODEM_STATUS_JOINED) != 0U ? 0 : -RZI_ERR_NOT_JOINED;
}

bool rzi_lorawan_usp_tx_pending(void)
{
	return tx_pending;
}

void rzi_lorawan_usp_uplink_accepted(void)
{
	const uint8_t requests = rzi_lorawan_get_uplink_mac_requests();
	smtc_modem_lorawan_mac_request_mask_t mask = 0;

	tx_pending = true;
	if ((requests & RZI_LORAWAN_UPLINK_LINK_CHECK) != 0U) {
		mask |= SMTC_MODEM_LORAWAN_MAC_REQ_LINK_CHECK;
	}
	if ((requests & RZI_LORAWAN_UPLINK_DEVICE_TIME) != 0U) {
		mask |= SMTC_MODEM_LORAWAN_MAC_REQ_DEVICE_TIME;
	}
	if (mask != 0) {
		(void)smtc_modem_trig_lorawan_mac_request(STACK_ID, mask);
	}
}

enum rzi_lorawan_class_b_state rzi_lorawan_usp_class_b_state(void)
{
	return class_b_ready ? RZI_LORAWAN_CLASS_B_ACTIVE : RZI_LORAWAN_CLASS_B_IDLE;
}

/* Optional FUOTA callbacks and operations. */
#ifdef CONFIG_RZI_LORAWAN_FUOTA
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
	return fuota_image_ready ? FMP_IMAGE_VALID : 0U;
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

static int usp_fuota_start_clock_sync(void)
{
	int rc = rzi_lorawan_usp_enter();

	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_start_alcsync_service(STACK_ID));
	if (rc == 0) {
		/* LBM's multicast scheduler prefers valid MAC time over ALCSync time. */
		(void)smtc_modem_trig_lorawan_mac_request(STACK_ID,
							  SMTC_MODEM_LORAWAN_MAC_REQ_DEVICE_TIME);
	}
	return rzi_lorawan_usp_finish(rc);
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

static const struct rzi_lorawan_fuota_ops usp_fuota_ops = {
	.start_clock_sync = usp_fuota_start_clock_sync,
	.get_image_size = usp_fuota_get_image_size,
	.read_image = usp_fuota_read_image,
	.reboot = usp_fuota_reboot,
};

#endif

/* Backend lifecycle. */
/* With the USP lock held, stop delivery before returning to the caller. */
static void detach_event_handler(void)
{
	rzi_usp_set_event_handler(NULL);
#ifdef CONFIG_RZI_LORAWAN_FUOTA
	lorawan_register_fuota_callbacks(NULL);
#endif
	event_sink = NULL;
	ready = false;
}

/*
 * Attach LoRaWAN to the shared modem, which P2P may already have initialized.
 * bypass_join_backoff skips the join duty-cycle backoff when true;
 * sink delivers backend events to the LoRaWAN core.
 */
static int usp_init(enum rzi_lorawan_region selected_region, bool bypass_join_backoff,
		    rzi_lorawan_event_sink_t sink)
{
	smtc_modem_region_t selected;
	int rc;

	if (map_region(selected_region, &selected) != 0 || sink == NULL) {
		return -RZI_ERR_INVALID;
	}
	rc = rzi_usp_init();
	if (rc != 0) {
		return rc;
	}
	rzi_usp_lock();
	region = selected;
	join_backoff_bypass = bypass_join_backoff;
	event_sink = sink;
#ifdef CONFIG_RZI_LORAWAN_FUOTA
	lorawan_register_fuota_callbacks(&usp_fuota_cb);
#endif
	/* Arm the wait before attaching: registration can deliver a buffered RESET inline. */
	k_sem_reset(&init_configured);
	init_configure_result = -RZI_ERR_TIMEOUT;
	init_waiting = true;
	if (rzi_usp_set_event_handler(handle_event)) {
		/* Reattaching to an already reset modem does not generate a notification. */
		rc = configure_after_reset();
	} else {
		/* If RESET hasn't arrived yet, the modem engine needs the USP lock to deliver it.
		 */
		rzi_usp_unlock();
		rc = k_sem_take(&init_configured, K_MSEC(CONFIG_RZI_LORAWAN_INIT_TIMEOUT_MS));
		rzi_usp_lock();
		rc = rc == 0 ? init_configure_result : -RZI_ERR_TIMEOUT;
		if (rc == 0) {
			const struct rzi_lorawan_backend_event reset = {
				.type = RZI_LORAWAN_BACKEND_RESET,
				.modem_reset_count = init_reset_count,
			};

			rzi_lorawan_usp_publish(&reset);
		}
	}
	init_waiting = false;
	if (rc != 0) {
		detach_event_handler();
	}
	rzi_usp_unlock();
	return rc;
}

static int usp_stop(void)
{
	int rc = 0;

	rzi_usp_lock();
	if (tx_pending) {
		rc = -RZI_ERR_BUSY;
	} else if (event_sink != NULL) {
		rc = rzi_usp_result(smtc_modem_leave_network(STACK_ID));
		if (rc == 0) {
			detach_event_handler();
			class_b_selected = false;
			class_b_ready = false;
		}
	}
	rzi_usp_unlock();
	return rc;
}

static int usp_deinit(void)
{
	rzi_usp_lock();
	memset(&join_settings, 0, sizeof(join_settings));
	rzi_usp_unlock();
	return 0;
}

/* Network activation and radio operations. */
static int configure_credentials(void)
{
	int rc;
	const struct rzi_lorawan_join_otaa *otaa = &join_settings.otaa;

	rc = rzi_usp_result(smtc_modem_set_deveui(STACK_ID, otaa->dev_eui));
	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_set_joineui(STACK_ID, otaa->join_eui));
	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_set_appkey(STACK_ID, otaa->application_key));
	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_set_nwkkey(STACK_ID, otaa->network_key));
	if (rc != 0) {
		return rc;
	}

	return 0;
}

/* usp/0003: LBM ANDs this mask into every default channel mask from the next join on. */
static int configure_channel_mask(void)
{
	uint8_t mask[SMTC_MODEM_CHANNEL_MASK_MAX_LENGTH];
	smtc_modem_return_code_t result;

	if (region != SMTC_MODEM_REGION_US_915 && region != SMTC_MODEM_REGION_AU_915) {
		return 0;
	}
	if (!join_settings.channel_mask_set) {
		return rzi_usp_result(smtc_modem_set_channel_mask(STACK_ID, NULL, 0));
	}
	for (size_t word = 0; word < RZI_LORAWAN_CHANNEL_MASK_WORDS; ++word) {
		mask[2U * word] = (uint8_t)join_settings.channel_mask[word];
		mask[2U * word + 1U] = (uint8_t)(join_settings.channel_mask[word] >> 8);
	}
	result = smtc_modem_set_channel_mask(STACK_ID, mask, sizeof(mask));
	return result == SMTC_MODEM_RC_FAIL ? -RZI_ERR_NOT_SUPPORTED : rzi_usp_result(result);
}

static int usp_join(const struct rzi_lorawan_join_config *config)
{
	smtc_modem_return_code_t result;
	int rc = rzi_lorawan_usp_enter();

	if (rc != 0) {
		return rc;
	}
	join_settings = *config;
	if (config->activation == RZI_LORAWAN_ACTIVATION_ABP) {
		rc = configure_channel_mask();
		if (rc != 0) {
			return rzi_lorawan_usp_finish(rc);
		}
		/*
		 * ABP does not send a Join-Request. The modem marks the session
		 * joined and queues JOINED. The debug wrapper reports an existing
		 * session as FAIL, which maps to -RZI_ERR_IO.
		 */
		result = smtc_modem_debug_connect_with_abp(
			STACK_ID, join_settings.abp.dev_addr, join_settings.abp.network_session_key,
			join_settings.abp.application_session_key);
		return rzi_lorawan_usp_finish(rzi_usp_result(result));
	}
	rc = configure_credentials();
	if (rc == 0) {
		rc = configure_channel_mask();
	}
	if (rc != 0) {
		return rzi_lorawan_usp_finish(rc);
	}
	lorawan_api_set_activation_mode(LBM_ACTIVATION_OTAA, STACK_ID);
	return rzi_lorawan_usp_finish(rzi_usp_result(smtc_modem_join_network(STACK_ID)));
}

static int usp_leave(void)
{
	int rc = rzi_lorawan_usp_enter();

	if (rc != 0) {
		return rc;
	}
	/* Preserve completion ownership: do not cancel an outstanding TX. */
	if (tx_pending) {
		return rzi_lorawan_usp_finish(-RZI_ERR_BUSY);
	}
#ifdef CONFIG_RZI_LORAWAN_FUOTA
	fuota_image_ready = false;
#endif
	rc = rzi_usp_result(smtc_modem_leave_network(STACK_ID));
	if (rc == 0) {
		class_b_selected = false;
		class_b_ready = false;
	}
	return rzi_lorawan_usp_finish(rc);
}

static int usp_is_joined(bool *joined)
{
	int rc = rzi_lorawan_usp_enter();
	smtc_modem_status_mask_t status;

	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_get_status(STACK_ID, &status));
	if (rc == 0) {
		*joined = (status & SMTC_MODEM_STATUS_JOINED) != 0;
	}
	return rzi_lorawan_usp_finish(rc);
}

static int usp_send(uint8_t port, const uint8_t *data, size_t size,
		    enum rzi_lorawan_message_type type)
{
	int rc = rzi_lorawan_usp_enter();

	if (rc != 0) {
		return rc;
	}
	if (tx_pending) {
		return rzi_lorawan_usp_finish(-RZI_ERR_BUSY);
	}
	rc = rzi_usp_result(smtc_modem_request_uplink(
		STACK_ID, port, type == RZI_LORAWAN_MSG_CONFIRMED, data, size));
	if (rc == 0) {
		rzi_lorawan_usp_uplink_accepted();
	}
	return rzi_lorawan_usp_finish(rc);
}

int usp_set_class(enum rzi_lorawan_class device_class)
{
	smtc_modem_class_t mapped;
	int rc = rzi_lorawan_usp_enter();

	if (rc != 0) {
		return rc;
	}
	switch (device_class) {
	case RZI_LORAWAN_CLASS_A:
		mapped = SMTC_MODEM_CLASS_A;
		break;
	case RZI_LORAWAN_CLASS_B:
		mapped = SMTC_MODEM_CLASS_B;
		break;
	case RZI_LORAWAN_CLASS_C:
		mapped = SMTC_MODEM_CLASS_C;
		break;
	default:
		return rzi_lorawan_usp_finish(-RZI_ERR_INVALID);
	}
	rc = rzi_usp_result(smtc_modem_set_class(STACK_ID, mapped));
	if (rc == 0) {
		class_b_selected = device_class == RZI_LORAWAN_CLASS_B;
		if (!class_b_selected) {
			update_class_b_readiness(false);
		}
	}
	return rzi_lorawan_usp_finish(rc);
}

static int usp_region_rates(uint16_t *mask)
{
	int rc = rzi_lorawan_usp_enter();

	if (rc != 0) {
		return rc;
	}
	*mask = rzi_usp_region_rate_mask();
	return rzi_lorawan_usp_finish(0);
}

static int usp_get_protocol_version(const char **version)
{
	smtc_modem_version_t firmware;
	int written;
	int rc = 0;

	k_mutex_lock(&protocol_version_lock, K_FOREVER);
	if (!protocol_version_ready) {
		/* Firmware identity is a build constant and does not need init. */
		rc = rzi_usp_result(smtc_modem_get_modem_version(&firmware));
		if (rc == 0) {
			written = snprintk(
				protocol_version, sizeof(protocol_version),
				"LoRaWAN 1.0.4 (LBM %u.%u.%u)", (unsigned int)firmware.major,
				(unsigned int)firmware.minor, (unsigned int)firmware.patch);
			if (written < 0 || written >= (int)sizeof(protocol_version)) {
				rc = -RZI_ERR_NO_RESOURCE;
			} else {
				protocol_version_ready = true;
			}
		}
	}
	if (rc == 0) {
		*version = protocol_version;
	}
	k_mutex_unlock(&protocol_version_lock);
	return rc;
}

const struct rzi_lorawan_backend_api rzi_lorawan_backend = {
	.prejoin_region_rates = usp_region_rates,
	.capabilities = USP_CAPABILITIES,
	.base = {.init = usp_init,
		 .stop = usp_stop,
		 .deinit = usp_deinit,
		 .join = usp_join,
		 .leave = usp_leave,
		 .send = usp_send,
		 .set_class = usp_set_class,
		 .get_class = usp_get_class,
		 .is_joined = usp_is_joined,
		 .is_busy = usp_is_busy,
		 .get_protocol_version = usp_get_protocol_version},
	.network = &usp_network_ops,
	.session = &usp_session_ops,
#ifdef CONFIG_LORA_BASICS_MODEM_CLASS_B
	.class_b = &usp_class_b_ops,
#endif
	.mac = &usp_mac_ops,
#ifdef CONFIG_LORA_BASICS_MODEM_MULTICAST
	.multicast = &usp_multicast_ops,
#endif
#ifdef CONFIG_LORA_BASICS_MODEM_CERTIFICATION
	.certification = &usp_cert_ops,
#endif
#ifdef CONFIG_RZI_LORAWAN_FUOTA
	.fuota = &usp_fuota_ops,
#endif
};
