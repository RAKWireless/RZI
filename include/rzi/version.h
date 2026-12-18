/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief RZI SDK version information.
 */
#ifndef RZI_VERSION_H
#define RZI_VERSION_H

#include <rzi/version_generated.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @defgroup rzi_version RZI SDK version
 *  @brief Process-wide RZI SDK version query.
 *
 *  The build generates RZI_VERSION_STRING and its numeric components
 *  RZI_VERSION_MAJOR, RZI_VERSION_MINOR and RZI_VERSION_PATCH from CHANGELOG.md.
 *
 *  @since 0.1.0
 *  @version 0.1.0
 *  @{
 */

/**
 * @brief Return the canonical RZI SDK semantic version.
 *
 * @return Static null-terminated version string.
 */
const char *rzi_version_get_string(void);

/** @} */

#ifdef __cplusplus
}
#endif

#endif /* RZI_VERSION_H */
