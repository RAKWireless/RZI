# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(rzi_usp_platform)

# This test compiles the LoRaWAN core directly without its module CMakeLists.
zephyr_linker_sources(SECTIONS ../../../src/lorawan/lorawan_services.ld)
zephyr_iterable_section(NAME rzi_lorawan_service KVMA RAM_REGION GROUP RODATA_REGION)

set(rac ${ZEPHYR_USP_MODULE_DIR}/smtc_rac_lib)
target_sources(app PRIVATE
  src/main.c
  src/modem_stubs.c
  ../../../src/common/common_init.c
  ../../../src/common/radio_dispatch.c
  ../../../src/lora/lora.c
  ../../../src/lora/backend/lora_backend_usp.c
  ../../../src/usp/usp_platform.c
  ../../../src/lorawan/lorawan.c
  ../../../src/lorawan/lorawan_callbacks.c
  ../../../src/lorawan/lorawan_settings.c
  ../../../src/lorawan/api/lorawan_certification.c
  ../../../src/lorawan/api/lorawan_channel.c
  ../../../src/lorawan/api/lorawan_multicast.c
  ../../../src/lorawan/api/lorawan_config.c
  ../../../src/lorawan/api/lorawan_network.c
  ../../../src/lorawan/api/lorawan_session.c
  ../../../src/lorawan/api/lorawan_class_b.c
  ../../../src/lorawan/api/lorawan_credentials.c
  ../../../src/lorawan/api/lorawan_mac_commands.c
  ../../../src/lorawan/backend/usp/lorawan_backend_usp.c
  ../../../src/lorawan/backend/usp/lorawan_backend_usp_event.c
  ../../../src/lorawan/backend/usp/lorawan_backend_usp_radio.c
  ../../../src/lorawan/backend/usp/lorawan_backend_usp_session.c
  ../../../src/lorawan/backend/usp/lorawan_backend_usp_multicast.c
  ../../../src/lorawan/backend/usp/lorawan_backend_usp_class.c
  ../../../src/lorawan/backend/usp/lorawan_backend_usp_mac.c
)
target_include_directories(app PRIVATE
  ${ZEPHYR_USP_MODULE_DIR}/protocols/lbm_lib
  ${ZEPHYR_USP_MODULE_DIR}/protocols/lbm_lib/smtc_modem_api
  ${ZEPHYR_USP_MODULE_DIR}/protocols/lbm_lib/smtc_modem_hal
  ${ZEPHYR_USP_MODULE_DIR}/protocols/lbm_lib/smtc_modem_core/smtc_modem_crypto/smtc_secure_element
  ${rac}/smtc_rac_api ${rac}/smtc_rac ${rac}/smtc_ral/src ${rac}/smtc_ralf/src
  ${rac}/radio_planner/src
  stubs
  ../../../include
  ../../../src/usp
  ../../../src/lorawan
)
target_compile_definitions(app PRIVATE
  CONFIG_LORA_BASICS_MODEM_MULTICAST=1 CONFIG_LORA_BASICS_MODEM_CLASS_C=1
  CONFIG_RZI_LORA_USP_RX_QUEUE_SIZE=2
  CONFIG_USP_THREADS_MUTEXES=1 CONFIG_USP_LOG_LEVEL=0 CONFIG_LORA_BASICS_MODEM_CLASS_B=1
  CONFIG_RZI_LORA=1 CONFIG_RZI_LORA_BACKEND_USP=1 CONFIG_RZI_LORAWAN=1 CONFIG_RZI_USP=1 CONFIG_RZI_LORAWAN_BACKEND_USP=1
  CONFIG_RZI_LORAWAN_EVENT_QUEUE_SIZE=8
  CONFIG_RZI_LORAWAN_MAX_CALLBACKS=2
  CONFIG_RZI_LORAWAN_DISPATCHER_STACK_SIZE=2048 CONFIG_RZI_LORAWAN_DISPATCHER_PRIORITY=10
)
if(NOT TEST_NO_CERTIFICATION)
  target_compile_definitions(app PRIVATE CONFIG_LORA_BASICS_MODEM_CERTIFICATION=1)
  target_sources(app PRIVATE ../../../src/lorawan/backend/usp/lorawan_backend_usp_certification.c)
endif()
if(TEST_SCRATCH_SWAP)
  target_compile_definitions(app PRIVATE
    CONFIG_MCUBOOT_IMG_MANAGER=1 CONFIG_MCUBOOT_BOOTLOADER_MODE_SWAP_SCRATCH=1
  )
endif()
if(TEST_DEFER_SERVICES)
  target_compile_definitions(app PRIVATE TEST_DEFER_SERVICES=1)
endif()
if(TEST_P2P_FIRST)
  target_compile_definitions(app PRIVATE TEST_P2P_FIRST=1)
endif()
