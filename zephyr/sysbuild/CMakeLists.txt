# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0

# Propagate the same boot-mode address to both images, including upstream board variants.
function(rzi_dfu_fragment variable fragment)
  set(files "$CACHE{${variable}}")
  list(REMOVE_ITEM files "${fragment}" ${ARGN})
  if(SB_CONFIG_RZI_MCUBOOT_SERIAL_DFU)
    list(APPEND files "${fragment}")
  endif()
  sysbuild_cache_set(VAR ${variable} "${files}")
endfunction()

function(rzi_pre_cmake)
  if(NOT SB_CONFIG_RZI_MCUBOOT_SERIAL_DFU_SUPPORTED)
    return()
  endif()
  if(SB_CONFIG_RZI_MCUBOOT_SERIAL_DFU AND SB_CONFIG_BOARD_RAK4631_NRF52840_RZI)
    set_config_bool(${DEFAULT_IMAGE} CONFIG_SERIAL y)
    set_config_bool(${DEFAULT_IMAGE} CONFIG_USB_DEVICE_STACK_NEXT y)
    set_config_bool(${DEFAULT_IMAGE} CONFIG_CDC_ACM_SERIAL_INITIALIZE_AT_BOOT y)
  endif()
  set(dir "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
  set(board_dir "${dir}/../../boards/rakwireless/${SB_CONFIG_BOARD}")
  # Drop the former RAK3372-F overlay path from existing sysbuild caches.
  set(old_overlay "${dir}/../../boards/rakwireless/rak3372_f/mcuboot-dfu-retained-sram.dtsi")
  foreach(image IN ITEMS ${DEFAULT_IMAGE} mcuboot)
    rzi_dfu_fragment(${image}_EXTRA_DTC_OVERLAY_FILE "${board_dir}/dfu.overlay" "${old_overlay}")
  endforeach()
  rzi_dfu_fragment(mcuboot_EXTRA_CONF_FILE "${dir}/serial-dfu.conf")
  rzi_dfu_fragment(mcuboot_EXTRA_CONF_FILE "${board_dir}/mcuboot-dfu.conf")
endfunction()
