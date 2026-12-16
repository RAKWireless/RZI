/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Private RF band selection shared by raw LoRa, FSK and LoRaWAN.
 */
#ifndef RZI_RADIO_BAND_H
#define RZI_RADIO_BAND_H

#include <stdint.h>
#include <zephyr/devicetree.h>
#include <rzi/err.h>

#define RZI_HAS_BAND_STRAP DT_NODE_HAS_PROP(DT_PATH(zephyr_user), rzi_high_band_gpios)

enum rzi_radio_band {
	RZI_BAND_UNKNOWN,
	RZI_BAND_UNRESTRICTED,
	RZI_BAND_LOW,
	RZI_BAND_HIGH,
};

#if RZI_HAS_BAND_STRAP
enum rzi_radio_band rzi_radio_band_get(void);
#else
static inline enum rzi_radio_band rzi_radio_band_get(void)
{
	return RZI_BAND_UNRESTRICTED;
}
#endif

static inline int rzi_radio_check_band(enum rzi_radio_band required)
{
	enum rzi_radio_band band = rzi_radio_band_get();

	if (band == RZI_BAND_UNKNOWN) {
		return -RZI_ERR_NOT_READY;
	}
	if (band == RZI_BAND_UNRESTRICTED) {
		return 0;
	}
	return band == required ? 0 : -RZI_ERR_INVALID;
}

static inline int rzi_radio_check_frequency(uint32_t frequency_hz)
{
	/* RUI3 assigns the 600 MHz boundary to the low-band module. */
	if (RZI_HAS_BAND_STRAP && (frequency_hz < 150000000U || frequency_hz > 960000000U)) {
		return -RZI_ERR_INVALID;
	}
	return rzi_radio_check_band(frequency_hz <= 600000000U ? RZI_BAND_LOW : RZI_BAND_HIGH);
}

#endif /* RZI_RADIO_BAND_H */
