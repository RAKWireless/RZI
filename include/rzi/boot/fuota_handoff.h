/* SPDX-License-Identifier: Apache-2.0 */
#ifndef RZI_BOOT_FUOTA_HANDOFF_H
#define RZI_BOOT_FUOTA_HANDOFF_H

#include <stdint.h>

enum rzi_fuota_boot_result {
	RZI_FUOTA_BOOT_NONE,
	RZI_FUOTA_BOOT_REQUESTED,
	RZI_FUOTA_BOOT_TEST,
	RZI_FUOTA_BOOT_SIGN_FAIL,
};

void rzi_fuota_boot_request(uint32_t attempt);
enum rzi_fuota_boot_result rzi_fuota_boot_result(uint32_t attempt);
void rzi_fuota_boot_clear(void);

/* MCUboot calls these only for a secondary-slot TEST. */
void rzi_fuota_boot_test_started(void);
void rzi_fuota_boot_signature_failed(void);

#endif
