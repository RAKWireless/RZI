# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0

# Runs after images are added and before their cache files are written.
set(mcuboot_DTC_OVERLAY_FILE "${CMAKE_CURRENT_LIST_DIR}/mcuboot.overlay"
    CACHE INTERNAL "RAK3372-F MCUboot board overlay" FORCE)

# Keep other extra files and remove the DFU fragments when the option is disabled.
function(rak3372_f_dfu_fragment variable filename)
  set(fragment "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/${filename}")
  set(fragments "$CACHE{${variable}}")
  list(REMOVE_ITEM fragments "${fragment}")
  if(SB_CONFIG_RZI_MCUBOOT_SERIAL_DFU)
    list(APPEND fragments "${fragment}")
  endif()
  sysbuild_cache_set(VAR ${variable} "${fragments}")
endfunction()

rak3372_f_dfu_fragment(mcuboot_EXTRA_CONF_FILE mcuboot-dfu.conf)
rak3372_f_dfu_fragment(mcuboot_EXTRA_DTC_OVERLAY_FILE mcuboot-dfu.overlay)
rak3372_f_dfu_fragment(${DEFAULT_IMAGE}_EXTRA_DTC_OVERLAY_FILE mcuboot-dfu-retained-sram.dtsi)
