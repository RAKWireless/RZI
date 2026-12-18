/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/fff.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/ztest.h>
#include <smtc_modem_hal.h>
#include <smtc_modem_test_api.h>
#include <smtc_rac_api.h>

#include "lora_backend.h"
#include "lorawan_priv.h"
#include "usp_platform.h"
#include "../../../../src/common/radio_services.h"

DEFINE_FFF_GLOBALS;
FAKE_VALUE_FUNC(bool, rzi_lorawan_owns_session);
FAKE_VALUE_FUNC(smtc_modem_return_code_t, smtc_modem_test_start);
FAKE_VALUE_FUNC(smtc_modem_return_code_t, smtc_modem_test_stop);
FAKE_VALUE_FUNC(smtc_modem_return_code_t, smtc_modem_test_tx_cw, uint32_t, int8_t);
FAKE_VALUE_FUNC(smtc_modem_return_code_t, smtc_modem_test_get_rssi, int8_t *);
FAKE_VALUE_FUNC(smtc_modem_return_code_t, smtc_modem_test_rssi_lbt, uint32_t, uint32_t, uint16_t);
FAKE_VALUE_FUNC(smtc_modem_return_code_t, smtc_modem_test_tx_lora, uint8_t *, uint8_t, uint32_t,
		int8_t, ral_lora_sf_t, ral_lora_bw_t, ral_lora_cr_t,
		smtc_modem_test_mode_sync_word_t, bool, bool, ral_lora_pkt_len_modes_t, uint32_t,
		uint32_t, uint32_t);
FAKE_VOID_FUNC(rzi_lora_notify_poll);
FAKE_VOID_FUNC(rzi_lora_publish_tx_done, int);
FAKE_VOID_FUNC(rzi_lora_publish_rx, const uint8_t *, size_t, int16_t, int8_t);
FAKE_VALUE_FUNC(smtc_rac_return_code_t, smtc_rac_submit_radio_transaction, uint8_t);

static smtc_rac_context_t tx;
static smtc_rac_context_t rx;
static smtc_modem_status_mask_t status;
static unsigned int aborts;
static bool defer_abort;
static K_MUTEX_DEFINE(lock);
static K_SEM_DEFINE(delivered, 0, CONFIG_RZI_LORA_USP_RX_QUEUE_SIZE);
static k_tid_t callback_thread;
static atomic_t wan_pending;
static K_SEM_DEFINE(wan_delivered, 0, 1);
static k_tid_t wan_thread;

bool rzi_lorawan_dispatch_one(void)
{
	if (!atomic_cas(&wan_pending, 1, 0)) {
		return false;
	}
	wan_thread = k_current_get();
	k_sem_give(&wan_delivered);
	return true;
}

static void tx_delivered(int error)
{
	ARG_UNUSED(error);
	callback_thread = k_current_get();
	k_sem_give(&delivered);
}

static void rx_delivered(const uint8_t *data, size_t size, int16_t rssi, int8_t snr)
{
	ARG_UNUSED(data);
	ARG_UNUSED(size);
	ARG_UNUSED(rssi);
	ARG_UNUSED(snr);
	callback_thread = k_current_get();
	k_sem_give(&delivered);
}

static void wait_delivery(void)
{
	zassert_ok(k_sem_take(&delivered, K_SECONDS(1)));
	zassert_not_equal(callback_thread, k_current_get());
}

void rzi_usp_lock(void)
{
	k_mutex_lock(&lock, K_FOREVER);
}
void rzi_usp_unlock(void)
{
	k_mutex_unlock(&lock);
}
bool rzi_usp_is_ready(void)
{
	return true;
}
uint32_t smtc_modem_hal_get_time_in_ms(void)
{
	return k_uptime_get_32();
}
uint8_t smtc_rac_open_radio(smtc_rac_priority_t priority)
{
	return priority;
}
smtc_rac_return_code_t smtc_rac_close_radio(uint8_t id)
{
	return SMTC_RAC_SUCCESS;
}
smtc_rac_context_t *smtc_rac_get_context(uint8_t id)
{
	return id == RAC_LOW_PRIORITY ? &tx : &rx;
}
smtc_modem_return_code_t smtc_modem_get_status(uint8_t stack, smtc_modem_status_mask_t *out)
{
	*out = status;
	return SMTC_MODEM_RC_OK;
}
int rzi_usp_result(smtc_modem_return_code_t rc)
{
	return rc == SMTC_MODEM_RC_OK ? 0 : -RZI_ERR_IO;
}
smtc_rac_return_code_t smtc_rac_abort_radio_submit(uint8_t id)
{
	aborts++;
	if (defer_abort) {
		return SMTC_RAC_SUCCESS;
	}
	smtc_rac_get_context(id)->scheduler_config.callback_post_radio_transaction(
		RP_STATUS_TASK_ABORTED);
	return SMTC_RAC_SUCCESS;
}

static void prepare(void *fixture)
{
	RESET_FAKE(smtc_modem_test_start);
	RESET_FAKE(smtc_modem_test_stop);
	RESET_FAKE(smtc_modem_test_tx_cw);
	RESET_FAKE(rzi_lorawan_owns_session);
	RESET_FAKE(rzi_lora_publish_tx_done);
	RESET_FAKE(rzi_lora_publish_rx);
	rzi_lora_publish_tx_done_fake.custom_fake = tx_delivered;
	rzi_lora_publish_rx_fake.custom_fake = rx_delivered;
	k_sem_reset(&delivered);
	RESET_FAKE(smtc_rac_submit_radio_transaction);
	aborts = 0;
	defer_abort = false;
	status = 0;
	zassert_ok(rzi_lora_backend.init(RZI_LORA_MOD_LORA));
}

static void finish(void *fixture)
{
	zassert_ok(rzi_lora_backend.receive(0));
}

ZTEST(usp_coexistence, test_join_protection_preserves_receiver)
{
	zassert_ok(rzi_lora_backend.receive(65535));
	rzi_lorawan_owns_session_fake.return_val = true;
	zassert_equal(rzi_lora_backend.test_tone(), -RZI_ERR_BUSY);
	rzi_lorawan_owns_session_fake.return_val = false;
	status = SMTC_MODEM_STATUS_JOINED;
	zassert_equal(rzi_lora_backend.test_tone(), -RZI_ERR_BUSY);
	zassert_equal(aborts, 0);
	zassert_equal(smtc_modem_test_start_fake.call_count, 0);
	zassert_ok(rzi_lora_backend.test_stop());
	zassert_true(rzi_lora_backend.receive_active());
}

ZTEST(usp_coexistence, test_exclusive_stop_failure_retains_ownership)
{
	uint8_t packet = 1;

	zassert_ok(rzi_lora_backend.test_tone());
	zassert_equal(rzi_lora_backend.send(&packet, 1), -RZI_ERR_BUSY);
	zassert_equal(rzi_lora_backend.receive(1), -RZI_ERR_BUSY);
	zassert_equal(rzi_lora_backend.set_modulation(RZI_LORA_MOD_FSK), -RZI_ERR_BUSY);
	smtc_modem_test_stop_fake.return_val = SMTC_MODEM_RC_FAIL;
	zassert_equal(rzi_lora_backend.test_stop(), -RZI_ERR_IO);
	zassert_equal(rzi_lora_backend.receive(1), -RZI_ERR_BUSY);
	smtc_modem_test_stop_fake.return_val = SMTC_MODEM_RC_OK;
	zassert_ok(rzi_lora_backend.test_stop());
	zassert_equal(smtc_modem_test_stop_fake.call_count, 2);
	zassert_ok(rzi_lora_backend.receive(100));
}

ZTEST(usp_coexistence, test_test_rx_stop_and_failed_start_cleanup)
{
	zassert_ok(rzi_lora_backend.test_rx(3));
	zassert_ok(rzi_lora_backend.test_stop());
	zassert_false(rzi_lora_backend.receive_active());
	zassert_equal(aborts, 1);
	smtc_modem_test_tx_cw_fake.return_val = SMTC_MODEM_RC_FAIL;
	zassert_equal(rzi_lora_backend.test_tone(), -RZI_ERR_IO);
	zassert_equal(smtc_modem_test_stop_fake.call_count, 1);
	zassert_ok(rzi_lora_backend.receive(100));
}

ZTEST(usp_coexistence, test_toff_waits_for_test_receiver_cancellation)
{
	zassert_ok(rzi_lora_backend.test_rx(1));
	defer_abort = true;
	zassert_equal(rzi_lora_backend.test_stop(), -RZI_ERR_BUSY);
	zassert_equal(rzi_lora_backend.receive(100), -RZI_ERR_BUSY);
	rx.smtc_rac_data_result.rx_size = 1;
	rx.scheduler_config.callback_post_radio_transaction(RP_STATUS_RX_PACKET);
	zassert_not_equal(k_sem_take(&delivered, K_MSEC(10)), 0);
	zassert_equal(rzi_lora_publish_rx_fake.call_count, 0);
	zassert_ok(rzi_lora_backend.test_stop());
	defer_abort = false;
	zassert_ok(rzi_lora_backend.receive(100));
}

ZTEST(usp_coexistence, test_switch_waits_for_receiver_abort)
{
	zassert_ok(rzi_lora_backend.receive(65535));
	defer_abort = true;
	zassert_equal(rzi_lora_backend.set_modulation(RZI_LORA_MOD_FSK), -RZI_ERR_BUSY);
	zassert_equal(rzi_lora_backend.set_modulation(RZI_LORA_MOD_FSK), -RZI_ERR_BUSY);
	rx.scheduler_config.callback_post_radio_transaction(RP_STATUS_TASK_ABORTED);
	defer_abort = false;
	zassert_ok(rzi_lora_backend.set_modulation(RZI_LORA_MOD_FSK));
}

ZTEST(usp_coexistence, test_one_wakeup_services_both_queues)
{
	uint8_t packet = 3;

	zassert_ok(rzi_lora_backend.send(&packet, 1));
	/* Queue both results before the dispatcher runs. Only TX signals it. */
	k_sched_lock();
	atomic_set(&wan_pending, 1);
	tx.scheduler_config.callback_post_radio_transaction(RP_STATUS_TX_DONE);
	k_sched_unlock();

	zassert_ok(k_sem_take(&wan_delivered, K_SECONDS(1)));
	wait_delivery();
	zassert_equal(callback_thread, wan_thread);
	zassert_equal(rzi_lora_publish_tx_done_fake.call_count, 1);
}

ZTEST(usp_coexistence, test_tx_preemption_delivered_once)
{
	uint8_t packet = 3;

	zassert_ok(rzi_lora_backend.send(&packet, 1));
	zassert_equal(rzi_lora_backend.set_modulation(RZI_LORA_MOD_FSK), -RZI_ERR_BUSY);
	/* RAC invokes the completion while the engine owns the USP mutex. */
	rzi_usp_lock();
	tx.scheduler_config.callback_post_radio_transaction(RP_STATUS_TASK_ABORTED);
	zassert_equal(rzi_lora_backend.set_modulation(RZI_LORA_MOD_FSK), -RZI_ERR_BUSY);
	zassert_equal(rzi_lora_backend.send(&packet, 1), -RZI_ERR_BUSY);
	zassert_not_equal(k_sem_take(&delivered, K_MSEC(10)), 0);
	rzi_usp_unlock();
	wait_delivery();
	zassert_equal(rzi_lora_publish_tx_done_fake.call_count, 1);
	zassert_equal(rzi_lora_publish_tx_done_fake.arg0_val, -RZI_ERR_BUSY);
	zassert_ok(rzi_lora_backend.send(&packet, 1));
	tx.scheduler_config.callback_post_radio_transaction(RP_STATUS_TX_DONE);
	wait_delivery();
	zassert_equal(rzi_lora_publish_tx_done_fake.call_count, 2);
	zassert_ok(rzi_lora_publish_tx_done_fake.arg0_val);
}

ZTEST(usp_coexistence, test_preemption_respects_original_deadline)
{
	zassert_ok(rzi_lora_backend.receive(100));
	k_sleep(K_MSEC(30));
	rx.scheduler_config.callback_post_radio_transaction(RP_STATUS_TASK_ABORTED);
	zassert_true(rzi_lora_backend.receive_active());
	zassert_true(rx.radio_params.lora.rx_timeout_ms < 100);
	k_sleep(K_MSEC(100));
	zassert_false(rzi_lora_backend.receive_active());
	zassert_equal(aborts, 1);
	zassert_ok(rzi_lora_backend.receive(65535));
	rx.scheduler_config.callback_post_radio_transaction(RP_STATUS_TASK_ABORTED);
	zassert_true(rzi_lora_backend.receive_active());
	zassert_ok(rzi_lora_backend.set_modulation(RZI_LORA_MOD_FSK));
	zassert_false(rzi_lora_backend.receive_active());
}

ZTEST(usp_coexistence, test_rx_snr_in_db)
{
	const int8_t samples[] = {-7, 9};

	zassert_ok(rzi_lora_backend.receive(65535));
	for (size_t i = 0; i < ARRAY_SIZE(samples); i++) {
		rx.smtc_rac_data_result.rx_size = 1;
		rx.smtc_rac_data_result.snr_result = samples[i];
		rzi_usp_lock();
		rx.scheduler_config.callback_post_radio_transaction(RP_STATUS_RX_PACKET);
		zassert_equal(rzi_lora_backend.set_modulation(RZI_LORA_MOD_FSK), -RZI_ERR_BUSY);
		rzi_usp_unlock();
		wait_delivery();
		zassert_equal(rzi_lora_publish_rx_fake.call_count, i + 1);
		zassert_equal(rzi_lora_publish_rx_fake.arg3_val, samples[i]);
	}
	zassert_ok(rzi_lora_backend.set_modulation(RZI_LORA_MOD_FSK));
}

ZTEST(usp_coexistence, test_rx_queue_counts_dropped_packets)
{
	uint32_t before = rzi_lora_backend.rx_drops();

	zassert_ok(rzi_lora_backend.receive(65535));
	rzi_usp_lock();
	for (size_t i = 0; i <= CONFIG_RZI_LORA_USP_RX_QUEUE_SIZE; i++) {
		rx.smtc_rac_data_result.rx_size = 1;
		rx.scheduler_config.callback_post_radio_transaction(RP_STATUS_RX_PACKET);
	}
	zassert_equal(rzi_lora_backend.rx_drops(), before + 1);
	rzi_usp_unlock();
	for (size_t i = 0; i < CONFIG_RZI_LORA_USP_RX_QUEUE_SIZE; i++) {
		wait_delivery();
	}
	zassert_equal(rzi_lora_publish_rx_fake.call_count, CONFIG_RZI_LORA_USP_RX_QUEUE_SIZE);
	zassert_ok(rzi_lora_backend.set_modulation(RZI_LORA_MOD_FSK));
}

ZTEST_SUITE(usp_coexistence, NULL, NULL, prepare, finish, NULL);
