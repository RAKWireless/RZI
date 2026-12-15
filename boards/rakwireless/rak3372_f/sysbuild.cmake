# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0

# Load flash geometry before the application's sysbuild/mcuboot.conf so
# explicit product settings take precedence.
if(TARGET mcuboot)
  set(board_mcuboot_conf "${CMAKE_CURRENT_LIST_DIR}/mcuboot.conf")
  if(NOT board_mcuboot_conf IN_LIST mcuboot_EXTRA_CONF_FILE)
    list(PREPEND mcuboot_EXTRA_CONF_FILE "${board_mcuboot_conf}")
    set(mcuboot_EXTRA_CONF_FILE "${mcuboot_EXTRA_CONF_FILE}" CACHE INTERNAL
        "RAK3372-F MCUboot flash geometry and application settings")
  endif()
endif()
