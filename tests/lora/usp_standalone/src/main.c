/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Exercise USP raw LoRa initialization without the RZI LoRaWAN service.
 */
#include <rzi/init.h>
#include <rzi/lora/lora.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

BUILD_ASSERT(IS_ENABLED(CONFIG_RZI_LORA_BACKEND_USP));
BUILD_ASSERT(!IS_ENABLED(CONFIG_RZI_LORAWAN));

int main(void)
{
	int rc = rzi_init();

	if (rc != 0) {
		printk("rzi_init: %d\n", rc);
		return rc;
	}
	rc = rzi_lora_set_modulation(RZI_LORA_MOD_LORA);
	printk("rzi_lora_set_modulation: %d\n", rc);
	return rc;
}
