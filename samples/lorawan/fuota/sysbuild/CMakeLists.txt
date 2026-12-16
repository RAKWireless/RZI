# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

# Kconfig.sysbuild is passed to CMake targets and needs forward slashes on Windows.
file(TO_CMAKE_PATH "${APP_DIR}" APP_DIR)
find_package(Sysbuild REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(sysbuild LANGUAGES NONE)
