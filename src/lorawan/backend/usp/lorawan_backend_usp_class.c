/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief USP/LBM device-class and Class B operations.
 */

#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>

#include "lorawan_backend_usp_lbm.h"
#include "lorawan_backend_usp_priv.h"

LOG_MODULE_DECLARE(rzi_lorawan, LOG_LEVEL_WRN);

/* Class B selection and beacon readiness are distinct states. */
enum rzi_lorawan_usp_class_b_status {
	RZI_LORAWAN_USP_CLASS_B_NOT_SELECTED,
	RZI_LORAWAN_USP_CLASS_B_NOT_READY,
	RZI_LORAWAN_USP_CLASS_B_READY,
};
static enum rzi_lorawan_usp_class_b_status class_b_status;

#ifdef CONFIG_LORA_BASICS_MODEM_CLASS_B
#define STACK_ID RZI_LORAWAN_USP_STACK_ID

static uint32_t beacons_at_reset;

static int usp_get_beacon_data_rate(enum rzi_lorawan_data_rate *data_rate)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	uint8_t dr = rzi_usp_lbm_beacon_dr(STACK_ID);

	if (dr > RZI_LORAWAN_DR_15) {
		return rzi_lorawan_usp_unlock(-RZI_ERR_INVALID);
	}
	*data_rate = (enum rzi_lorawan_data_rate)dr;
	return rzi_lorawan_usp_unlock(0);
}

static int usp_get_beacon_frequency(uint32_t *frequency_hz)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	uint32_t hz = rzi_usp_lbm_beacon_frequency(STACK_ID);

	if (hz == 0) {
		return rzi_lorawan_usp_unlock(-RZI_ERR_NO_DATA);
	}
	*frequency_hz = hz;
	return rzi_lorawan_usp_unlock(0);
}

/* TS001 section 13.2. Each section has its own little-endian CRC.
 * LBM's GW decoder includes the trailing CRC bytes in its calculation.
 */
static bool beacon_crc_valid(const uint8_t *data, size_t size)
{
	return crc16_itu_t(0, data, size - 2) == sys_get_le16(data + size - 2);
}

static int read_beacon(struct rzi_usp_beacon_frame *frame)
{
	static const uint8_t lengths[] = {19, 17, 19, 21, 23}; /* SF8 through SF12 */
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	if (rzi_usp_lbm_beacon_count(STACK_ID) == beacons_at_reset ||
	    !rzi_usp_lbm_beacon_frame(STACK_ID, frame)) {
		return rzi_lorawan_usp_unlock(-RZI_ERR_NO_DATA);
	}
	rzi_lorawan_usp_unlock(0);
	if (frame->sf < 8 || frame->sf > 12 ||
	    (frame->size != lengths[frame->sf - 8] && frame->size != frame->sf - 1) ||
	    !beacon_crc_valid(frame->data, frame->sf - 1)) {
		return -RZI_ERR_NO_DATA;
	}
	return 0;
}

static int usp_get_beacon_time(uint32_t *gps_time)
{
	struct rzi_usp_beacon_frame frame;
	int rc = read_beacon(&frame);

	if (rc == 0) {
		*gps_time = sys_get_le32(&frame.data[frame.sf - 7]);
	}
	return rc;
}

static int usp_get_beacon_gateway(struct rzi_lorawan_beacon_gateway *gateway)
{
	struct rzi_usp_beacon_frame frame;
	int rc = read_beacon(&frame);

	if (rc != 0) {
		return rc;
	}
	size_t offset = frame.sf - 1;
	const uint8_t *gw = &frame.data[offset];

	if (frame.size == offset || !beacon_crc_valid(gw, frame.size - offset) || gw[0] > 3) {
		return -RZI_ERR_NO_DATA;
	}
	/* InfoDesc 0..2 identify antennas, 3 carries NetID and GatewayID. */
	*gateway = (struct rzi_lorawan_beacon_gateway){.has_coordinates = gw[0] < 3};
	if (gateway->has_coordinates) {
		gateway->latitude = sys_get_le24(&gw[1]);
		gateway->longitude = sys_get_le24(&gw[4]);
	} else {
		gateway->net_id = sys_get_le24(&gw[1]);
		gateway->gateway_id = sys_get_le24(&gw[4]);
	}
	return 0;
}
#endif

/* Starting or leaving a session clears readiness without a Class B notification. */
void rzi_lorawan_usp_reset_class(void)
{
	class_b_status = RZI_LORAWAN_USP_CLASS_B_NOT_SELECTED;
#ifdef CONFIG_LORA_BASICS_MODEM_CLASS_B
	beacons_at_reset = rzi_usp_lbm_beacon_count(STACK_ID);
#endif
}

static enum rzi_lorawan_class_b_state class_b_state(void)
{
	return class_b_status == RZI_LORAWAN_USP_CLASS_B_READY ? RZI_LORAWAN_CLASS_B_ACTIVE
							       : RZI_LORAWAN_CLASS_B_IDLE;
}

/* Class B stays IDLE until the modem reports readiness. Publish only transitions. */
static void update_class_b_status(enum rzi_lorawan_usp_class_b_status status)
{
	const bool was_ready = class_b_status == RZI_LORAWAN_USP_CLASS_B_READY;
	const bool is_ready = status == RZI_LORAWAN_USP_CLASS_B_READY;

	class_b_status = status;
	if (was_ready == is_ready) {
		return;
	}

	const struct rzi_lorawan_backend_event event = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_CLASS_B_STATUS,
		.payload.notification.event.class_b.state = class_b_state(),
	};

	rzi_lorawan_usp_publish(&event);
}

void rzi_lorawan_usp_handle_class_b_status(const smtc_modem_event_t *source)
{
	if (class_b_status == RZI_LORAWAN_USP_CLASS_B_NOT_SELECTED) {
		return;
	}
	switch (source->event_data.class_b_status.status) {
	case SMTC_MODEM_EVENT_CLASS_B_READY:
		update_class_b_status(RZI_LORAWAN_USP_CLASS_B_READY);
		break;
	case SMTC_MODEM_EVENT_CLASS_B_NOT_READY:
		update_class_b_status(RZI_LORAWAN_USP_CLASS_B_NOT_READY);
		break;
	default:
		LOG_ERR("Invalid LBM Class B status %u",
			(unsigned int)source->event_data.class_b_status.status);
		break;
	}
}

/* --- Device class selection ----------------------------------------------- */

int usp_get_class(enum rzi_lorawan_class *device_class)
{
	smtc_modem_class_t mapped;
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_get_class(RZI_LORAWAN_USP_STACK_ID, &mapped));
	if (rc == 0) {
		switch (mapped) {
		case SMTC_MODEM_CLASS_A:
			*device_class = RZI_LORAWAN_CLASS_A;
			break;
		case SMTC_MODEM_CLASS_B:
			*device_class = RZI_LORAWAN_CLASS_B;
			break;
		case SMTC_MODEM_CLASS_C:
			*device_class = RZI_LORAWAN_CLASS_C;
			break;
		default:
			rc = -RZI_ERR_INVALID;
			break;
		}
	}
	return rzi_lorawan_usp_unlock(rc);
}

/* Re-selecting Class B preserves readiness if the modem is already synchronized. */
int usp_set_class(enum rzi_lorawan_class device_class)
{
	smtc_modem_class_t mapped;
	int rc;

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
		return -RZI_ERR_INVALID;
	}

	rc = rzi_lorawan_usp_lock();
	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_set_class(RZI_LORAWAN_USP_STACK_ID, mapped));
	if (rc == 0) {
		if (device_class != RZI_LORAWAN_CLASS_B) {
			update_class_b_status(RZI_LORAWAN_USP_CLASS_B_NOT_SELECTED);
		} else if (class_b_status == RZI_LORAWAN_USP_CLASS_B_NOT_SELECTED) {
			update_class_b_status(RZI_LORAWAN_USP_CLASS_B_NOT_READY);
		}
	}
	return rzi_lorawan_usp_unlock(rc);
}

/* --- Class B ping slots and readiness ------------------------------------- */

static int usp_get_ping_slot(uint8_t *periodicity)
{
	smtc_modem_class_b_ping_slot_periodicity_t mapped;
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(
		smtc_modem_class_b_get_ping_slot_periodicity(RZI_LORAWAN_USP_STACK_ID, &mapped));
	if (rc == 0) {
		*periodicity = (uint8_t)mapped;
	}
	return rzi_lorawan_usp_unlock(rc);
}

static int usp_set_ping_slot(uint8_t periodicity)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	return rzi_lorawan_usp_unlock(rzi_usp_result(smtc_modem_class_b_set_ping_slot_periodicity(
		RZI_LORAWAN_USP_STACK_ID,
		(smtc_modem_class_b_ping_slot_periodicity_t)periodicity)));
}

static int usp_get_class_b_state(enum rzi_lorawan_class_b_state *state)
{
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	*state = class_b_state();
	return rzi_lorawan_usp_unlock(0);
}

static int usp_stop_class_b(void)
{
	return usp_set_class(RZI_LORAWAN_CLASS_A);
}

const struct rzi_lorawan_class_b_ops usp_class_b_ops = {
#ifdef CONFIG_LORA_BASICS_MODEM_CLASS_B
	.get_beacon_frequency = usp_get_beacon_frequency,
	.get_beacon_data_rate = usp_get_beacon_data_rate,
	.get_beacon_time = usp_get_beacon_time,
	.get_beacon_gateway = usp_get_beacon_gateway,
#endif
	.get_ping_slot_periodicity = usp_get_ping_slot,
	.set_ping_slot_periodicity = usp_set_ping_slot,
	.get_state = usp_get_class_b_state,
	.stop = usp_stop_class_b,
};
