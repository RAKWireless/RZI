# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0

# Runs after images are added and before their cache files are written.
set(mcuboot_DTC_OVERLAY_FILE "${CMAKE_CURRENT_LIST_DIR}/mcuboot.overlay"
    CACHE INTERNAL "RAK3372-F MCUboot board overlay" FORCE)

# Keep extra files from other features and remove disabled fragments.
function(rak3372_f_fragment variable filename enabled)
  set(fragment "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/${filename}")
  set(fragments "$CACHE{${variable}}")
  list(REMOVE_ITEM fragments "${fragment}")
  if(enabled)
    list(APPEND fragments "${fragment}")
  endif()
  sysbuild_cache_set(VAR ${variable} "${fragments}")
endfunction()

rak3372_f_fragment(mcuboot_EXTRA_CONF_FILE mcuboot-dfu.conf "${SB_CONFIG_RZI_MCUBOOT_SERIAL_DFU}")
rak3372_f_fragment(mcuboot_EXTRA_DTC_OVERLAY_FILE mcuboot-dfu.overlay "${SB_CONFIG_RZI_MCUBOOT_SERIAL_DFU}")

set(retained_sram OFF)
if(SB_CONFIG_RZI_MCUBOOT_SERIAL_DFU OR SB_CONFIG_RZI_FUOTA_BOOT_RESULT)
  set(retained_sram ON)
endif()
foreach(image mcuboot ${DEFAULT_IMAGE})
  rak3372_f_fragment(${image}_EXTRA_DTC_OVERLAY_FILE mcuboot-dfu-retained-sram.dtsi "${retained_sram}")
  rak3372_f_fragment(${image}_EXTRA_CONF_FILE fuota-boot-result.conf "${SB_CONFIG_RZI_FUOTA_BOOT_RESULT}")
endforeach()
