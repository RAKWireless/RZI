# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0

config RZI_MCUBOOT
	bool "RZI MCUboot device boot"
	imply BOOTLOADER_MCUBOOT
	help
	  Set SB_CONFIG_BOOTLOADER_MCUBOOT=y and SB_CONFIG_MERGED_HEX_FILES=y
	  in the application's sysbuild.conf and build with --sysbuild.
	  Flash the merged image for initial installation. The RZI board
	  or variant defines the partition table. Enable CONFIG_IMG_MANAGER in the
	  application when FUOTA should install a reconstructed image.

config RZI_MCUBOOT_DEFER_CONFIRM
	bool "Let the application confirm the trial image"
	depends on RZI_MCUBOOT
	help
	  Skip confirmation in rzi_init() when the application must run
	  additional checks before confirming a trial image. The application
	  must confirm it explicitly to prevent rollback on the next boot.

config RZI_MCUBOOT_DUAL_SLOT
	bool "MCUboot secondary slot (image-1)"
	depends on RZI_MCUBOOT
	default y if BOARD_RAK3372_F
	help
	  The product board has slot1_partition. LoRaWAN FUOTA writes a
	  signed image there. rak3372_f keeps that slot on the
	  on-module MX25L400. Single-slot boards such as rak3172/stm32wle5xx/rzi
	  (256 KiB internal, no external NOR) leave this off.

config RZI_BOOT_RESET_CAUSE
	def_bool $(dt_nodelabel_enabled,rzi_reset_cause)
	select RETAINED_MEM
	select RETENTION
