/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief USP backend for raw LoRa and FSK.
 *
 * P2P send and receive are radio access controller (RAC) transactions below
 * LoRaWAN priority, so they share the radio with an active LoRaWAN session.
 * Radio certification tests use the LoRa Basics Modem test mode, entered on
 * demand and released by the test stop operation.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <smtc_modem_hal.h>
#ifdef CONFIG_LORA_BASICS_MODEM_TEST_MODE
#include <smtc_modem_test_api.h>
#endif
#include <smtc_rac_api.h>

#include <zephyr/pm/policy.h>

#include "lora_backend.h"
#include "usp_platform.h"
#include "../../common/radio_services.h"
#ifdef CONFIG_RZI_LORAWAN
#include "../../lorawan/lorawan_priv.h"
#endif

/* The RAC access id is the priority; both sit below every LoRaWAN task. */
#define TX_ID RAC_LOW_PRIORITY
#define RX_ID RAC_VERY_LOW_PRIORITY

#define RX_CONTINUOUS 65535U
/* Continuous receive is a chain of windows of this length. */
#define RX_WINDOW_MS  60000U

#ifdef CONFIG_LORA_BASICS_MODEM_TEST_MODE
/* smtc_modem_test_get_rssi() reports RSSI + 64. */
#define USP_TEST_RSSI_OFFSET 64
#endif

/* LoRa Basics Modem test-mode FSK packet format. */
#define FSK_PREAMBLE_DETECTOR RAL_GFSK_PREAMBLE_DETECTOR_MIN_16BITS
#define FSK_WHITENING_SEED    0x01FFU
#define FSK_CRC_SEED          0x1D0FU
#define FSK_CRC_POLYNOMIAL    0x1021U
static const uint8_t fsk_sync_word[] = {0xC1, 0x94, 0xC1};

struct rx_packet {
	uint8_t size;
	int16_t rssi_dbm;
	int8_t snr_db;
	uint8_t data[RZI_LORA_MAX_PAYLOAD];
};

K_MSGQ_DEFINE(p2p_rx_queue, sizeof(struct rx_packet), CONFIG_RZI_LORA_USP_RX_QUEUE_SIZE, 4);
static atomic_t p2p_rx_drop_count;

static uint32_t usp_rx_drops(void)
{
	return (uint32_t)atomic_get(&p2p_rx_drop_count);
}

/* Protected by the USP lock, which RAC callbacks also run under. */
static struct rzi_lora_config config;
static enum rzi_lora_modulation modulation = RZI_LORA_MOD_LORA;

/* RAC reservations persist while individual transactions start and finish. */
static bool rac_tx_reserved;
static bool rac_rx_reserved;
static bool modem_test_active;

static bool p2p_tx_in_flight;
static bool p2p_rx_active;
static bool p2p_rx_cancel_pending;
static bool continuous_rx_enabled;
static bool rx_for_test;

/* A test stop can wait for the RAC abort callback. */
static K_SEM_DEFINE(p2p_rx_cancel_done, 0, 1);
static void expire_rx(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(rx_expiry, expire_rx);
static int64_t rx_deadline_ms;
static uint8_t tx_buffer[RZI_LORA_MAX_PAYLOAD];
static uint8_t rx_buffer[RZI_LORA_MAX_PAYLOAD];

/* Zero and negative values are undelivered completion results. */
#define TX_NO_RESULT 1
static atomic_t pending_tx_result = ATOMIC_INIT(TX_NO_RESULT);

/* Protected by the USP mutex, including callbacks that re-enter the radio API. */
static bool delivering;
static bool p2p_pm_lock_held;

static void activity_get(void)
{
	if (!p2p_pm_lock_held) {
#ifdef CONFIG_PM
		pm_policy_state_all_lock_get();
#endif
		p2p_pm_lock_held = true;
	}
}

/*
 * With RX_IRQ_WAKE the radio IRQ wakes the system from STOP, so an open
 * receive window does not hold the PM reference. TX, a pending cancel, and
 * undelivered completions still do.
 */
static bool rx_holds_pm(void)
{
	return !IS_ENABLED(CONFIG_RZI_LORA_USP_RX_IRQ_WAKE) && p2p_rx_active;
}

static void activity_update(void)
{
	if (p2p_pm_lock_held && !delivering && !p2p_tx_in_flight && !rx_holds_pm() &&
	    !p2p_rx_cancel_pending && atomic_get(&pending_tx_result) == TX_NO_RESULT &&
	    k_msgq_num_used_get(&p2p_rx_queue) == 0U) {
#ifdef CONFIG_PM
		pm_policy_state_all_lock_put();
#endif
		p2p_pm_lock_held = false;
	}
}

static int rac_result(smtc_rac_return_code_t rc)
{
	switch (rc) {
	case SMTC_RAC_SUCCESS:
		return 0;
	case SMTC_RAC_BUSY:
		return -RZI_ERR_BUSY;
	case SMTC_RAC_INVALID_PARAMETER:
		return -RZI_ERR_INVALID;
	case SMTC_RAC_NOT_SUPPORTED:
	case SMTC_RAC_NOT_IMPLEMENTED:
		return -RZI_ERR_NOT_SUPPORTED;
	case SMTC_RAC_NOT_INITIALIZED:
		return -RZI_ERR_NOT_READY;
	case SMTC_RAC_TIMEOUT:
		return -RZI_ERR_TIMEOUT;
	default:
		return -RZI_ERR_IO;
	}
}

static ral_lora_bw_t map_bandwidth(uint32_t index)
{
	static const ral_lora_bw_t table[] = {
		RAL_LORA_BW_125_KHZ, RAL_LORA_BW_250_KHZ, RAL_LORA_BW_500_KHZ, RAL_LORA_BW_007_KHZ,
		RAL_LORA_BW_010_KHZ, RAL_LORA_BW_015_KHZ, RAL_LORA_BW_020_KHZ, RAL_LORA_BW_031_KHZ,
		RAL_LORA_BW_041_KHZ, RAL_LORA_BW_062_KHZ,
	};

	if (index >= ARRAY_SIZE(table)) {
		return RAL_LORA_BW_125_KHZ;
	}
	return table[index];
}

/* SX126x two-byte sync words (0x3444, 0x1424) carry the LoRa byte in their high nibbles. */
static uint8_t lora_sync_byte(uint16_t sync_word)
{
	if (sync_word > 0xFFU) {
		return (uint8_t)(((sync_word >> 8) & 0xF0U) | ((sync_word >> 4) & 0x0FU));
	}
	return (uint8_t)sync_word;
}

#ifdef CONFIG_LORA_BASICS_MODEM_TEST_MODE
static smtc_modem_test_mode_sync_word_t test_sync(uint16_t sync_word)
{
	switch (lora_sync_byte(sync_word)) {
	case 0x12U:
		return SYNC_WORD_0x12;
	case 0x21U:
		return SYNC_WORD_0x21;
	case 0x56U:
		return SYNC_WORD_0x56;
	default:
		return SYNC_WORD_0x34;
	}
}
#endif

static void fill_lora(smtc_rac_context_t *ctx, bool is_tx, uint16_t size, uint32_t timeout_ms)
{
	smtc_rac_radio_lora_params_t *lora = &ctx->radio_params.lora;

	ctx->modulation_type = SMTC_RAC_MODULATION_LORA;
	memset(lora, 0, sizeof(*lora));
	lora->is_tx = is_tx;
	lora->frequency_in_hz = config.frequency_hz;
	lora->sf = (ral_lora_sf_t)config.spreading_factor;
	lora->bw = map_bandwidth(config.bandwidth);
	lora->cr = (ral_lora_cr_t)(config.coding_rate + 1U);
	lora->preamble_len_in_symb = config.preamble_length;
	lora->header_type = config.fixed_length ? RAL_LORA_PKT_IMPLICIT : RAL_LORA_PKT_EXPLICIT;
	lora->invert_iq_is_on = config.iq_inverted ? 1U : 0U;
	lora->crc_is_on = 1U;
	lora->sync_word = (smtc_rac_lora_syncword_t)lora_sync_byte(config.sync_word);
	lora->tx_power_in_dbm = (uint8_t)config.tx_power_dbm;
	lora->tx_size = size;
	lora->rx_timeout_ms = timeout_ms;
	lora->symb_nb_timeout = config.symbol_timeout;
	lora->max_rx_size = sizeof(rx_buffer);
}

static void fill_fsk(smtc_rac_context_t *ctx, bool is_tx, uint16_t size, uint32_t timeout_ms)
{
	smtc_rac_radio_fsk_params_t *fsk = &ctx->radio_params.fsk;
	/* Carson bandwidth when the configuration holds a LoRa index, not hertz. */
	uint32_t bandwidth = config.bandwidth >= 4800U
				     ? config.bandwidth
				     : 2U * config.fsk_deviation + config.fsk_bitrate;

	ctx->modulation_type = SMTC_RAC_MODULATION_FSK;
	memset(fsk, 0, sizeof(*fsk));
	fsk->is_tx = is_tx;
	fsk->tx_size = size;
	fsk->max_rx_size = sizeof(rx_buffer);
	fsk->frequency_in_hz = config.frequency_hz;
	fsk->tx_power_in_dbm = config.tx_power_dbm;
	fsk->br_in_bps = config.fsk_bitrate;
	fsk->fdev_in_hz = config.fsk_deviation;
	fsk->bw_dsb_in_hz = bandwidth;
	fsk->pulse_shape = RAL_GFSK_PULSE_SHAPE_BT_1;
	fsk->header_type = config.fixed_length ? RAL_GFSK_PKT_FIX_LEN : RAL_GFSK_PKT_VAR_LEN;
	fsk->preamble_len_in_bits = config.preamble_length * 8U;
	fsk->preamble_detector = FSK_PREAMBLE_DETECTOR;
	fsk->sync_word_len_in_bits = sizeof(fsk_sync_word) * 8U;
	fsk->crc_type = RAL_GFSK_CRC_2_BYTES_INV;
	fsk->dc_free = RAL_GFSK_DC_FREE_WHITENING;
	fsk->sync_word = fsk_sync_word;
	fsk->whitening_seed = FSK_WHITENING_SEED;
	fsk->crc_seed = FSK_CRC_SEED;
	fsk->crc_polynomial = FSK_CRC_POLYNOMIAL;
	fsk->rx_timeout_ms = timeout_ms;
}

static int submit(uint8_t id, bool is_tx, uint16_t size, uint32_t timeout_ms)
{
	smtc_rac_context_t *ctx = smtc_rac_get_context(id);

	if (modulation == RZI_LORA_MOD_FSK) {
		fill_fsk(ctx, is_tx, size, timeout_ms);
	} else {
		fill_lora(ctx, is_tx, size, timeout_ms);
	}
	ctx->scheduler_config.scheduling = SMTC_RAC_ASAP_TRANSACTION;
	ctx->scheduler_config.start_time_ms = smtc_modem_hal_get_time_in_ms();
	return rac_result(smtc_rac_submit_radio_transaction(id));
}

static void on_tx_done(rp_status_t status)
{
	int error;

	switch (status) {
	case RP_STATUS_TX_DONE:
		error = 0;
		break;
	case RP_STATUS_TASK_ABORTED:
		/* Preempted by LoRaWAN or cancelled by stop(). */
		error = -RZI_ERR_BUSY;
		break;
	default:
		error = -RZI_ERR_IO;
		break;
	}
	p2p_tx_in_flight = false;
	atomic_set(&pending_tx_result, error);
	rzi_radio_dispatch_wake();
}

static int submit_rx_window(void)
{
	uint32_t window_ms = RX_WINDOW_MS;

	if (!continuous_rx_enabled) {
		int64_t remaining = rx_deadline_ms - k_uptime_get();

		if (remaining <= 0) {
			return -RZI_ERR_TIMEOUT;
		}
		window_ms = (uint32_t)remaining;
	}
	return submit(RX_ID, false, 0U, window_ms);
}

static void on_rx_done(rp_status_t status)
{
	const smtc_rac_context_t *ctx = smtc_rac_get_context(RX_ID);
	bool notify = false;
	bool again;

	if (p2p_rx_cancel_pending) {
		p2p_rx_cancel_pending = false;
		k_sem_give(&p2p_rx_cancel_done);
	}
	/* RAC timestamps wrap at 32 bits. Subtract the event age from 64-bit uptime. */
	int64_t now = k_uptime_get();
	uint32_t event_age = (uint32_t)now - ctx->smtc_rac_data_result.radio_end_timestamp_ms;
	bool in_window = continuous_rx_enabled || now - event_age < rx_deadline_ms;

	if (p2p_rx_active && in_window && status == RP_STATUS_RX_PACKET &&
	    ctx->smtc_rac_data_result.rx_size > 0U) {
		struct rx_packet packet = {
			.size = MIN(ctx->smtc_rac_data_result.rx_size, sizeof(packet.data)),
			.rssi_dbm = ctx->smtc_rac_data_result.rssi_result,
			.snr_db = ctx->smtc_rac_data_result.snr_result,
		};

		memcpy(packet.data, rx_buffer, packet.size);
		if (k_msgq_put(&p2p_rx_queue, &packet, K_NO_WAIT) == 0) {
			/* Keep the system awake through callback delivery. */
			activity_get();
			notify = true;
		} else {
			atomic_inc(&p2p_rx_drop_count);
		}
	}
	if (p2p_rx_active) {
		/*
		 * A timed receive ends with its first packet or its timeout. Windows
		 * cut short by higher-priority radio use resume until the deadline.
		 */
		again = continuous_rx_enabled || status == RP_STATUS_TASK_ABORTED;
		if (!again || submit_rx_window() != 0) {
			p2p_rx_active = false;
		}
	}
	if (!p2p_rx_active) {
		rx_for_test = false;
		(void)k_work_cancel_delayable(&rx_expiry);
	}
	activity_update();
	if (notify) {
		rzi_radio_dispatch_wake();
	}
}

static int open_radio(void)
{
	smtc_rac_context_t *ctx;

	if (rac_tx_reserved && rac_rx_reserved) {
		return 0;
	}
	if (!rac_tx_reserved) {
		if (smtc_rac_open_radio(TX_ID) != TX_ID) {
			return -RZI_ERR_NO_RESOURCE;
		}
		rac_tx_reserved = true;
	}
	if (smtc_rac_open_radio(RX_ID) != RX_ID) {
		int rc = rac_result(smtc_rac_close_radio(TX_ID));

		if (rc != 0) {
			return rc;
		}
		rac_tx_reserved = false;
		return -RZI_ERR_NO_RESOURCE;
	}
	rac_rx_reserved = true;
	ctx = smtc_rac_get_context(TX_ID);
	ctx->smtc_rac_data_buffer_setup.tx_payload_buffer = tx_buffer;
	ctx->smtc_rac_data_buffer_setup.size_of_tx_payload_buffer = sizeof(tx_buffer);
	ctx->scheduler_config.callback_post_radio_transaction = on_tx_done;
	ctx = smtc_rac_get_context(RX_ID);
	ctx->smtc_rac_data_buffer_setup.rx_payload_buffer = rx_buffer;
	ctx->smtc_rac_data_buffer_setup.size_of_rx_payload_buffer = sizeof(rx_buffer);
	ctx->scheduler_config.callback_post_radio_transaction = on_rx_done;
	return 0;
}

/* USP lock held. An aborted RAC request can complete on a later engine pass. */
static int cancel_rx(void)
{
	if (!p2p_rx_active) {
		return 0;
	}
	activity_get();
	k_sem_reset(&p2p_rx_cancel_done);
	p2p_rx_cancel_pending = true;
	p2p_rx_active = false;
	int rc = rac_result(smtc_rac_abort_radio_submit(RX_ID));

	if (rc != 0) {
		p2p_rx_active = true;
		p2p_rx_cancel_pending = false;
		activity_update();
	} else {
		(void)k_work_cancel_delayable(&rx_expiry);
	}
	return rc;
}

static void schedule_rx_expiry(void)
{
	int64_t remaining = MAX(rx_deadline_ms - k_uptime_get(), 0);

	(void)k_work_reschedule(&rx_expiry, K_MSEC(remaining));
}

static void expire_rx(struct k_work *work)
{
	ARG_UNUSED(work);
	rzi_usp_lock();
	if (p2p_rx_active && !continuous_rx_enabled) {
		if (k_uptime_get() >= rx_deadline_ms) {
			(void)cancel_rx();
		} else {
			schedule_rx_expiry();
		}
	}
	rzi_usp_unlock();
}

#ifdef CONFIG_LORA_BASICS_MODEM_TEST_MODE
static int abort_p2p(void)
{
	int rc = cancel_rx();

	if (rc != 0) {
		return rc;
	}
	if (p2p_tx_in_flight) {
		rc = rac_result(smtc_rac_abort_radio_submit(TX_ID));
		if (rc != 0) {
			return rc;
		}
	}
	/* RAC may finish cancellation on the next engine pass. */
	return p2p_rx_cancel_pending || p2p_tx_in_flight ? -RZI_ERR_BUSY : 0;
}

/* With the lock held. Test mode suspends LoRaWAN until leave_test_mode(). */
static int enter_test_mode(void)
{
	int rc;

	if (modem_test_active) {
		return 0;
	}
#ifdef CONFIG_RZI_LORAWAN
	smtc_modem_status_mask_t status;

	if (rzi_lorawan_owns_session()) {
		return -RZI_ERR_BUSY;
	}
	rc = rzi_usp_result(smtc_modem_get_status(0, &status));
	if (rc != 0) {
		return rc;
	}
	if (status & (SMTC_MODEM_STATUS_JOINED | SMTC_MODEM_STATUS_JOINING)) {
		return -RZI_ERR_BUSY;
	}
#endif
	rc = abort_p2p();
	if (rc != 0) {
		return rc;
	}
	rc = rzi_usp_result(smtc_modem_test_start());
	if (rc == 0) {
		modem_test_active = true;
	}
	activity_update();
	return rc;
}

static int leave_test_mode(void)
{
	int rc;

	if (!modem_test_active) {
		return 0;
	}
	rc = rzi_usp_result(smtc_modem_test_stop());
	if (rc == 0) {
		modem_test_active = false;
	}
	return rc;
}
#else
static int leave_test_mode(void)
{
	return 0;
}
#endif

/* An exclusive test owns the radio until TOFF on dual-service firmware. */
static int ordinary_radio_access(void)
{
#if defined(CONFIG_RZI_LORAWAN) && defined(CONFIG_LORA_BASICS_MODEM_TEST_MODE)
	return modem_test_active ? -RZI_ERR_BUSY : 0;
#else
	return leave_test_mode();
#endif
}

static int usp_set_modulation(enum rzi_lora_modulation value)
{
	int rc = 0;

	rzi_usp_lock();
	if (p2p_tx_in_flight || atomic_get(&pending_tx_result) != TX_NO_RESULT ||
	    k_msgq_num_used_get(&p2p_rx_queue) || p2p_rx_cancel_pending || modem_test_active ||
	    rx_for_test) {
		rc = -RZI_ERR_BUSY;
	} else {
		rc = cancel_rx();
		if (rc == 0 && p2p_rx_cancel_pending) {
			rc = -RZI_ERR_BUSY;
		}
	}
	if (rc == 0) {
		modulation = value;
	}
	rzi_usp_unlock();
	return rc;
}

static int usp_init(enum rzi_lora_modulation value)
{
	int rc;

	if (!rzi_usp_is_ready()) {
		return -RZI_ERR_NOT_READY;
	}
	rzi_usp_lock();
	rc = open_radio();
	if (rc == 0) {
		modulation = value;
	}
	rzi_usp_unlock();
	return rc;
}

static int usp_apply(const struct rzi_lora_config *next)
{
	rzi_usp_lock();
	config = *next;
	rzi_usp_unlock();
	return 0;
}

static int usp_send(const uint8_t *data, size_t size)
{
	int rc;

	rzi_usp_lock();
	rc = ordinary_radio_access();
	if (rc == 0 && (p2p_tx_in_flight || atomic_get(&pending_tx_result) != TX_NO_RESULT)) {
		rc = -RZI_ERR_BUSY;
	}
	if (rc == 0) {
		activity_get();
		memcpy(tx_buffer, data, size);
		rc = submit(TX_ID, true, (uint16_t)size, 0U);
		p2p_tx_in_flight = rc == 0;
	}
	activity_update();
	rzi_usp_unlock();
	return rc;
}

static int start_receive(uint32_t timeout_ms, bool for_test)
{
	int rc = ordinary_radio_access();

	if (rc != 0) {
		return rc;
	}
	if (timeout_ms == 0U) {
		return cancel_rx();
	}
	if (p2p_rx_active || p2p_rx_cancel_pending) {
		return -RZI_ERR_BUSY;
	}
	if (!IS_ENABLED(CONFIG_RZI_LORA_USP_RX_IRQ_WAKE)) {
		activity_get();
	}
	continuous_rx_enabled = timeout_ms == RX_CONTINUOUS;
	rx_deadline_ms = k_uptime_get() + timeout_ms;
	rc = submit_rx_window();
	p2p_rx_active = rc == 0;
	rx_for_test = p2p_rx_active && for_test;
	if (p2p_rx_active && !continuous_rx_enabled) {
		schedule_rx_expiry();
	}
	activity_update();
	return rc;
}

static int usp_receive(uint32_t timeout_ms)
{
	rzi_usp_lock();
	int rc = start_receive(timeout_ms, false);

	rzi_usp_unlock();
	return rc;
}

#ifdef CONFIG_LORA_BASICS_MODEM_TEST_MODE
/* If the first test action fails, release the mode we just acquired. */
static int finish_test_start(int rc, bool previously_owned)
{
	if (rc != 0 && !previously_owned && modem_test_active) {
		int cleanup = leave_test_mode();

		if (cleanup != 0) {
			return cleanup;
		}
	}
	return rc;
}

static int usp_test_rssi(void)
{
	int rc;

	rzi_usp_lock();
	bool previously_owned = modem_test_active;

	rc = enter_test_mode();
	if (rc == 0) {
		rc = rzi_usp_result(smtc_modem_test_rssi_lbt(config.frequency_hz, 125000U, 100U));
	}
	rc = finish_test_start(rc, previously_owned);
	rzi_usp_unlock();
	return rc;
}

static int usp_test_get_rssi(int16_t *rssi_dbm)
{
	int8_t raw = 0;
	int rc = -RZI_ERR_NOT_READY;

	rzi_usp_lock();
	if (modem_test_active) {
		rc = rzi_usp_result(smtc_modem_test_get_rssi(&raw));
	}
	rzi_usp_unlock();
	if (rc == 0) {
		*rssi_dbm = (int16_t)raw - USP_TEST_RSSI_OFFSET;
	}
	return rc;
}

static int usp_test_cw(uint32_t frequency_hz, int8_t power_dbm, uint32_t duration_ms)
{
	int rc;

	ARG_UNUSED(duration_ms);
	rzi_usp_lock();
	bool previously_owned = modem_test_active;

	rc = enter_test_mode();
	if (rc == 0) {
		rc = rzi_usp_result(smtc_modem_test_tx_cw(frequency_hz, power_dbm));
	}
	rc = finish_test_start(rc, previously_owned);
	rzi_usp_unlock();
	return rc;
}

static int usp_test_tone(void)
{
	struct rzi_lora_config current;

	rzi_usp_lock();
	current = config;
	rzi_usp_unlock();
	return usp_test_cw(current.frequency_hz, current.tx_power_dbm, 0U);
}

static int usp_test_tx(uint32_t packet_count)
{
	uint8_t payload[16] = {0};
	int rc;

	rzi_usp_lock();
	bool previously_owned = modem_test_active;

	rc = enter_test_mode();
	if (rc == 0) {
		rc = rzi_usp_result(smtc_modem_test_tx_lora(
			payload, sizeof(payload), config.frequency_hz, config.tx_power_dbm,
			(ral_lora_sf_t)config.spreading_factor, map_bandwidth(config.bandwidth),
			(ral_lora_cr_t)(config.coding_rate + 1U), test_sync(config.sync_word),
			config.iq_inverted, true, RAL_LORA_PKT_EXPLICIT, config.preamble_length,
			packet_count, 0U));
	}
	rc = finish_test_start(rc, previously_owned);
	rzi_usp_unlock();
	return rc;
}

static int usp_test_rx(uint32_t packet_count)
{
	ARG_UNUSED(packet_count);
	rzi_usp_lock();
	int rc = start_receive(RX_CONTINUOUS, true);

	rzi_usp_unlock();
	return rc;
}

static int usp_test_stop(void)
{
	int rc = 0;

	rzi_usp_lock();
	if (modem_test_active) {
		rc = leave_test_mode();
	} else if (rx_for_test) {
		rc = cancel_rx();
	}
	bool pending = rc == 0 && rx_for_test && p2p_rx_cancel_pending;

	rzi_usp_unlock();
	if (pending && k_sem_take(&p2p_rx_cancel_done, K_MSEC(250)) != 0) {
		return -RZI_ERR_BUSY;
	}
	return rc;
}
#endif

static bool usp_receive_active(void)
{
	bool receiving;

	rzi_usp_lock();
	receiving = p2p_rx_active && (continuous_rx_enabled || k_uptime_get() < rx_deadline_ms);
	rzi_usp_unlock();
	return receiving;
}

bool rzi_lora_dispatch_one(void)
{
	struct rx_packet packet;
	int result;

	if (atomic_get(&pending_tx_result) == TX_NO_RESULT &&
	    k_msgq_num_used_get(&p2p_rx_queue) == 0U) {
		return false;
	}

	/* Finish the RAC transaction before entering application code. The
	 * dispatcher is the only consumer and callbacks may submit another TX.
	 */
	rzi_usp_lock();
	result = atomic_set(&pending_tx_result, TX_NO_RESULT);
	if (result == TX_NO_RESULT && k_msgq_get(&p2p_rx_queue, &packet, K_NO_WAIT) != 0) {
		rzi_usp_unlock();
		return false;
	}
	delivering = true;
	rzi_usp_unlock();
	if (result != TX_NO_RESULT) {
		rzi_lora_publish_tx_done(result);
	} else {
		rzi_lora_publish_rx(packet.data, packet.size, packet.rssi_dbm, packet.snr_db);
	}
	rzi_usp_lock();
	delivering = false;
	activity_update();
	rzi_usp_unlock();
	return true;
}

const struct rzi_lora_backend_api rzi_lora_backend = {
	.init = usp_init,
	.set_modulation = usp_set_modulation,
	.apply_config = usp_apply,
	.send = usp_send,
	.receive = usp_receive,
#ifdef CONFIG_LORA_BASICS_MODEM_TEST_MODE
	.test_rssi = usp_test_rssi,
	.test_get_rssi = usp_test_get_rssi,
	.test_tone = usp_test_tone,
	.test_tx = usp_test_tx,
	.test_rx = usp_test_rx,
	.test_cw = usp_test_cw,
	.test_stop = usp_test_stop,
#endif
	.receive_active = usp_receive_active,
	.rx_drops = usp_rx_drops,
};
