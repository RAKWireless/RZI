# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(rzi_lora_usp_coexistence)

set(rac ${ZEPHYR_USP_MODULE_DIR}/smtc_rac_lib)
set(lbm ${ZEPHYR_USP_MODULE_DIR}/protocols/lbm_lib)
target_sources(app PRIVATE src/main.c ../../../src/lora/backend/lora_backend_usp.c
  ../../../src/common/radio_dispatch.c)
target_include_directories(app PRIVATE
  ../../../src/lora/backend ../../../src/usp ../../../src/lorawan
  ${rac}/smtc_rac_api ${rac}/smtc_rac ${rac}/smtc_ral/src ${rac}/smtc_ralf/src
  ${rac}/radio_planner/src ${lbm}/smtc_modem_api ${lbm}/smtc_modem_hal
)
target_compile_definitions(app PRIVATE
  CONFIG_LORA_BASICS_MODEM_TEST_MODE=1 CONFIG_RZI_LORAWAN=1 CONFIG_RZI_LORA=1
  CONFIG_RZI_LORAWAN_DISPATCHER_STACK_SIZE=2048 CONFIG_RZI_LORAWAN_DISPATCHER_PRIORITY=10
  CONFIG_RZI_LORA_USP_RX_QUEUE_SIZE=2
)
