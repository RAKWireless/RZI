# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(rzi_at_framework)
target_sources(app PRIVATE src/main.c)
zephyr_link_libraries(-Wl,--wrap=rzi_at_registry_process_extensions)
zephyr_link_libraries(-Wl,--wrap=rzi_boot_version_get)
if(CONFIG_RZI_AT_UID)
  zephyr_link_libraries(-Wl,--wrap=z_impl_hwinfo_get_device_id)
endif()
