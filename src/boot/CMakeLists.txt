# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0

zephyr_library_sources(boot.c)
zephyr_library_sources_ifdef(CONFIG_RZI_AT boot_version.c)
