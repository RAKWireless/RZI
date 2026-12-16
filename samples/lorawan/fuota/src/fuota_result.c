/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
#include <string.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>
#include <rzi/storage/storage.h>
#include "fuota_result.h"

LOG_MODULE_DECLARE(rzi_fuota_sample, LOG_LEVEL_INF);

#define OUTBOX_SIZE 8
/* Atomic, CRC-protected little-endian NVS value shared by both images. */
static struct journal {
	uint32_t sequence;
	uint32_t active;
	uint8_t stage;
	uint8_t count;
	uint8_t reserved[2];
	uint8_t source[DIGEST_LEN];
	uint8_t target[DIGEST_LEN];
	struct fuota_pending_result pending[OUTBOX_SIZE];
} journal;
BUILD_ASSERT(sizeof(struct journal) == 76 + 8 * OUTBOX_SIZE);

static bool dirty;
static bool owns_attempt;
static uint32_t failed_generation;

static int save(void)
{
	int rc = rzi_storage_write_record("fuota", "results", 1, &journal, sizeof(journal));

	dirty = rc != 0;
	if (rc) {
		LOG_ERR("FUOTA result storage: %d", rc);
	}
	return rc;
}

static uint32_t next_id(void)
{
	if (++journal.sequence == 0U) {
		journal.sequence++;
	}
	return journal.sequence;
}

int fuota_result_load(void)
{
	uint16_t version;
	size_t size;
	int rc = rzi_storage_init();

	if (rc) {
		return rc;
	}
	rc = rzi_storage_read_record("fuota", "results", &version, &journal, sizeof(journal),
				     &size);
	if (rc && rc != -RZI_ERR_NOT_FOUND) {
		return rc;
	}
	if (rc == -RZI_ERR_NOT_FOUND) {
		memset(&journal, 0, sizeof(journal));
	}
	if (!rc && (version != 1 || size != sizeof(journal) || journal.count > OUTBOX_SIZE ||
		    journal.stage > ATTEMPT_TRIAL ||
		    !!journal.active != (journal.stage != ATTEMPT_EMPTY))) {
		return -RZI_ERR_BAD_MESSAGE;
	}
	return 0;
}

int fuota_result_flush(void)
{
	return dirty ? save() : 0;
}

enum fuota_attempt_phase fuota_result_phase(void)
{
	return journal.stage;
}

uint32_t fuota_result_active_id(void)
{
	return journal.active;
}

unsigned int fuota_result_match(const uint8_t digest[DIGEST_LEN])
{
	unsigned int match = MATCH_NONE;

	if (!memcmp(digest, journal.source, DIGEST_LEN)) {
		match |= MATCH_SOURCE;
	}
	if (!memcmp(digest, journal.target, DIGEST_LEN)) {
		match |= MATCH_TARGET;
	}
	return match;
}

int fuota_result_begin(const uint8_t source[DIGEST_LEN], const uint8_t target[DIGEST_LEN],
		       enum fuota_attempt_phase phase)
{
	owns_attempt = false;
	failed_generation = 0;
	if (journal.active || journal.count == OUTBOX_SIZE) {
		return -RZI_ERR_BUSY;
	}
	memcpy(journal.source, source, DIGEST_LEN);
	memcpy(journal.target, target, DIGEST_LEN);
	journal.active = next_id();
	journal.stage = phase;
	owns_attempt = phase == ATTEMPT_PREPARED;
	return save();
}

int fuota_result_mark_trial(void)
{
	journal.stage = ATTEMPT_TRIAL;
	return save();
}

int fuota_result_finish(uint8_t code, uint8_t reason, bool close_attempt)
{
	if (journal.count >= OUTBOX_SIZE - (journal.active && !close_attempt)) {
		return -RZI_ERR_NO_RESOURCE;
	}
	struct fuota_pending_result *result = &journal.pending[journal.count++];

	result->id = close_attempt && journal.active ? journal.active : next_id();
	result->code = code;
	result->reason = reason;
	if (close_attempt) {
		journal.active = 0;
		journal.stage = ATTEMPT_EMPTY;
		owns_attempt = false;
	}
	LOG_INF("FUOTA result %u: %02x/%02x", result->id, code, reason);
	return save();
}

int fuota_result_record_failure(uint32_t generation, uint8_t code, uint8_t reason)
{
	uint8_t count = journal.count;
	int rc;

	if (generation && generation == failed_generation) {
		return fuota_result_flush();
	}
	rc = fuota_result_finish(code, reason, owns_attempt);
	if (journal.count != count) {
		failed_generation = generation;
	}
	return rc;
}

const struct fuota_pending_result *fuota_result_head(void)
{
	return journal.count ? &journal.pending[0] : NULL;
}

int fuota_result_remove(uint32_t id)
{
	if (!journal.count || journal.pending[0].id != id) {
		return -RZI_ERR_NOT_FOUND;
	}
	journal.count--;
	memmove(journal.pending, journal.pending + 1, journal.count * sizeof(journal.pending[0]));
	return save();
}
