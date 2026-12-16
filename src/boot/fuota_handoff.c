/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Retained SRAM handoff for the outcome of an MCUboot FUOTA trial.
 */
#include <rzi/boot/fuota_handoff.h>
#include <zephyr/devicetree.h>
#include <zephyr/sys/barrier.h>
#include <zephyr/sys/util.h>

#define HANDOFF_NODE  DT_NODELABEL(rzi_fuota_handoff)
#define HANDOFF_CHECK UINT32_C(0x525a464c)
#define RESULT_MASK   UINT32_C(0x3)

struct boot_handoff {
	uint32_t attempt;
	uint32_t status;
};

BUILD_ASSERT(DT_REG_SIZE(HANDOFF_NODE) >= sizeof(struct boot_handoff));
BUILD_ASSERT(DT_REG_ADDR(HANDOFF_NODE) % __alignof__(struct boot_handoff) == 0);
BUILD_ASSERT(RZI_FUOTA_BOOT_SIGN_FAIL <= RESULT_MASK);

static volatile struct boot_handoff *const handoff =
	(volatile struct boot_handoff *)DT_REG_ADDR(HANDOFF_NODE);

static uint32_t encode_status(uint32_t attempt, enum rzi_fuota_boot_result result)
{
	uint32_t check = HANDOFF_CHECK ^ (attempt * UINT32_C(0x9e3779b1));

	return (check & ~RESULT_MASK) | (uint32_t)result;
}

/* MCUboot can advance an existing attempt with one aligned SRAM write. */
static void write_status(uint32_t status)
{
	handoff->status = status;
	barrier_dmem_fence_full();
}

void rzi_fuota_boot_request(uint32_t attempt)
{
	write_status(0U);
	handoff->attempt = attempt;
	barrier_dmem_fence_full();
	write_status(encode_status(attempt, RZI_FUOTA_BOOT_REQUESTED));
}

enum rzi_fuota_boot_result rzi_fuota_boot_result(uint32_t attempt)
{
	uint32_t status = handoff->status;
	enum rzi_fuota_boot_result result = (enum rzi_fuota_boot_result)(status & RESULT_MASK);

	if (attempt == 0U || result == RZI_FUOTA_BOOT_NONE || handoff->attempt != attempt ||
	    status != encode_status(attempt, result)) {
		return RZI_FUOTA_BOOT_NONE;
	}
	return result;
}

void rzi_fuota_boot_clear(void)
{
	write_status(0U);
}

void rzi_fuota_boot_test_started(void)
{
	uint32_t attempt = handoff->attempt;

	if (rzi_fuota_boot_result(attempt) == RZI_FUOTA_BOOT_REQUESTED) {
		write_status(encode_status(attempt, RZI_FUOTA_BOOT_TEST));
	}
}

void rzi_fuota_boot_signature_failed(void)
{
	uint32_t attempt = handoff->attempt;

	if (rzi_fuota_boot_result(attempt) == RZI_FUOTA_BOOT_TEST) {
		write_status(encode_status(attempt, RZI_FUOTA_BOOT_SIGN_FAIL));
	}
}
