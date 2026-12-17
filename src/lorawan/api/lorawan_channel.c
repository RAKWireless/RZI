/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief LoRaWAN channel-plan public implementation.
 *
 * The core owns one channel mask and passes it to the backend in the join
 * configuration.
 */

#include <string.h>

#include <zephyr/sys/util.h>

#include <rzi/lorawan/lorawan.h>

#include "../backend/lorawan_backend.h"
#include "../lorawan_priv.h"

/* Both supported regions have 72 uplink channels. Unused mask bits stay clear. */
static const uint16_t all_channels[RZI_LORAWAN_CHANNEL_MASK_WORDS] = {
	0xffff, 0xffff, 0xffff, 0xffff, 0x00ff,
};

bool rzi_lorawan_region_has_fixed_plan(enum rzi_lorawan_region region)
{
	return region == RZI_LORAWAN_REGION_US_915 || region == RZI_LORAWAN_REGION_AU_915;
}

static int check_channel_mask_region(void)
{
	enum rzi_lorawan_region region;
	int rc = rzi_lorawan_get_region(&region);

	if (rc != 0) {
		return rc;
	}
	return rzi_lorawan_region_has_fixed_plan(region) ? 0 : -RZI_ERR_NOT_SUPPORTED;
}

int rzi_lorawan_get_channel_mask(uint16_t *mask, size_t words)
{
	uint16_t current[RZI_LORAWAN_CHANNEL_MASK_WORDS];
	bool set = false;
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (mask == NULL || words == 0U) {
		return -RZI_ERR_INVALID;
	}
	rc = check_channel_mask_region();
	if (rc != 0) {
		return rc;
	}
	if (words < RZI_LORAWAN_FIXED_PLAN_WORDS) {
		return -RZI_ERR_INVALID;
	}
	rc = rzi_lorawan_credentials_get_channel_mask(current, &set);
	if (rc != 0) {
		return rc;
	}
	if (!set) {
		memcpy(current, all_channels, sizeof(current));
	}
	for (size_t word = 0; word < words; ++word) {
		mask[word] = word < ARRAY_SIZE(current) ? current[word] : 0U;
	}
	return 0;
}

int rzi_lorawan_get_active_channel_mask(uint16_t *mask, size_t words)
{
	const struct rzi_lorawan_network_ops *ops = rzi_lorawan_backend.network;
	uint16_t active[RZI_LORAWAN_FIXED_PLAN_WORDS];
	int rc = rzi_lorawan_check_ready();

	if (rc != 0) {
		return rc;
	}
	if (mask == NULL || words < ARRAY_SIZE(active)) {
		return -RZI_ERR_INVALID;
	}
	if (ops == NULL || ops->get_active_channel_mask == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	rc = ops->get_active_channel_mask(active);
	if (rc == 0) {
		memcpy(mask, active, sizeof(active));
		for (size_t i = ARRAY_SIZE(active); i < words; ++i) {
			mask[i] = 0;
		}
	}
	return rc;
}

int rzi_lorawan_set_channel_mask(const uint16_t *mask, size_t words)
{
	uint16_t requested[RZI_LORAWAN_CHANNEL_MASK_WORDS] = {0};
	int rc = rzi_lorawan_check_thread();

	if (rc != 0) {
		return rc;
	}
	if (mask == NULL || words == 0U || words > RZI_LORAWAN_CHANNEL_MASK_WORDS) {
		return -RZI_ERR_INVALID;
	}
	rc = check_channel_mask_region();
	if (rc != 0) {
		return rc;
	}
	if (words < RZI_LORAWAN_FIXED_PLAN_WORDS) {
		return -RZI_ERR_INVALID;
	}
	memcpy(requested, mask, words * sizeof(mask[0]));
	if (memcmp(requested, all_channels, sizeof(requested)) == 0) {
		return rzi_lorawan_credentials_set_channel_mask(NULL);
	}
	return rzi_lorawan_credentials_set_channel_mask(requested);
}

/* Each 16-bit word holds two consecutive groups of eight channels. */
static uint16_t group_bits(unsigned int group)
{
	return 0xffU << (8U * (group % 2U));
}

int rzi_lorawan_channel_mask_from_groups(uint16_t groups,
					 uint16_t mask[RZI_LORAWAN_CHANNEL_MASK_WORDS])
{
	if (mask == NULL || (groups & ~RZI_LORAWAN_ALL_CHANNEL_GROUPS) != 0U) {
		return -RZI_ERR_INVALID;
	}
	if (groups == 0U) {
		memcpy(mask, all_channels, sizeof(all_channels));
		return 0;
	}

	memset(mask, 0, sizeof(all_channels));
	for (unsigned int block = 0; block < RZI_LORAWAN_CHANNEL_BLOCKS; ++block) {
		if ((groups & BIT(block)) != 0U) {
			mask[block / 2U] |= group_bits(block);
		}
	}
	/* Word 4 holds channels 64-71. Bit b pairs channel 64+b with block b. */
	mask[4] = (groups & BIT(RZI_LORAWAN_CHANNEL_BLOCKS)) != 0U ? 0xffU : groups;
	return 0;
}

uint16_t rzi_lorawan_channel_mask_to_groups(const uint16_t mask[RZI_LORAWAN_CHANNEL_MASK_WORDS])
{
	uint16_t full = 0U;
	uint16_t partial = 0U;

	for (unsigned int group = 0; group <= RZI_LORAWAN_CHANNEL_BLOCKS; ++group) {
		uint16_t bits = group_bits(group);
		uint16_t enabled = mask[group / 2U] & bits;

		if (enabled == bits) {
			full |= BIT(group);
		}
		if (enabled != 0U) {
			partial |= BIT(group);
		}
	}
	return full != 0U ? full : partial;
}
