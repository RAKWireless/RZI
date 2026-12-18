# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(rzi_at_uart)
target_sources(app PRIVATE src/main.c)

if(CONFIG_RZI_LORAWAN_BACKEND_TEST)
  target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../../src/lorawan)
  target_sources(app PRIVATE ../../lorawan/service/src/fake_backend.c)
endif()

if(CONFIG_RZI_AT_COMMAND_LORA)
  zephyr_link_libraries(-Wl,--wrap=rzi_lora_set_modulation)
endif()
