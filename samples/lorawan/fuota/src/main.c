/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <zephyr/app_version.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/util.h>
#include <zephyr/sys/byteorder.h>
#include <string.h>
#if defined(CONFIG_HWINFO)
#include <zephyr/drivers/hwinfo.h>
#endif
#include <rzi/at/at.h>
#include <rzi/at/uart.h>
#include <rzi/lorawan/fuota.h>
#include <rzi/lorawan/lorawan.h>
#include <rzi/version.h>

#ifdef CONFIG_IMG_MANAGER
#include <zephyr/dfu/mcuboot.h>
#endif

#include <uplink_log.h>

#if defined(CONFIG_RZI_MCUBOOT_FUOTA_RESULT)
#include <rzi/boot/fuota_handoff.h>
#endif

#include "uplink_log_rzi.h"
#include "fuota_result.h"

static __maybe_unused void ignore_result(int result)
{
	ARG_UNUSED(result);
}

LOG_MODULE_REGISTER(rzi_fuota_sample, LOG_LEVEL_INF);

#define AT_UART_NODE       DT_ALIAS(rzi_at_uart)
#define RETRY_DELAY_S      5
#define RETRY_DELAY        K_SECONDS(RETRY_DELAY_S)
#define UPLINK_INTERVAL_MS 15000

#if !DT_NODE_EXISTS(AT_UART_NODE)
#error "The board overlay must define the rzi-at-uart alias"
#endif

#if defined(CONFIG_BOARD_RAK3372_F)
#define DEVICE_CODE UPLINK_LOG_MODULE_RAK3172_F
#elif defined(CONFIG_BOARD_RAK4631)
#define DEVICE_CODE UPLINK_LOG_MODULE_RAK4630
#else
#define DEVICE_CODE UPLINK_LOG_MODULE_UNKNOWN
#endif

static const struct device *const at_uart = DEVICE_DT_GET(AT_UART_NODE);
static K_SEM_DEFINE(stack_ready, 0, 1);
static K_SEM_DEFINE(join_done, 0, 1);
static volatile bool joined;
static enum rzi_fuota_state fuota_state;

static const char *tx_status_str(enum rzi_lorawan_tx_status status)
{
	switch (status) {
	case RZI_LORAWAN_EVENT_TXDONE_SENT:
		return "TXDONE_SENT";
	case RZI_LORAWAN_EVENT_TXDONE_CONFIRMED:
		return "TXDONE_CONFIRMED";
	case RZI_LORAWAN_EVENT_TXDONE_NOT_SENT:
		return "TXDONE_NOT_SENT";
	default:
		return "TXDONE_UNKNOWN";
	}
}

static void log_uplink_done(const struct rzi_lorawan_tx_result *tx)
{
	if (tx->error != 0) {
		LOG_WRN("%s: %s", tx_status_str(tx->status), rzi_err_str(tx->error));
		return;
	}
	LOG_INF("%s", tx_status_str(tx->status));
}

static const char *fuota_state_str(enum rzi_fuota_state state)
{
	switch (state) {
	case RZI_FUOTA_STATE_IDLE:
		return "idle";
	case RZI_FUOTA_STATE_PRECONFIG:
		return "preconfig";
	case RZI_FUOTA_STATE_RECEIVING:
		return "receiving";
	case RZI_FUOTA_STATE_VERIFYING:
		return "verifying";
	case RZI_FUOTA_STATE_INSTALLING:
		return "installing";
	case RZI_FUOTA_STATE_RUNNING_NEW:
		return "running_new";
	case RZI_FUOTA_STATE_REPORTING:
		return "reporting";
	case RZI_FUOTA_STATE_FAILED:
		return "failed";
	default:
		return "unknown";
	}
}

static void on_event(const struct rzi_lorawan_event *event, void *user_data)
{
	ARG_UNUSED(user_data);
	uplink_log_rzi_on_lorawan_event(event);
	switch (event->type) {
	case RZI_LORAWAN_EVENT_READY:
		k_sem_give(&stack_ready);
		break;
	case RZI_LORAWAN_EVENT_STATE_CHANGED:
		if (event->state == RZI_LORAWAN_STATE_READY) {
			k_sem_give(&stack_ready);
		}
		break;
	case RZI_LORAWAN_EVENT_JOINED:
		joined = true;
		k_sem_give(&join_done);
		break;
	case RZI_LORAWAN_EVENT_JOIN_FAILED:
		joined = false;
		k_sem_give(&join_done);
		break;
	case RZI_LORAWAN_EVENT_TXDONE:
		log_uplink_done(&event->tx);
		break;
	case RZI_LORAWAN_EVENT_DOWNDATA:
		LOG_INF("Downlink: port %u, %u bytes, RSSI %d dBm, SNR %d/4 dB",
			event->downlink.port, (unsigned int)event->downlink.size,
			event->downlink.rssi_dbm, event->downlink.snr_quarter_db);
		break;
	case RZI_LORAWAN_EVENT_ERROR:
		LOG_ERR("Error: %s", rzi_err_str(event->error));
		break;
	default:
		break;
	}
}

static bool fuota_flash_error(int err)
{
	if (err < 0) {
		err = -err;
	}
	return err == RZI_ERR_IO || err == RZI_ERR_NO_RESOURCE || err == RZI_ERR_NO_DEVICE;
}

static void fuota_air_event(enum rzi_fuota_reason reason, int last_error, bool write_failed,
			    uint8_t *code, uint8_t *detail)
{
	*detail = 0U;
	/* An incomplete image with a write error is a flash failure, not a short transfer. */
	if (write_failed &&
	    (reason == RZI_FUOTA_REASON_NONE || reason == RZI_FUOTA_REASON_FRAG_INCOMPLETE)) {
		*code = UPLINK_LOG_EVENT_FUOTA_TRANSFER_FAIL;
		*detail = UPLINK_LOG_FUOTA_TRANSFER_FLASH;
		return;
	}
	switch (reason) {
	case RZI_FUOTA_REASON_FRAG_INCOMPLETE:
		*code = UPLINK_LOG_EVENT_FUOTA_TRANSFER_FAIL;
		*detail = UPLINK_LOG_FUOTA_TRANSFER_INCOMPLETE;
		return;
	case RZI_FUOTA_REASON_FLASH_FAIL:
		*code = UPLINK_LOG_EVENT_FUOTA_TRANSFER_FAIL;
		*detail = UPLINK_LOG_FUOTA_TRANSFER_FLASH;
		return;
	case RZI_FUOTA_REASON_HDR_DEVICE:
		*code = UPLINK_LOG_EVENT_FUOTA_HEADER_FAIL;
		*detail = UPLINK_LOG_FUOTA_HEADER_DEVICE;
		return;
	case RZI_FUOTA_REASON_HDR_CRC:
		*code = UPLINK_LOG_EVENT_FUOTA_HEADER_FAIL;
		*detail = UPLINK_LOG_FUOTA_HEADER_CRC;
		return;
	case RZI_FUOTA_REASON_HDR_BASE:
		*code = UPLINK_LOG_EVENT_FUOTA_HEADER_FAIL;
		*detail = UPLINK_LOG_FUOTA_HEADER_BASE;
		return;
	case RZI_FUOTA_REASON_HDR_LENGTH:
		*code = UPLINK_LOG_EVENT_FUOTA_HEADER_FAIL;
		*detail = UPLINK_LOG_FUOTA_HEADER_LENGTH;
		return;
	case RZI_FUOTA_REASON_SIGN_FAIL:
		*code = UPLINK_LOG_EVENT_FUOTA_CONFIRM_FAIL;
		*detail = UPLINK_LOG_FUOTA_CONFIRM_SIGN;
		return;
	case RZI_FUOTA_REASON_DELTA_APPLY_FAIL:
		if (fuota_flash_error(last_error)) {
			*code = UPLINK_LOG_EVENT_FUOTA_TRANSFER_FAIL;
			*detail = UPLINK_LOG_FUOTA_TRANSFER_FLASH;
			return;
		}
		*code = UPLINK_LOG_EVENT_FUOTA_PATCH_FAIL;
		return;
	case RZI_FUOTA_REASON_FAIL:
	case RZI_FUOTA_REASON_HDR_INVALID:
	case RZI_FUOTA_REASON_HDR_VERSION:
		*code = UPLINK_LOG_EVENT_FUOTA_OTHER;
		return;
	case RZI_FUOTA_REASON_NONE:
	default:
		break;
	}
	*code = UPLINK_LOG_EVENT_FUOTA_TRANSFER_FAIL;
	*detail = UPLINK_LOG_FUOTA_TRANSFER_INCOMPLETE;
}

static K_MUTEX_DEFINE(result_lock);
static atomic_t hold_result_uplink;
static bool ready;
static bool upgrade_boot;
static uint32_t submitted;
static atomic_t disposition;
static atomic_t removed_tag;

/* MCUboot's SHA-256 TLV identifies the signed image even for equal versions.
 * Trust the bootloader for verification. Never infer a signature error here. */
static int digest(uint8_t area_id, uint8_t out[DIGEST_LEN])
{
	const struct flash_area *area;
	uint8_t header[16];
	uint8_t tlv[4];
	uint32_t pos, end;
	int rc = flash_area_open(area_id, &area);

	if (rc) {
		return -RZI_ERR_IO;
	}
	rc = -RZI_ERR_BAD_MESSAGE;
	if (flash_area_read(area, 0, header, sizeof(header)) ||
	    sys_get_le32(header) != 0x96f3b83d) {
		goto done;
	}
	pos = sys_get_le16(header + 8) + sys_get_le16(header + 10);
	uint32_t payload = sys_get_le32(header + 12);

	if (pos > area->fa_size || payload > area->fa_size - pos) {
		goto done;
	}
	pos += payload;
	if (area->fa_size - pos < 4 || flash_area_read(area, pos, tlv, 4) ||
	    sys_get_le16(tlv) != 0x6907) {
		goto done;
	}
	uint16_t total = sys_get_le16(tlv + 2);

	if (total < 4 || total > area->fa_size - pos) {
		goto done;
	}
	end = pos + total;
	pos += 4;
	while (end - pos >= 4) {
		if (flash_area_read(area, pos, tlv, 4)) {
			break;
		}
		pos += 4;
		uint16_t length = sys_get_le16(tlv + 2);

		if (length > end - pos) {
			break;
		}
		if (tlv[0] == 0x10 && length == DIGEST_LEN) {
			rc = flash_area_read(area, pos, out, DIGEST_LEN) ? -RZI_ERR_IO : 0;
			break;
		}
		pos += length;
	}
done:
	flash_area_close(area);
	return rc;
}

static int prepare(void)
{
	uint8_t source[DIGEST_LEN], target[DIGEST_LEN];
	int rc;

	k_mutex_lock(&result_lock, K_FOREVER);
	rc = ready ? digest(PARTITION_ID(slot0_partition), source) : -RZI_ERR_NOT_READY;
	if (!rc) {
		rc = digest(PARTITION_ID(slot1_partition), target);
	}
	if (!rc) {
		rc = fuota_result_begin(source, target, ATTEMPT_PREPARED);
	}
#if defined(CONFIG_RZI_MCUBOOT_FUOTA_RESULT)
	if (!rc) {
		rzi_fuota_boot_request(fuota_result_active_id());
	}
#endif
	k_mutex_unlock(&result_lock);
	return rc;
}

static int failure(uint32_t generation, uint8_t code, uint8_t reason)
{
	k_mutex_lock(&result_lock, K_FOREVER);
	int rc = ready ? fuota_result_record_failure(generation, code, reason) : -RZI_ERR_NOT_READY;
	k_mutex_unlock(&result_lock);
	return rc;
}

/* The finish timer can run on Zephyr's small system workqueue stack. Its
 * only caller is that single worker. Perform flash/NVS operations on main
 * and return the durable result before the Service requests TEST. */
enum request_kind {
	REQUEST_NONE,
	REQUEST_PREPARE,
	REQUEST_FAILURE
};
static atomic_t request;
static K_SEM_DEFINE(request_done, 0, 1);
static struct {
	uint32_t generation;
	uint8_t code, reason;
	int rc;
} deferred;

static int defer(enum request_kind kind, uint32_t generation, uint8_t code, uint8_t reason)
{
	deferred.generation = generation;
	deferred.code = code;
	deferred.reason = reason;
	atomic_set(&request, kind);
	uplink_log_rzi_wakeup();
	k_sem_take(&request_done, K_FOREVER);
	return deferred.rc;
}

static int fuota_result_before_test(void *unused)
{
	ARG_UNUSED(unused);
	return k_current_get() == k_work_queue_thread_get(&k_sys_work_q)
		       ? defer(REQUEST_PREPARE, 0, 0, 0)
		       : prepare();
}

static int fuota_result_failure(uint32_t generation, uint8_t code, uint8_t reason)
{
	return k_current_get() == k_work_queue_thread_get(&k_sys_work_q)
		       ? defer(REQUEST_FAILURE, generation, code, reason)
		       : failure(generation, code, reason);
}

static int reconcile(void)
{
	uint8_t running[DIGEST_LEN];
	int swap = mcuboot_swap_type();
	bool confirmed = boot_is_img_confirmed();
	bool trial = swap == BOOT_SWAP_TYPE_REVERT && !confirmed;
	enum fuota_attempt_phase phase = fuota_result_phase();
	int rc;

	if (phase == ATTEMPT_EMPTY && !trial) {
		return 0;
	}
	rc = digest(PARTITION_ID(slot0_partition), running);
	if (rc) {
		return rc;
	}
	if (phase == ATTEMPT_EMPTY) {
		/* A trial from a legacy V1 has no PREPARED record. */
		uint8_t source[DIGEST_LEN];

		rc = digest(PARTITION_ID(slot1_partition), source);
		return rc ? rc : fuota_result_begin(source, running, ATTEMPT_TRIAL);
	}
	unsigned int match = fuota_result_match(running);

#if defined(CONFIG_RZI_MCUBOOT_FUOTA_RESULT)
	if (phase == ATTEMPT_PREPARED) {
		enum rzi_fuota_boot_result result = rzi_fuota_boot_result(fuota_result_active_id());

		if (result == RZI_FUOTA_BOOT_TEST || result == RZI_FUOTA_BOOT_SIGN_FAIL) {
			upgrade_boot = true;
		}
		if (result == RZI_FUOTA_BOOT_SIGN_FAIL && (match & MATCH_SOURCE) &&
		    swap == BOOT_SWAP_TYPE_NONE) {
			return fuota_result_finish(UPLINK_LOG_EVENT_FUOTA_CONFIRM_FAIL,
						   UPLINK_LOG_FUOTA_CONFIRM_SIGN, true);
		}
	}
#endif

	if (trial && (match & MATCH_TARGET)) {
		return fuota_result_mark_trial();
	}
	if (swap == BOOT_SWAP_TYPE_TEST || swap < 0) {
		return 0;
	}
	if (confirmed && phase == ATTEMPT_TRIAL) {
		if (match == MATCH_TARGET) {
			upgrade_boot = true;
			return fuota_result_finish(UPLINK_LOG_EVENT_FUOTA_SUCCESS, 0, true);
		}
		if (match == MATCH_SOURCE) {
			upgrade_boot = true;
			return fuota_result_finish(UPLINK_LOG_EVENT_FUOTA_CONFIRM_FAIL,
						   UPLINK_LOG_FUOTA_CONFIRM_ROLLBACK, true);
		}
	}
	return fuota_result_finish(UPLINK_LOG_EVENT_FUOTA_OTHER, 0, true);
}

static int fuota_result_boot(void)
{
	int rc = fuota_result_load();

	if (!rc) {
		rc = reconcile();
	}
#if defined(CONFIG_RZI_MCUBOOT_FUOTA_RESULT)
	if (!rc && fuota_result_phase() == ATTEMPT_EMPTY) {
		rzi_fuota_boot_clear();
	}
#endif
	ready = rc == 0;
	return rc;
}

static bool confirm_running_image(void)
{
	bool fuota_boot = upgrade_boot;

	k_mutex_lock(&result_lock, K_FOREVER);
	if (ready && !boot_is_img_confirmed()) {
		bool trial = mcuboot_swap_type() == BOOT_SWAP_TYPE_REVERT;
		int rc = boot_write_img_confirmed();

		if (rc == 0) {
			LOG_INF("Running image confirmed");
			if (trial && fuota_result_phase() == ATTEMPT_TRIAL) {
				fuota_boot = true;
				(void)fuota_result_finish(UPLINK_LOG_EVENT_FUOTA_SUCCESS, 0, true);
			}
		} else {
			LOG_ERR("Image confirm failed: %d", rc);
		}
	}
	k_mutex_unlock(&result_lock);
	return fuota_boot;
}

static void fuota_result_removed(uint32_t tag, enum uplink_log_disposition why, void *unused)
{
	ARG_UNUSED(unused);
	atomic_set(&disposition, why);
	atomic_set(&removed_tag, tag);
}

static void fuota_result_poll(void)
{
	enum request_kind kind = atomic_set(&request, REQUEST_NONE);

	if (kind != REQUEST_NONE) {
		deferred.rc = kind == REQUEST_PREPARE ? prepare()
						      : failure(deferred.generation, deferred.code,
								deferred.reason);
		/* A no-swap reboot must not transmit the result in this boot. */
		if (!atomic_get(&hold_result_uplink)) {
			k_sem_give(&request_done);
			kind = REQUEST_NONE;
		}
	}

	k_mutex_lock(&result_lock, K_FOREVER);
	if (!ready) {
		if (fuota_result_boot()) {
			goto done;
		}
		(void)confirm_running_image();
	}
	if (fuota_result_flush()) {
		goto done;
	}
	uint32_t tag = (uint32_t)atomic_set(&removed_tag, 0);
	const struct fuota_pending_result *head = fuota_result_head();

	if (head && submitted && tag == submitted && tag == head->id) {
		submitted = 0;
		enum uplink_log_disposition why = atomic_get(&disposition);
		if (why != UPLINK_LOG_EVICTED) {
			if (fuota_result_remove(tag)) {
				goto done;
			}
			LOG_INF("FUOTA result %u closed: %s", tag,
				why == UPLINK_LOG_ACKNOWLEDGED ? "ACK" : "TTL");
			head = fuota_result_head();
		}
	}
	if (head && !submitted && !atomic_get(&hold_result_uplink)) {
		const struct uplink_log_event event = {
			.domain = UPLINK_LOG_EVENT_DOMAIN_FUOTA,
			.code = head->code,
			.data = {head->reason},
		};
		if (uplink_log_submit_event_tracked(&event, head->id) == UPLINK_LOG_OK) {
			submitted = head->id;
		}
	}
done:
	k_mutex_unlock(&result_lock);
	if (kind != REQUEST_NONE) {
		k_sem_give(&request_done);
	}
}

static int queue_fuota_result(const struct rzi_fuota_round *round, bool have_round)
{
	struct rzi_fuota_status snapshot = {0};
	uint8_t code, reason;
	uint32_t generation = have_round ? round->generation : 0;

	ignore_result(rzi_fuota_get_status(&snapshot));
	fuota_air_event(snapshot.reason, snapshot.last_error, have_round && round->write_failed,
			&code, &reason);
	int rc = fuota_result_failure(generation, code, reason);

	if (rc) {
		LOG_ERR("FUOTA result store failed: %d", rc);
	}
	return rc;
}

static int persist_rejected_result(void *user_data)
{
	struct rzi_fuota_round round;
	bool have_round = rzi_fuota_get_round(&round) == 0;

	ARG_UNUSED(user_data);
	atomic_set(&hold_result_uplink, true);
	return queue_fuota_result(have_round ? &round : NULL, have_round);
}

static void on_fuota_state(enum rzi_fuota_state state, void *user_data)
{
	ARG_UNUSED(user_data);
	LOG_INF("FUOTA %s", fuota_state_str(state));
	if (state == RZI_FUOTA_STATE_RECEIVING) {
		uplink_log_rzi_set_paused(true);
	} else if (state == RZI_FUOTA_STATE_FAILED || state == RZI_FUOTA_STATE_IDLE ||
		   state == RZI_FUOTA_STATE_PRECONFIG) {
		uplink_log_rzi_set_paused(false);
	}
	/* The session ended before reconstruction reported a result. */
	if (fuota_state == RZI_FUOTA_STATE_RECEIVING && state == RZI_FUOTA_STATE_PRECONFIG) {
		struct rzi_fuota_round round;
		bool have_round = rzi_fuota_get_round(&round) == 0;

		(void)queue_fuota_result(have_round ? &round : NULL, have_round);
	}
	fuota_state = state;
}

static void on_fuota_session_started(void *user_data)
{
	ARG_UNUSED(user_data);
	LOG_INF("FUOTA transfer started");
}

static void on_fuota_complete(int status, void *user_data)
{
	ARG_UNUSED(user_data);
	if (status == 0) {
		/* The installer still owns this boot, including the interval before TEST. */
		LOG_INF("FUOTA finished");
		return;
	}
	struct rzi_fuota_round round;
	bool have_round = rzi_fuota_get_round(&round) == 0;

	LOG_ERR("FUOTA failed: %s", rzi_err_str(status));
	/* A no-swap reboot reports the persisted failure on the next boot. */
	atomic_set(&hold_result_uplink, rzi_fuota_plain_reboot_pending());
	(void)queue_fuota_result(have_round ? &round : NULL, have_round);
}

static void on_fuota_process_needed(void *user_data)
{
	ARG_UNUSED(user_data);
	uplink_log_rzi_wakeup();
}

static const struct rzi_lorawan_callbacks callbacks = {
	.on_event = on_event,
};

static const struct rzi_fuota_callbacks fuota_callbacks = {
	.state_changed = on_fuota_state,
	.session_started = on_fuota_session_started,
	.complete = on_fuota_complete,
	.prepare_test = fuota_result_before_test,
	.prepare_plain_reboot = persist_rejected_result,
	.process_needed = on_fuota_process_needed,
};

static bool periodic_snapshot(void *user_data, struct uplink_log_periodic *out)
{
	ARG_UNUSED(user_data);
	out->power_source = UPLINK_LOG_POWER_SOURCE_UNKNOWN;
	out->charging_status = UPLINK_LOG_CHARGING_UNKNOWN;
	out->voltage_mv = 0U;
	out->rssi_dbm = uplink_log_rzi_last_rssi();
	out->snr_db = uplink_log_rzi_last_snr();
	out->tx_fail_count = uplink_log_rzi_tx_fail_count();
	out->health = UPLINK_LOG_HEALTH_SENSOR | UPLINK_LOG_HEALTH_POWER | UPLINK_LOG_HEALTH_SYSTEM;
	return true;
}

static enum uplink_log_reset_reason read_reset_reason(void)
{
#if defined(CONFIG_HWINFO)
	uint32_t cause;

	if (hwinfo_get_reset_cause(&cause) == 0) {
		ignore_result(hwinfo_clear_reset_cause());
		if ((cause & RESET_WATCHDOG) != 0U) {
			return UPLINK_LOG_RESET_WATCHDOG;
		}
		if ((cause & RESET_POR) != 0U) {
			return UPLINK_LOG_RESET_POWER_ON;
		}
	}
#endif
	return UPLINK_LOG_RESET_UNKNOWN;
}

static void submit_boot_report(enum uplink_log_reset_reason reset_reason, uint32_t join_failures)
{
	const struct uplink_log_boot boot = {
		.fw_version = {APP_VERSION_MAJOR, APP_VERSION_MINOR, APP_PATCHLEVEL, APP_TWEAK},
		.reset_reason = reset_reason,
		.cap_fuota = true,
		.cap_full = true,
		.cap_delta = IS_ENABLED(CONFIG_RZI_LORAWAN_FUOTA_DIFF) &&
			     IS_ENABLED(CONFIG_RZI_LORAWAN_BACKEND_USP) &&
			     PARTITION_EXISTS(slot0_partition) &&
			     PARTITION_EXISTS(slot1_partition) &&
			     PARTITION_EXISTS(fuota_delta_partition),
		.cap_rollback = IS_ENABLED(CONFIG_MCUBOOT_BOOTLOADER_MODE_SWAP_SCRATCH),
		.join_fail_count = (uint8_t)MIN(join_failures, UINT8_MAX),
	};
	int rc = uplink_log_submit_boot(&boot);

	if (rc != UPLINK_LOG_OK) {
		LOG_WRN("Boot report not queued: %d", rc);
	}
}

static void report_running_image(enum uplink_log_reset_reason reset_reason, uint32_t join_failures)
{
	bool fuota_boot = confirm_running_image();

	submit_boot_report(fuota_boot ? UPLINK_LOG_RESET_FUOTA : reset_reason, join_failures);
}

static int start_at(void)
{
	int rc;

	if (!device_is_ready(at_uart)) {
		return -RZI_ERR_NO_DEVICE;
	}

	/* USB CDC waits until the host opens the port. A plain UART returns. */
	if (DT_NODE_HAS_COMPAT(AT_UART_NODE, zephyr_cdc_acm_uart)) {
		uint32_t dtr = 0;

		for (int i = 0; i < 100 && dtr == 0; i++) {
			(void)uart_line_ctrl_get(at_uart, UART_LINE_CTRL_DTR, &dtr);
			k_msleep(100);
		}
	}

	rc = rzi_at_uart_init(at_uart);
	if (rc != 0) {
		return rc;
	}
	return rzi_at_publish_event("BOOT:RZI_%s_%s", rzi_version_get_string(), CONFIG_BOARD);
}

static bool credentials_stored(void)
{
	uint8_t stored[16];

	return rzi_lorawan_get_dev_eui(stored, 8) == 0 && rzi_lorawan_get_app_eui(stored, 8) == 0 &&
	       rzi_lorawan_get_app_key(stored, 16) == 0;
}

static int request_join(void)
{
	int rc;

	joined = false;
	k_sem_reset(&join_done);
	rc = rzi_lorawan_join(1, 0, RZI_LORAWAN_JOIN_INTERVAL_DEFAULT, 0);
	if (rc != 0) {
		LOG_WRN("Join rejected: %s", rzi_err_str(rc));
		return rc;
	}
	LOG_INF("Joining");
	k_sem_take(&join_done, K_FOREVER);
	if (!joined) {
		LOG_WRN("Join failed, retrying in %d s", RETRY_DELAY_S);
		return -RZI_ERR_NOT_READY;
	}
	return 0;
}

int main(void)
{
	static const uint8_t payload[] = "RZI FUOTA";
	const struct uplink_log_options log_options = {
		.device_code = DEVICE_CODE,
		.periodic_snapshot = periodic_snapshot,
		.event_removed = fuota_result_removed,
	};
	enum uplink_log_reset_reason reset_reason = read_reset_reason();
	enum rzi_lorawan_region region;
	uint32_t join_failures = 0U;
	int64_t next_uplink;
	int rc;

	rc = fuota_result_boot();
	if (rc != 0) {
		LOG_ERR("FUOTA journal unavailable: %d", rc);
	}
	(void)rzi_fuota_set_device_code(DEVICE_CODE);
	rc = uplink_log_rzi_init(&log_options);
	if (rc != UPLINK_LOG_OK) {
		LOG_ERR("Uplink log init failed: %d", rc);
		return -EINVAL;
	}
	rc = rzi_fuota_register_callbacks(&fuota_callbacks);
	if (rc != 0) {
		LOG_ERR("FUOTA callback registration failed: %s", rzi_err_str(rc));
		return rc;
	}
	rc = rzi_lorawan_register_callbacks(&callbacks);
	if (rc != 0) {
		LOG_ERR("Callback registration failed: %s", rzi_err_str(rc));
		return rc;
	}
	rc = start_at();
	if (rc != 0) {
		LOG_ERR("AT start failed: %s", rzi_err_str(rc));
		return rc;
	}
	LOG_INF("RZI LoRaWAN FUOTA sample %d.%d.%d.%d", APP_VERSION_MAJOR, APP_VERSION_MINOR,
		APP_PATCHLEVEL, APP_TWEAK);
	/* AT+DEVEUI, AT+APPEUI and AT+APPKEY must already be stored. */
	while (!credentials_stored()) {
		k_msleep(500);
	}
	rc = rzi_lorawan_get_region(&region);
	if (rc != 0) {
		LOG_ERR("Region read failed: %s", rzi_err_str(rc));
		return rc;
	}
	rc = rzi_lorawan_init(region);
	if (rc != 0 && rc != -RZI_ERR_ALREADY) {
		LOG_ERR("LoRaWAN init failed: %s", rzi_err_str(rc));
		return rc;
	}

	k_sem_take(&stack_ready, K_FOREVER);

	while (request_join() != 0) {
		join_failures++;
		ignore_result(rzi_lorawan_leave());
		k_sleep(RETRY_DELAY);
	}
	LOG_INF("Joined");
	report_running_image(reset_reason, join_failures);

	next_uplink = k_uptime_get();
	for (;;) {
		bool poll = false;
		uint32_t wait_ms;

		ignore_result(rzi_fuota_process(&poll));
		fuota_result_poll();
		/* Service control polls take priority, then due logs, then business data. */
		wait_ms = poll ? 0U : uplink_log_rzi_process();
		int64_t now = k_uptime_get();

		if (poll) {
			rc = rzi_lorawan_send_empty(false, 0, RZI_LORAWAN_MSG_UNCONFIRMED);
			if (rc != 0 && rc != -RZI_ERR_BUSY) {
				LOG_WRN("FUOTA status poll rejected: %s", rzi_err_str(rc));
			}
		} else if (!uplink_log_rzi_paused() && now >= next_uplink) {
			if (rzi_fuota_uplink_allowed()) {
				rc = rzi_lorawan_send(1, payload, sizeof(payload) - 1,
						      RZI_LORAWAN_MSG_UNCONFIRMED);
				if (rc != 0 && rc != -RZI_ERR_BUSY) {
					LOG_WRN("Uplink rejected: %s", rzi_err_str(rc));
				}
			}
			next_uplink = now + UPLINK_INTERVAL_MS;
		}
		if (!uplink_log_rzi_paused()) {
			uint32_t business_wait = (uint32_t)MAX(next_uplink - k_uptime_get(), 0);

			wait_ms = MIN(wait_ms, business_wait);
		}
		uplink_log_rzi_wait(wait_ms);
	}
}
