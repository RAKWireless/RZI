/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../../src/boot/dfu_1200_cdc.h"

static const uint8_t request[] = "RZI-DFU";
#define REQUEST_SIZE (sizeof(request) - 1)

/* Replay wire edges, checking the stop sample even if more bytes follow. */
static bool send_bytes(struct dfu_frame *frame, uint64_t start_us, const uint8_t *bytes,
		       size_t size, unsigned int baud, int skew)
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
				dfu_frame_edge(frame, now, high);
			}
		}
	}
	return dfu_frame_complete(frame, start_us + size * 10000000ULL / baud);
}

static bool matches(const uint8_t *bytes, size_t size, unsigned int baud, int skew)
{
	struct dfu_frame frame = {.high = true};

	return send_bytes(&frame, 20000, bytes, size, baud, skew);
}

static void test_cdc(void)
{
	struct dfu_cdc_frame frame = {0};
	const uint8_t query[] = "at+njs=?\r\n";
	const uint8_t old[] = "UURZI-DFU";

	for (size_t n = 1; n < REQUEST_SIZE; n++) {
		assert(!dfu_cdc_receive(&frame, 1200, request, n, 20));
		assert(dfu_cdc_receive(&frame, 1200, request + n, REQUEST_SIZE - n, 21));
		assert(!dfu_cdc_receive(&frame, 0, NULL, 0, 22));
	}
	assert(!dfu_cdc_receive(&frame, 2400, request, REQUEST_SIZE, 30));
	assert(!dfu_cdc_receive(&frame, 4800, request, REQUEST_SIZE, 40));
	assert(!dfu_cdc_receive(&frame, 115200, request, REQUEST_SIZE, 50));
	assert(!dfu_cdc_receive(&frame, 1200, query, sizeof(query) - 1, 70));
	assert(!dfu_cdc_receive(&frame, 1200, old, sizeof(old) - 1, 90));
	assert(!dfu_cdc_receive(&frame, 1200, request, 3, 110));
	assert(!dfu_cdc_receive(&frame, 1200, request + 3, REQUEST_SIZE - 3, 150));
	assert(!dfu_cdc_receive(&frame, 1200, request, 3, 170));
	assert(!dfu_cdc_receive(&frame, 0, NULL, 0, 171));
	assert(!dfu_cdc_receive(&frame, 1200, request + 3, REQUEST_SIZE - 3, 172));
	assert(dfu_cdc_receive(&frame, 1200, request, REQUEST_SIZE, 190));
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
	for (size_t i = 0; i < sizeof(speeds) / sizeof(speeds[0]); i++) {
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
	dfu_frame_edge(&frame, frame.last_edge_us + 200, false);
	assert(!dfu_frame_complete(&frame, 300000));

	test_cdc();
	puts("PASS: USB CDC rate, split transfers and session reset; DFU request, clock tolerance, "
	     "wrong baud, AT query, 1024 single-byte cases,"
	     " all one-bit corruptions, partial frames, stop bit and retry");
	return 0;
}
