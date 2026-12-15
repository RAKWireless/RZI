/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Retained SRAM handoff for the outcome of an MCUboot FUOTA trial.
 */
#ifndef RZI_BOOT_FUOTA_HANDOFF_H
#define RZI_BOOT_FUOTA_HANDOFF_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Result associated with one upgrade attempt across reset. */
enum rzi_fuota_boot_result {
	RZI_FUOTA_BOOT_NONE,
	RZI_FUOTA_BOOT_REQUESTED,
	RZI_FUOTA_BOOT_TEST,
	RZI_FUOTA_BOOT_SIGN_FAIL,
};

/** Record the nonzero journal attempt ID before requesting TEST. */
void rzi_fuota_boot_request(uint32_t attempt);
/** Read the result, or NONE for an invalid or unrelated attempt. */
enum rzi_fuota_boot_result rzi_fuota_boot_result(uint32_t attempt);
/** Invalidate the retained result. */
void rzi_fuota_boot_clear(void);

/** Called by MCUboot before validating the secondary slot for TEST. */
void rzi_fuota_boot_test_started(void);
/** Called by MCUboot when a trial fails signature validation. */
void rzi_fuota_boot_signature_failed(void);

#ifdef __cplusplus
}
#endif

#endif /* RZI_BOOT_FUOTA_HANDOFF_H */
