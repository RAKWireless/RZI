/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Recognize the 1200-baud DFU request from UART RX edge timings.
 */

#ifndef DFU_1200_FRAME_H
#define DFU_1200_FRAME_H

#include <stdbool.h>
#include <stdint.h>

/* One 1200 8N1 write following an idle-high interval. */
#define DFU_IDLE_US      12000U
#define DFU_STOP_HALF_US 417U
/* RAK3372 restores the PLL on wake. RAK3372-F runs directly from MSI. */
#if defined(CONFIG_BOARD_RAK3172_STM32WLE5XX_RZI)
#define DFU_RESUME_US 450U
#else
#define DFU_RESUME_US 250U
#endif

static const uint8_t dfu_request[] = {'R', 'Z', 'I', '-', 'D', 'F', 'U'};

struct dfu_frame {
	uint64_t last_edge_us;
	uint8_t byte;
	uint8_t bit;
	bool active;
	bool wake_start;
	bool high;
};

static inline bool dfu_stop_pending(const struct dfu_frame *f)
{
	/* The final 'U' has a low data bit 7 and a rising edge at its stop bit. */
	return f->active && f->byte == sizeof(dfu_request) - 1 && f->bit == 9;
}

static inline bool dfu_frame_complete(const struct dfu_frame *f, uint64_t now)
{
	return dfu_stop_pending(f) && now - f->last_edge_us >= DFU_STOP_HALF_US;
}

static inline bool dfu_bit_level(uint8_t byte, unsigned int bit)
{
	return bit == 9 || (bit > 0 && (byte & (1U << (bit - 1U))) != 0);
}

static inline void dfu_frame_edge(struct dfu_frame *f, uint64_t now, bool high, bool wake)
{
	uint64_t elapsed = now - f->last_edge_us;
	bool previous = f->high;

	f->last_edge_us = now;
	f->high = high;
	if (!high && previous && elapsed >= DFU_IDLE_US) {
		f->active = true;
		f->wake_start = wake;
		f->byte = 0;
		f->bit = 0;
		return;
	}
	if (!f->active || previous == high || dfu_stop_pending(f)) {
		f->active = false;
		return;
	}

	/* Match each run of identical bits, including the start and stop bits. */
	unsigned int next = f->bit + 1U;

	while (next < 10 && dfu_bit_level(dfu_request[f->byte], next) == previous) {
		next++;
	}
	unsigned int duration_us = ((next - f->bit) * 2500U + 1U) / 3U;
	unsigned int tolerance_us = 65U + duration_us / 40U;

	/* STOP exit can delay only the initial falling-edge timestamp of 'R'. */
	unsigned int resume_us = f->wake_start && f->byte == 0 && f->bit == 0 ? DFU_RESUME_US : 0U;

	if (elapsed < duration_us - tolerance_us - resume_us ||
	    elapsed > duration_us + tolerance_us) {
		f->active = false;
		return;
	}
	if (next == 10) {
		f->byte++;
		next = 0;
	}
	f->bit = next;
}

#endif
