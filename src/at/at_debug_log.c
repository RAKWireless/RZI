/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Diagnostic log output over the AT transport.
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log_backend.h>
#include <zephyr/logging/log_ctrl.h>
#include <zephyr/logging/log_output.h>
#include <zephyr/sys/atomic.h>

#include <rzi/storage/storage.h>

#include "at_priv.h"

static atomic_t enabled;
static bool stored_value_valid;
static atomic_t dropped_pending;

/* The deferred logger owns these buffers. A diagnostic line uses one AT write. */
#define LINE_PREFIX      "\r\n#LOG "
#define LINE_CONTENT_MAX 160U
static char line[sizeof(LINE_PREFIX) - 1U + LINE_CONTENT_MAX + sizeof("\r\n")] = LINE_PREFIX;
static size_t content_len;
static bool truncated;

static void finish_line(void)
{
	size_t end = sizeof(LINE_PREFIX) - 1U + content_len;

	if (truncated) {
		memcpy(line + end - 3U, "...", 3);
	}
	memcpy(line + end, "\r\n", sizeof("\r\n"));
	if (atomic_get(&enabled)) {
		(void)rzi_at_write_raw(line);
	}
	content_len = 0;
	truncated = false;
}

static int collect_text(uint8_t *data, size_t length, void *ctx)
{
	ARG_UNUSED(ctx);
	for (size_t i = 0; i < length; ++i) {
		if (data[i] == '\n') {
			finish_line();
		} else if (data[i] != '\r') {
			if (content_len < LINE_CONTENT_MAX) {
				line[sizeof(LINE_PREFIX) - 1U + content_len++] =
					data[i] < ' ' ? ' ' : (char)data[i];
			} else {
				truncated = true;
			}
		}
	}
	return (int)length;
}

static uint8_t format_buffer[32];
LOG_OUTPUT_DEFINE(at_log_output, collect_text, format_buffer, sizeof(format_buffer));

static void process(const struct log_backend *const backend, union log_msg_generic *msg)
{
	ARG_UNUSED(backend);
	if (!atomic_get(&enabled) || k_is_in_isr() || !z_log_item_is_msg(msg) ||
	    log_msg_get_level(&msg->log) == LOG_LEVEL_NONE ||
	    log_msg_get_source_id(&msg->log) < 0) {
		return;
	}
	/* Report on the next record, while log_flush() can synchronize with this writer. */
	uint32_t dropped = (uint32_t)atomic_set(&dropped_pending, 0);

	if (dropped != 0U) {
		log_output_dropped_process(&at_log_output, dropped);
	}
	log_output_msg_process(&at_log_output, &msg->log,
			       LOG_OUTPUT_FLAG_LEVEL | LOG_OUTPUT_FLAG_TIMESTAMP |
				       LOG_OUTPUT_FLAG_FORMAT_TIMESTAMP);
	if (content_len != 0U) {
		finish_line();
	}
}

static void dropped(const struct log_backend *const backend, uint32_t count)
{
	ARG_UNUSED(backend);
	if (atomic_get(&enabled)) {
		atomic_add(&dropped_pending, count);
	}
}

static void panic(const struct log_backend *const backend)
{
	/* The interrupted thread may already own the AT mutex. */
	log_backend_deactivate(backend);
}

static const struct log_backend_api backend_api = {
	.process = process,
	.dropped = dropped,
	.panic = panic,
};

LOG_BACKEND_DEFINE(at_debug_backend, backend_api, false);

static bool selected_source(const char *name)
{
	const char *entry = CONFIG_RZI_AT_DEBUG_LOG_SOURCES;
	size_t name_len = strlen(name);

	while (*entry != '\0') {
		size_t len = strcspn(entry, ",");

		if (len == name_len && strncmp(name, entry, len) == 0) {
			return true;
		}
		entry += len;
		if (*entry != '\0') {
			++entry;
		}
	}
	return false;
}

static void apply_level(bool enable)
{
	atomic_set(&enabled, enable);
	for (uint32_t i = 0; i < log_src_cnt_get(0); ++i) {
		const char *name = log_source_name_get(0, i);

		if (name != NULL && selected_source(name)) {
			log_filter_set(&at_debug_backend, 0, i,
				       enable ? LOG_LEVEL_INF : LOG_LEVEL_NONE);
		}
	}
	if (!enable) {
		/* No TX lock is held. Finish any in-flight write and retire old records
		 * before the command replies or a subsequent enable can replay them.
		 */
		log_flush();
		atomic_clear(&dropped_pending);
	}
}

void rzi_at_debug_log_init(void)
{
	uint8_t value;

	/* Manual activation avoids a race with deferred logger startup overwriting the filters. */
	log_backend_enable(&at_debug_backend, NULL, LOG_LEVEL_NONE);
	stored_value_valid =
		rzi_storage_read("rzi", RZI_AT_DEBUG_KEY, &value, sizeof(value)) == 0 &&
		value <= 1U;
	if (stored_value_valid && value == 1U) {
		apply_level(true);
	}
}

bool rzi_at_debug_log_enabled(void)
{
	return atomic_get(&enabled) != 0;
}

int rzi_at_debug_log_set(bool enable)
{
	uint8_t value = enable ? 1U : 0U;
	int rc;

	if (stored_value_valid && enable == rzi_at_debug_log_enabled()) {
		return 0;
	}
	rc = rzi_storage_write("rzi", RZI_AT_DEBUG_KEY, &value, sizeof(value));
	if (rc != 0) {
		return rc;
	}
	stored_value_valid = true;
	apply_level(enable);
	return 0;
}
