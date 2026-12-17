# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(rzi_lorawan_settings)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../../src/lorawan)
target_compile_definitions(app PRIVATE TEST_CSMA=1)
target_sources(app PRIVATE src/main.c ../service/src/fake_backend.c)
zephyr_link_libraries(-Wl,--wrap=rzi_storage_write -Wl,--wrap=rzi_storage_read
  -Wl,--wrap=rzi_storage_delete)
