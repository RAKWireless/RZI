/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
#ifndef FUOTA_SAMPLE_RESULT_H
#define FUOTA_SAMPLE_RESULT_H

#include <stdbool.h>
#include <stdint.h>

#define DIGEST_LEN 32

enum fuota_attempt_phase {
	ATTEMPT_EMPTY,
	ATTEMPT_PREPARED,
	ATTEMPT_TRIAL
};
enum fuota_image_match {
	MATCH_NONE = 0,
	MATCH_SOURCE = 1,
	MATCH_TARGET = 2
};

struct fuota_pending_result {
	uint32_t id;
	uint8_t code;
	uint8_t reason;
	uint8_t reserved[2];
};

/* Sample-private NVS store. The caller serializes access. The head pointer
 * is valid only until the next store operation. Writes return RZI errors.
 */
int fuota_result_load(void);
int fuota_result_flush(void);
enum fuota_attempt_phase fuota_result_phase(void);
uint32_t fuota_result_active_id(void);
unsigned int fuota_result_match(const uint8_t digest[DIGEST_LEN]);
int fuota_result_begin(const uint8_t source[DIGEST_LEN], const uint8_t target[DIGEST_LEN],
		       enum fuota_attempt_phase phase);
int fuota_result_mark_trial(void);
int fuota_result_finish(uint8_t code, uint8_t reason, bool close_attempt);
int fuota_result_record_failure(uint32_t generation, uint8_t code, uint8_t reason);
const struct fuota_pending_result *fuota_result_head(void);
int fuota_result_remove(uint32_t id);

#endif
