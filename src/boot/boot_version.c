/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Read MCUboot's own version independently of the running application.
 */

#include <zephyr/bindesc.h>
#include <zephyr/devicetree.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include "boot_version.h"

const char *rzi_boot_version_parse(const uint8_t *data, size_t size)
{
	size_t offset = sizeof(BINDESC_MAGIC);

	if (size < offset || sys_get_le64(data) != BINDESC_MAGIC) {
		return NULL;
	}

	/* Bound every access, including the string terminator, to the boot partition. */
	while (offset + BINDESC_ENTRY_HEADER_SIZE <= size) {
		uint16_t tag = sys_get_le16(data + offset);
		uint16_t len = sys_get_le16(data + offset + sizeof(uint16_t));

		offset += BINDESC_ENTRY_HEADER_SIZE;
		if (tag == BINDESC_TAG_DESCRIPTORS_END || len > size - offset) {
			return NULL;
		}
		if (tag == BINDESC_TAG(STR, BINDESC_ID_APP_VERSION_STRING)) {
			if (len < 2 || len > 33 || data[offset + len - 1] != '\0') {
				return NULL;
			}
			for (size_t i = 0; i < len - 1; ++i) {
				if (data[offset + i] < '!' || data[offset + i] > '~') {
					return NULL;
				}
			}
			return (const char *)&data[offset];
		}
		offset += ROUND_UP(len, BINDESC_ALIGNMENT);
	}
	return NULL;
}

const char *rzi_boot_version_get(void)
{
#if defined(CONFIG_RZI_MCUBOOT) && defined(CONFIG_CPU_CORTEX_M) &&                                 \
	DT_NODE_HAS_COMPAT(DT_NODELABEL(boot_partition), zephyr_mapped_partition)
	/* Zephyr places descriptors after the 16 core vectors and the external IRQs. */
	const size_t offset = (16U + CONFIG_NUM_IRQS) * sizeof(uint32_t);
	const size_t size = DT_REG_SIZE(DT_NODELABEL(boot_partition));
	const uintptr_t base = DT_PARTITION_ADDR(DT_NODELABEL(boot_partition));

	if (offset < size) {
		return rzi_boot_version_parse((const uint8_t *)(base + offset), size - offset);
	}
#endif
	return NULL;
}
