# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0

zephyr_library_sources(
  common_err.c
  common_init.c
  common_version.c
  network_mode_store.c
)

if(CONFIG_RZI_LORA OR CONFIG_RZI_LORAWAN)
  zephyr_library_sources(radio_band.c)
endif()
