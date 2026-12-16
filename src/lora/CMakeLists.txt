# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0

zephyr_library_sources(lora.c)

zephyr_library_sources_ifdef(
  CONFIG_RZI_LORA_BACKEND_TEST
  backend/lora_backend_test.c
)
zephyr_library_sources_ifdef(
  CONFIG_RZI_LORA_BACKEND_USP
  backend/lora_backend_usp.c
)
