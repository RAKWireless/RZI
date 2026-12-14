# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0

zephyr_linker_sources(SECTIONS lorawan_services.ld)
zephyr_iterable_section(NAME rzi_lorawan_service KVMA RAM_REGION GROUP RODATA_REGION)

zephyr_library_sources(
  lorawan.c
  lorawan_callbacks.c
  lorawan_settings.c
  api/lorawan_config.c
  api/lorawan_network.c
  api/lorawan_channel.c
  api/lorawan_class_b.c
  api/lorawan_session.c
  api/lorawan_credentials.c
  api/lorawan_mac_commands.c
  api/lorawan_multicast.c
  api/lorawan_certification.c
)

zephyr_library_sources_ifdef(
  CONFIG_RZI_LORAWAN_BACKEND_USP
  backend/usp/lorawan_backend_usp.c
  backend/usp/lorawan_backend_usp_event.c
  backend/usp/lorawan_backend_usp_network.c
  backend/usp/lorawan_backend_usp_class.c
  backend/usp/lorawan_backend_usp_mac.c
  backend/usp/lorawan_backend_usp_multicast.c
  backend/usp/lorawan_backend_usp_session.c
)
if(CONFIG_RZI_LORAWAN_BACKEND_USP)
  zephyr_library_sources_ifdef(
    CONFIG_LORA_BASICS_MODEM_CERTIFICATION
    backend/usp/lorawan_backend_usp_certification.c
  )
  zephyr_library_sources_ifdef(
    CONFIG_RZI_LORAWAN_FUOTA
    backend/usp/lorawan_backend_usp_fuota.c
  )
  include(${CMAKE_CURRENT_LIST_DIR}/backend/usp/lbm_checks.cmake)
endif()
zephyr_library_sources_ifdef(CONFIG_RZI_LORAWAN_FUOTA
  services/fuota/lorawan_fuota.c)
