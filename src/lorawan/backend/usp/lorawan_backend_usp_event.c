/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief USP modem event routing, uplink completion and downlink delivery.
 */

#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include "../../lorawan_priv.h"
#include "lorawan_backend_usp_priv.h"

LOG_MODULE_DECLARE(usp, CONFIG_USP_LOG_LEVEL);
BUILD_ASSERT(RZI_LORAWAN_MAX_PAYLOAD == SMTC_MODEM_MAX_LORAWAN_PAYLOAD_LENGTH);

/* --- Event state under the USP lock --------------------------------------- */

static rzi_lorawan_event_sink_t event_sink;

/* A pending uplink retains its message type until TXDONE. */
static bool uplink_pending;
static enum rzi_lorawan_message_type pending_uplink_type;

/* DOWNDATA counts expected frames until the dispatcher reads the FIFO. */
static unsigned int pending_downlink_count;

void rzi_lorawan_usp_reset_traffic(void)
{
	uplink_pending = false;
	pending_downlink_count = 0;
}

rzi_lorawan_event_sink_t rzi_lorawan_usp_set_event_sink(rzi_lorawan_event_sink_t sink)
{
	rzi_lorawan_event_sink_t previous = event_sink;

	event_sink = sink;
	return previous;
}

/* --- Event delivery to the LoRaWAN core ----------------------------------- */

/* The core copies queued events, so callers can build them on the stack. */
void rzi_lorawan_usp_publish(const struct rzi_lorawan_backend_event *event)
{
	if (event_sink != NULL) {
		event_sink(event);
	}
}

void rzi_lorawan_usp_on_error(int error)
{
	struct rzi_lorawan_backend_event event = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_ERROR,
		.payload.notification.event.error = error,
	};

	rzi_lorawan_usp_publish(&event);
}

/* --- Uplink submission tracking and completion ---------------------------- */

bool rzi_lorawan_usp_tx_pending(void)
{
	return uplink_pending;
}

/*
 * Both data and empty uplinks use the same TXDONE path. Record the type
 * before releasing the lock so the engine can match the completion.
 */
void rzi_lorawan_usp_uplink_accepted(enum rzi_lorawan_message_type type)
{
	const uint8_t requests = rzi_lorawan_get_uplink_mac_requests();
	smtc_modem_lorawan_mac_request_mask_t mask = 0;

	pending_uplink_type = type;
	uplink_pending = true;
	if ((requests & RZI_LORAWAN_UPLINK_LINK_CHECK) != 0U) {
		mask |= SMTC_MODEM_LORAWAN_MAC_REQ_LINK_CHECK;
	}
	if ((requests & RZI_LORAWAN_UPLINK_DEVICE_TIME) != 0U) {
		mask |= SMTC_MODEM_LORAWAN_MAC_REQ_DEVICE_TIME;
	}
	if (mask != 0) {
		(void)smtc_modem_trig_lorawan_mac_request(RZI_LORAWAN_USP_STACK_ID, mask);
	}
}

static void publish_txdone(const smtc_modem_event_t *source)
{
	const smtc_modem_event_txdone_status_t status = source->event_data.txdone.status;
	struct rzi_lorawan_backend_event event = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_TXDONE,
		.payload.notification.event.missed_events = source->missed_events,
	};
	struct rzi_lorawan_event *result = &event.payload.notification.event;

	/* Only an uplink accepted through RZI has a pending message type to report. */
	if (!uplink_pending) {
		return;
	}
	uplink_pending = false;
	result->txdone.message_type = pending_uplink_type;
	switch (status) {
	case SMTC_MODEM_EVENT_TXDONE_CONFIRMED:
		result->txdone.status = RZI_LORAWAN_EVENT_TXDONE_CONFIRMED;
		break;
	case SMTC_MODEM_EVENT_TXDONE_SENT:
		result->txdone.status = RZI_LORAWAN_EVENT_TXDONE_SENT;
		break;
	case SMTC_MODEM_EVENT_TXDONE_NOT_SENT:
		result->txdone.status = RZI_LORAWAN_EVENT_TXDONE_NOT_SENT;
		result->txdone.error = -RZI_ERR_IO;
		break;
	default:
		rzi_lorawan_usp_on_error(-RZI_ERR_BAD_MESSAGE);
		return;
	}
	rzi_lorawan_usp_publish(&event);
}

/* --- Downlink windows and FIFO reads -------------------------------------- */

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

/*
 * DOWNDATA wakes the dispatcher, which supplies the payload buffer here.
 * The dispatcher can reuse it once all subscribers have seen this frame.
 */
int usp_get_downlink(struct rzi_lorawan_downlink *downlink, uint8_t *data, uint8_t *remaining)
{
	smtc_modem_dl_metadata_t meta = {0};
	uint8_t size;
	int rc = rzi_lorawan_usp_lock();

	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_get_downlink_data(data, &size, &meta, remaining));
	if (rc != 0) {
		pending_downlink_count = 0;
		return rzi_lorawan_usp_unlock(rc);
	}

	/* Compare the expected count with the frame just read plus those still queued. */
	unsigned int available = 1U + *remaining;

	if (pending_downlink_count > available) {
		rzi_lorawan_note_modem_loss(pending_downlink_count - available, true);
		rzi_lorawan_usp_on_error(-RZI_ERR_OVERFLOW);
	}
	pending_downlink_count = *remaining;

	*downlink = (struct rzi_lorawan_downlink){
		.data = data,
		.port = meta.fport,
		.size = size,
		.rssi_dbm = (int16_t)meta.rssi - 64,
		.snr_db = meta.snr / 4, /* LBM reports quarter-dB units. */
		.flags = meta.fpending_bit != 0U ? RZI_LORAWAN_DOWNLINK_FPENDING : 0U,
		.data_rate = (enum rzi_lorawan_data_rate)meta.datarate,
		.frequency_hz = meta.frequency_hz,
	};
	downlink->window = map_window(meta.window, &downlink->flags, &downlink->multicast_group);
	return rzi_lorawan_usp_unlock(0);
}

/* --- Radio test notifications --------------------------------------------- */

static void publish_test_mode(const smtc_modem_event_t *source)
{
	const smtc_modem_event_test_mode_status_t status =
		source->event_data.test_mode_status.status;
	static const enum rzi_lorawan_event_test_mode_status statuses[] = {
		[SMTC_MODEM_EVENT_TEST_MODE_ENDED] = RZI_LORAWAN_EVENT_TEST_MODE_ENDED,
		[SMTC_MODEM_EVENT_TEST_MODE_TX_COMPLETED] =
			RZI_LORAWAN_EVENT_TEST_MODE_TX_COMPLETED,
		[SMTC_MODEM_EVENT_TEST_MODE_TX_DONE] = RZI_LORAWAN_EVENT_TEST_MODE_TX_DONE,
		[SMTC_MODEM_EVENT_TEST_MODE_RX_DONE] = RZI_LORAWAN_EVENT_TEST_MODE_RX_DONE,
		[SMTC_MODEM_EVENT_TEST_MODE_RX_ABORTED] = RZI_LORAWAN_EVENT_TEST_MODE_RX_ABORTED,
	};
	struct rzi_lorawan_backend_event event = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.type = RZI_LORAWAN_EVENT_TEST_MODE,
		.payload.notification.event.missed_events = source->missed_events,
	};

	if ((unsigned int)status >= ARRAY_SIZE(statuses)) {
		rzi_lorawan_usp_on_error(-RZI_ERR_BAD_MESSAGE);
		return;
	}
	event.payload.notification.event.test_mode_status.status = statuses[status];
	rzi_lorawan_usp_publish(&event);
}

/* --- Modem event routing -------------------------------------------------- */

/* The USP engine already holds the lock when it delivers an LBM event. */
void rzi_lorawan_usp_on_event(const smtc_modem_event_t *source)
{
	struct rzi_lorawan_backend_event event = {
		.kind = RZI_LORAWAN_BACKEND_PUBLIC,
		.payload.notification.event.missed_events = source->missed_events,
	};
	struct rzi_lorawan_event *result = &event.payload.notification.event;

	if (event_sink == NULL) {
		/* Events outside an active LoRaWAN service are not replayed. */
		return;
	}

	/* For DOWNDATA, usp_get_downlink() checks the FIFO before reporting a loss. */
	if (source->missed_events > 0U && source->event_type != SMTC_MODEM_EVENT_DOWNDATA) {
		rzi_lorawan_note_modem_loss(source->missed_events, false);
		LOG_WRN("LBM dropped %u events of type %d", source->missed_events,
			source->event_type);
		rzi_lorawan_usp_on_error(-RZI_ERR_OVERFLOW);
	}

	switch (source->event_type) {
	/* Modem reset and test mode */
	case SMTC_MODEM_EVENT_RESET:
		result->type = RZI_LORAWAN_EVENT_RESET;
		result->reset.count = source->event_data.reset.count;
		rzi_lorawan_usp_publish(&event);
		break;
	case SMTC_MODEM_EVENT_TEST_MODE:
		publish_test_mode(source);
		break;

	/* Network activation */
	case SMTC_MODEM_EVENT_JOINED:
#ifdef CONFIG_RZI_LORAWAN_FUOTA
		rzi_lorawan_usp_fuota_reset_image();
#endif
		result->type = RZI_LORAWAN_EVENT_JOINED;
		rzi_lorawan_usp_publish(&event);
		break;
	case SMTC_MODEM_EVENT_JOINFAIL:
		/* LBM schedules the next attempt and supplies no failure reason. */
		result->type = RZI_LORAWAN_EVENT_JOINFAIL;
		rzi_lorawan_usp_publish(&event);
		break;

	/* Uplink completion and downlink availability */
	case SMTC_MODEM_EVENT_TXDONE:
		publish_txdone(source);
		break;
	case SMTC_MODEM_EVENT_DOWNDATA: {
		/* One wakeup covers all frames until the dispatcher drains the FIFO. */
		bool notify = pending_downlink_count == 0;

		pending_downlink_count += 1U + source->missed_events;
		if (notify) {
			result->type = RZI_LORAWAN_EVENT_DOWNDATA;
			result->missed_events = 0;
			rzi_lorawan_usp_publish(&event);
		}
		break;
	}

	/* Duty cycle and downlink thresholds */
	case SMTC_MODEM_EVENT_REGIONAL_DUTY_CYCLE:
		if (source->event_data.regional_duty_cycle.status > 1U) {
			rzi_lorawan_usp_on_error(-RZI_ERR_BAD_MESSAGE);
			break;
		}
		result->type = RZI_LORAWAN_EVENT_REGIONAL_DUTY_CYCLE;
		result->regional_duty_cycle.status =
			source->event_data.regional_duty_cycle.status != 0U;
		rzi_lorawan_usp_publish(&event);
		break;
	case SMTC_MODEM_EVENT_NO_DOWNLINK_THRESHOLD:
		if (source->event_data.no_downlink.status &
		    ~(SMTC_MODEM_EVENT_NO_RX_THRESHOLD_ADR_BACKOFF_END |
		      SMTC_MODEM_EVENT_NO_RX_THRESHOLD_USER_THRESHOLD)) {
			rzi_lorawan_usp_on_error(-RZI_ERR_BAD_MESSAGE);
			break;
		}
		result->type = RZI_LORAWAN_EVENT_NO_DOWNLINK_THRESHOLD;
		if ((source->event_data.no_downlink.status &
		     SMTC_MODEM_EVENT_NO_RX_THRESHOLD_ADR_BACKOFF_END) != 0U) {
			result->no_downlink.status |=
				RZI_LORAWAN_EVENT_NO_RX_THRESHOLD_ADR_BACKOFF_END;
		}
		if ((source->event_data.no_downlink.status &
		     SMTC_MODEM_EVENT_NO_RX_THRESHOLD_USER_THRESHOLD) != 0U) {
			result->no_downlink.status |=
				RZI_LORAWAN_EVENT_NO_RX_THRESHOLD_USER_THRESHOLD;
		}
		rzi_lorawan_usp_publish(&event);
		break;

	/* MAC requests and Class B readiness */
	case SMTC_MODEM_EVENT_LINK_CHECK:
	case SMTC_MODEM_EVENT_CLASS_B_PING_SLOT_INFO:
	case SMTC_MODEM_EVENT_LORAWAN_MAC_TIME:
		rzi_lorawan_usp_handle_mac_result(source);
#ifdef CONFIG_RZI_LORAWAN_FUOTA
		if (source->event_type == SMTC_MODEM_EVENT_LORAWAN_MAC_TIME) {
			rzi_lorawan_usp_handle_fuota_event(source);
		}
#endif
		break;
	case SMTC_MODEM_EVENT_CLASS_B_STATUS:
		rzi_lorawan_usp_handle_class_b_status(source);
		break;

	default:
#ifdef CONFIG_RZI_LORAWAN_FUOTA
		rzi_lorawan_usp_handle_fuota_event(source);
#endif
		break;
	}
}
