/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../../src/boot/dfu_1200_cdc.h"
#include "../../../src/boot/dfu_1200_frame.h"

static const uint8_t request[] = "RZI-DFU";
#define REQUEST_SIZE      (sizeof(request) - 1)
#define ARRAY_SIZE(array) (sizeof(array) / sizeof((array)[0]))

/* Replay wire edges, checking the stop sample even if more bytes follow. */
static bool replay(struct dfu_frame *frame, uint64_t start_us, const uint8_t *bytes, size_t size,
		   unsigned int baud, int skew, bool wake, unsigned int delay_us)
{
	for (size_t i = 0; i < size; i++) {
		for (unsigned int bit = 0; bit < 10; bit++) {
			bool high = bit == 9 || (bit > 0 && (bytes[i] & (1U << (bit - 1))));
			unsigned int pos = i * 10 + bit;
			uint64_t now = start_us + (pos * 1000000ULL + baud / 2) / baud;

			if (pos & 1U) {
				now += skew;
			}
			if (dfu_frame_complete(frame, now)) {
				return true;
			}
			if (frame->high != high) {
				dfu_frame_edge(frame, now + (pos == 0 ? delay_us : 0), high,
					       pos == 0 && wake);
			}
		}
	}
	return dfu_frame_complete(frame, start_us + size * 10000000ULL / baud);
}

static bool send_bytes(struct dfu_frame *frame, uint64_t start_us, const uint8_t *bytes,
		       size_t size, unsigned int baud, int skew)
{
	return replay(frame, start_us, bytes, size, baud, skew, false, 0);
}

static bool matches(const uint8_t *bytes, size_t size, unsigned int baud, int skew)
{
	struct dfu_frame frame = {.high = true};

	return send_bytes(&frame, 20000, bytes, size, baud, skew);
}

static void test_stop_wakeup(void)
{
	struct dfu_frame frame = {.high = true};
	const uint8_t bad[] = "RZI-DFX";
	const uint8_t lower[] = "rzi-dfu";

	/* A delayed first edge is valid only when RX woke the MCU. */
	assert(replay(&frame, 20000, request, REQUEST_SIZE, 1200, 0, true, 195));
	frame.active = false; /* The stop timer consumes the completed request. */
	assert(!replay(&frame, 120000, request, REQUEST_SIZE, 1200, 0, false, 195));
#if defined(CONFIG_BOARD_RAK3172_STM32WLE5XX_RZI)
	assert(replay(&frame, 220000, request, REQUEST_SIZE, 1200, 0, true, 426));
	frame.active = false;
#else
	assert(!replay(&frame, 220000, request, REQUEST_SIZE, 1200, 0, true, 426));
#endif
	assert(!replay(&frame, 320000, bad, REQUEST_SIZE, 1200, 0, true, 195));
	assert(!replay(&frame, 420000, lower, REQUEST_SIZE, 1200, 0, true, 195));
	assert(!replay(&frame, 520000, request, 4, 1200, 0, true, 195));
	assert(replay(&frame, 620000, request, REQUEST_SIZE, 1200, 0, true, 195));

	/* The next run is one bit high and gets no extra tolerance. */
	dfu_frame_edge(&frame, 720000, false, true);
	dfu_frame_edge(&frame, 721472, true, false);
	assert(frame.active);
	dfu_frame_edge(&frame, 722110, false, false);
	assert(!frame.active);

	/* The first low run is 1667 us with 106 us of normal tolerance. */
	frame = (struct dfu_frame){.high = true};
	assert(replay(&frame, 820000, request, REQUEST_SIZE, 1200, 0, true, DFU_RESUME_US + 106));
	frame.active = false;
	assert(!replay(&frame, 920000, request, REQUEST_SIZE, 1200, 0, true, DFU_RESUME_US + 107));
	assert(!replay(&frame, 1020000, request, REQUEST_SIZE, 1200, 0, false, 107));
}

static void test_cdc(void)
{
	assert(dfu_cdc_enter(115200, 1200));
	assert(dfu_cdc_enter(2400, 1200));
	assert(!dfu_cdc_enter(1200, 1200));
	assert(!dfu_cdc_enter(1200, 115200));
	assert(!dfu_cdc_enter(4800, 2400));
}

int main(void)
{
	const unsigned int speeds[] = {1200, 2400, 4800, 115200};
	const uint8_t query[] = "at+njs=?\r\n";
	const uint8_t old_request[] = "UURZI-DFU";
	uint8_t damaged[REQUEST_SIZE];

	for (unsigned int baud = 1188; baud <= 1212; baud += 12) {
		for (int skew = -20; skew <= 20; skew += 20) {
			assert(matches(request, REQUEST_SIZE, baud, skew));
		}
	}
	for (size_t i = 0; i < ARRAY_SIZE(speeds); i++) {
		assert(matches(request, REQUEST_SIZE, speeds[i], 0) == (speeds[i] == 1200));
		assert(!matches(query, sizeof(query) - 1, speeds[i], 0));
		assert(!matches(old_request, sizeof(old_request) - 1, speeds[i], 0));
		for (unsigned int b = 0; b <= 255; b++) {
			uint8_t byte = b;

			assert(!matches(&byte, 1, speeds[i], 0));
		}
	}
	for (size_t i = 0; i < REQUEST_SIZE; i++) {
		assert(!matches(request, i, 1200, 0));
		for (unsigned int bit = 0; bit < 8; bit++) {
			memcpy(damaged, request, REQUEST_SIZE);
			damaged[i] ^= 1U << bit;
			assert(!matches(damaged, REQUEST_SIZE, 1200, 0));
		}
	}

	struct dfu_frame frame = {.high = true};

	assert(!send_bytes(&frame, 20000, request, 4, 1200, 0));
	assert(!send_bytes(&frame, 90000, request + 4, REQUEST_SIZE - 4, 1200, 0));
	assert(send_bytes(&frame, 200000, request, REQUEST_SIZE, 1200, 0));
	assert(!dfu_frame_complete(&frame, frame.last_edge_us + DFU_STOP_HALF_US - 1));
	dfu_frame_edge(&frame, frame.last_edge_us + 200, false, false);
	assert(!dfu_frame_complete(&frame, 300000));

	test_stop_wakeup();
	test_cdc();
	puts("PASS: USB CDC transition to 1200; DFU request, STOP wake timing, clock tolerance, "
	     "wrong baud, AT query, 1024 single-byte cases,"
	     " all one-bit corruptions, partial frames, stop bit and retry");
	return 0;
}
