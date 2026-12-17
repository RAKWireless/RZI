/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Internal contract shared by raw LoRa AT command groups.
 */
#ifndef RZI_AT_COMMAND_LORA_PRIV_H
#define RZI_AT_COMMAND_LORA_PRIV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <rzi/lora/lora.h>

#include "../../at_priv.h"

/** Convert an exact-length hexadecimal string into bytes. */
int rzi_at_lora_hex_to_bin(const char *hex, uint8_t *out, size_t out_len);

/** Convert bytes into an uppercase, NUL-terminated hexadecimal string. */
void rzi_at_lora_bin_to_hex(const uint8_t *in, size_t len, char *out);

/** Parse a base-10 integer command argument. */
int rzi_at_lora_parse_long(const char *argument, long *value);

/** Parse a 0/1 boolean command argument. */
int rzi_at_lora_parse_bool(const char *argument, bool *value);

/** Apply the P2P modulation selected by AT+NWM at startup. */
int rzi_at_lora_restore_modulation(void);

/** Ensure the raw LoRa service is active for the current AT+NWM preference. */
int rzi_at_lora_ensure_active(void);

#endif /* RZI_AT_COMMAND_LORA_PRIV_H */
