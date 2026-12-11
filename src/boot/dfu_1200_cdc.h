/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */

#ifndef RZI_DFU_1200_CDC_H
#define RZI_DFU_1200_CDC_H

#include <stddef.h>
#include "dfu_1200_frame.h"

struct dfu_cdc_frame {
	uint64_t last_ms;
	size_t matched;
	bool rejected;
};

static inline bool dfu_cdc_receive(struct dfu_cdc_frame *frame, uint32_t baud, const uint8_t *data,
				   size_t len, uint64_t now_ms)
{
	if (data == NULL || baud != 1200 || now_ms - frame->last_ms >= 12) {
		frame->matched = 0;
		frame->rejected = false;
	}
	frame->last_ms = now_ms;
	if (data == NULL || baud != 1200 || frame->rejected) {
		return false;
	}
	for (size_t i = 0; i < len; ++i) {
		if (data[i] != dfu_request[frame->matched]) {
			frame->rejected = true;
			return false;
		}
		if (++frame->matched == sizeof(dfu_request)) {
			frame->rejected = true;
			return true;
		}
	}
	return false;
}
#endif
