/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Read the installed MCUboot version from its binary descriptors.
 */
#ifndef RZI_BOOT_VERSION_H
#define RZI_BOOT_VERSION_H

#include <stddef.h>
#include <stdint.h>

/** Return the version in the descriptor block, or NULL for missing or invalid data. */
const char *rzi_boot_version_parse(const uint8_t *data, size_t size);

/** Return a string in the mapped boot partition, or NULL if unavailable. */
const char *rzi_boot_version_get(void);

#endif /* RZI_BOOT_VERSION_H */
