# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0

# Remove stale fragments when serial recovery is disabled or an overlay is retired.
function(rzi_dfu_fragment variable fragment)
  set(files "$CACHE{${variable}}")
  # The former RAK3372-F board hook cached absolute paths without ../ components.
  get_filename_component(absolute_fragment "${fragment}" ABSOLUTE)
  list(REMOVE_ITEM files "${fragment}" "${absolute_fragment}")
  if(SB_CONFIG_RZI_MCUBOOT_SERIAL_DFU AND EXISTS "${fragment}")
    list(APPEND files "${fragment}")
  endif()
  sysbuild_cache_set(VAR ${variable} "${files}")
endfunction()

function(rzi_pre_cmake)
  if(NOT SB_CONFIG_RZI_MCUBOOT_SERIAL_DFU_SUPPORTED)
    return()
  endif()
  set(dir "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
  set(board_dir "${dir}/../../boards/rakwireless/${SB_CONFIG_BOARD}")
  foreach(image IN ITEMS ${DEFAULT_IMAGE} mcuboot)
    rzi_dfu_fragment(${image}_EXTRA_DTC_OVERLAY_FILE "${board_dir}/dfu.overlay")
  endforeach()
  if(EXISTS "${board_dir}/mcuboot-dfu.overlay")
    rzi_dfu_fragment(mcuboot_EXTRA_DTC_OVERLAY_FILE "${board_dir}/mcuboot-dfu.overlay")
  endif()
  rzi_dfu_fragment(mcuboot_EXTRA_CONF_FILE "${dir}/serial-dfu.conf")
  rzi_dfu_fragment(mcuboot_EXTRA_CONF_FILE "${board_dir}/mcuboot-dfu.conf")
endfunction()
