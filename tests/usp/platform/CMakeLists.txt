# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(rzi_usp_platform)

target_sources(app PRIVATE
  src/main.c
  src/modem_stubs.c
  ../../../src/usp/usp_platform.c
  ../../../src/lorawan/api/lorawan_mac_commands.c
  ../../../src/lorawan/backend/usp/lorawan_backend_usp.c
  ../../../src/lorawan/backend/usp/lorawan_backend_usp_class_b.c
  ../../../src/lorawan/backend/usp/lorawan_backend_usp_mac.c
)
target_include_directories(app PRIVATE
  ${ZEPHYR_USP_MODULE_DIR}/protocols/lbm_lib/smtc_modem_api
  ${ZEPHYR_USP_MODULE_DIR}/protocols/lbm_lib/smtc_modem_hal
  ${ZEPHYR_USP_MODULE_DIR}/protocols/lbm_lib/smtc_modem_core/smtc_modem_crypto/smtc_secure_element
  stubs
  ../../../src/usp
  ../../../src/lorawan
)
target_compile_definitions(app PRIVATE
  CONFIG_USP_THREADS_MUTEXES=1 CONFIG_USP_LOG_LEVEL=0 CONFIG_LORA_BASICS_MODEM_CLASS_B=1
  CONFIG_RZI_LORAWAN_INIT_TIMEOUT_MS=100
)
