/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#ifndef RZI_DFU_1200_CDC_H
#define RZI_DFU_1200_CDC_H

#include <stdbool.h>
#include <stdint.h>

static inline bool dfu_cdc_enter(uint32_t previous, uint32_t current)
{
	return previous != 1200U && current == 1200U;
}

#endif
