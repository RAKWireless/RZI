# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(rzi_lorawan_fuota_diff)

# Keep signed test vectors in text form and reconstruct the exact bytes at configure time.
foreach(name old.signed new.signed firmware)
  set(input "${CMAKE_CURRENT_SOURCE_DIR}/data/${name}.hex")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}")
  execute_process(
    COMMAND "${Python3_EXECUTABLE}" -c
      "import pathlib, sys; src, dst = map(pathlib.Path, sys.argv[1:]); dst.write_bytes(bytes.fromhex(src.read_text()))"
      "${input}" "${CMAKE_CURRENT_BINARY_DIR}/${name}.bin"
    COMMAND_ERROR_IS_FATAL ANY)
endforeach()

target_include_directories(app PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../../src/lorawan
  ${CMAKE_CURRENT_SOURCE_DIR}/../../../src/lorawan/services/fuota)
target_compile_definitions(app PRIVATE
  "RZI_FUOTA_DIFF_OLD=\"${CMAKE_CURRENT_BINARY_DIR}/old.signed.bin\""
  "RZI_FUOTA_DIFF_NEW=\"${CMAKE_CURRENT_BINARY_DIR}/new.signed.bin\""
  "RZI_FUOTA_DIFF_PKG=\"${CMAKE_CURRENT_BINARY_DIR}/firmware.bin\""
)
target_sources(app PRIVATE src/main.c)
