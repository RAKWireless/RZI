/* SPDX-License-Identifier: Apache-2.0 */
#include <zephyr/storage/flash_map.h>
int test_flash_erase(const struct flash_area *area, off_t off, size_t size);
int test_flash_write(const struct flash_area *area, off_t off, const void *data, size_t size);
#define flash_area_erase test_flash_erase
#define flash_area_write test_flash_write
