/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Shared AT+NWM working-mode state.
 */
#ifndef RZI_AT_NETWORK_MODE_H
#define RZI_AT_NETWORK_MODE_H

#include <rzi/network_mode.h>

/** Return the current working mode. */
enum rzi_network_mode rzi_at_get_network_mode(void);

/** Apply a mode change to the raw radio when its AT package is enabled. */
int rzi_at_lora_on_network_mode(enum rzi_network_mode mode);

/**
 * Store the build default and update the AT working mode after success.
 * Used when P2P radio initialization fails, so the next boot still brings AT up.
 */
int rzi_at_restore_default_network_mode(void);

#endif /* RZI_AT_NETWORK_MODE_H */
