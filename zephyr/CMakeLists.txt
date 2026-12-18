# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0

zephyr_sources_ifdef(CONFIG_RZI_MCUBOOT_RESET_CAUSE
  ${ZEPHYR_CURRENT_MODULE_DIR}/src/boot/mcuboot_reset_cause.c
)


if(CONFIG_RZI_MCUBOOT_FUOTA_RESULT)
  zephyr_include_directories(${ZEPHYR_CURRENT_MODULE_DIR}/include)
  zephyr_sources(${ZEPHYR_CURRENT_MODULE_DIR}/src/boot/fuota_handoff.c)
endif()

if(CONFIG_RZI AND CONFIG_RZI_MCUBOOT)
  if(NOT SYSBUILD)
    message(FATAL_ERROR
      "CONFIG_RZI_MCUBOOT requires sysbuild. "
      "Use west build -b <rzi-board> --sysbuild <app>.")
  elseif(NOT CONFIG_BOOTLOADER_MCUBOOT)
    message(FATAL_ERROR
      "CONFIG_RZI_MCUBOOT requires MCUboot. Set SB_CONFIG_BOOTLOADER_MCUBOOT=y "
      "in the application's sysbuild.conf.")
  endif()
endif()

if(CONFIG_RZI_USP AND (CONFIG_LORA OR CONFIG_LORAWAN))
  message(FATAL_ERROR
    "CONFIG_RZI_USP cannot share the radio with "
    "CONFIG_LORA or CONFIG_LORAWAN. Keep both off in prj.conf.")
endif()

if(CONFIG_RZI)
  zephyr_library()

  zephyr_include_directories(${ZEPHYR_CURRENT_MODULE_DIR}/include)

  set(rzi_version_script ${ZEPHYR_CURRENT_MODULE_DIR}/tools/builds/rzi_version.py)
  set(rzi_version_header ${ZEPHYR_BINARY_DIR}/include/generated/rzi/version_generated.h)
  add_custom_command(
    OUTPUT ${rzi_version_header}
    COMMAND ${PYTHON_EXECUTABLE} ${rzi_version_script} --header ${rzi_version_header}
    DEPENDS ${rzi_version_script} ${ZEPHYR_CURRENT_MODULE_DIR}/CHANGELOG.md
    VERBATIM
  )
  add_custom_target(rzi_version_h DEPENDS ${rzi_version_header})
  add_dependencies(zephyr_generated_headers rzi_version_h)

  add_subdirectory(
    ${ZEPHYR_CURRENT_MODULE_DIR}/src/common
    ${CMAKE_CURRENT_BINARY_DIR}/rzi-common
  )

  if(CONFIG_RZI_STORAGE)
    add_subdirectory(
      ${ZEPHYR_CURRENT_MODULE_DIR}/src/storage
      ${CMAKE_CURRENT_BINARY_DIR}/rzi-storage
    )
  endif()

  if(CONFIG_RZI_USP)
    add_subdirectory(
      ${ZEPHYR_CURRENT_MODULE_DIR}/src/usp
      ${CMAKE_CURRENT_BINARY_DIR}/rzi-usp
    )
  endif()

  if(CONFIG_RZI_LORAWAN)
    add_subdirectory(
      ${ZEPHYR_CURRENT_MODULE_DIR}/src/lorawan
      ${CMAKE_CURRENT_BINARY_DIR}/rzi-lorawan
    )
  endif()

  if(CONFIG_RZI_LORA)
    add_subdirectory(
      ${ZEPHYR_CURRENT_MODULE_DIR}/src/lora
      ${CMAKE_CURRENT_BINARY_DIR}/rzi-lora
    )
  endif()

  if(CONFIG_RZI_AT)
    add_subdirectory(
      ${ZEPHYR_CURRENT_MODULE_DIR}/src/at
      ${CMAKE_CURRENT_BINARY_DIR}/rzi-at
    )
  endif()

  if(CONFIG_RZI_LLEXT_EXPORTS)
    add_subdirectory(
      ${ZEPHYR_CURRENT_MODULE_DIR}/src/llext_exports
      ${CMAKE_CURRENT_BINARY_DIR}/rzi-llext_exports
    )
  endif()

  if(CONFIG_RZI_POWER)
    add_subdirectory(
      ${ZEPHYR_CURRENT_MODULE_DIR}/src/power
      ${CMAKE_CURRENT_BINARY_DIR}/rzi-power
    )
  endif()

  add_subdirectory(
    ${ZEPHYR_CURRENT_MODULE_DIR}/src/boot
    ${CMAKE_CURRENT_BINARY_DIR}/rzi-boot
  )
endif()
