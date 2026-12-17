/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Internal schema, cache and persistence for service-owned settings.
 */
#ifndef RZI_LORAWAN_SETTINGS_H
#define RZI_LORAWAN_SETTINGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The bundled LBM checks these limits separately and can partially apply a bad pair. */
static inline bool rzi_lorawan_csma_limits_valid(uint8_t changes, uint8_t backoffs)
{
	return changes >= 1U && changes <= 6U && backoffs >= 1U && backoffs <= 6U;
}

/* Known keys only. Missing keys return defaults and found=false. */
int rzi_lorawan_setting_read(const char *key, void *value, size_t size, bool *found);
/* Persist first, then publish to the cache. Unchanged cached values need no write. */
int rzi_lorawan_setting_write(const char *key, const void *value, size_t size);
/* Finish interrupted deletes before first access. Retry a failed clear explicitly. */
int rzi_lorawan_settings_clear(void);
/* Clear persisted settings and the credential cache under lorawan_credentials_lock. */
int rzi_lorawan_credentials_clear_settings(void);

#endif /* RZI_LORAWAN_SETTINGS_H */
