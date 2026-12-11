# SPDX-FileCopyrightText: 2026 Thomas Stoll
# SPDX-License-Identifier: Apache-2.0
#
# EBCTester 3: application modules on top of ESP32 Engine
# (https://github.com/Gemelon/ESP32-Engine). See docs/ARCHITECTURE_V3.md.

cmake_minimum_required(VERSION 3.22)

set(PROJECT_VER "3.0.12")

# Update generation (ESP32 Engine, eng_ota README "Update generations"):
# raise it when a version changes the partition table or the bootloader.
# Devices then only show that version, with a link to the web flasher for a
# complete installation over USB, instead of installing it by update.
set(ENG_OTA_GENERATION 1)
set(ENG_OTA_INSTALL_URL "https://gemelon.github.io/EBCTester/")

# Which ESP32 Engine is built (see README, "Building"):
#   1. -DENG_DIR=<path> on the command line,
#   2. the environment variable ESP32_ENGINE_DIR: a local engine working copy,
#      so engine changes are picked up at once during development,
#   3. otherwise the Git submodule external/esp32-engine (the pinned version;
#      GitHub Actions always uses this one).
if(NOT ENG_DIR)
    if(DEFINED ENV{ESP32_ENGINE_DIR} AND NOT "$ENV{ESP32_ENGINE_DIR}" STREQUAL "")
        file(TO_CMAKE_PATH "$ENV{ESP32_ENGINE_DIR}" ENG_DIR)
    else()
        set(ENG_DIR "${CMAKE_CURRENT_LIST_DIR}/external/esp32-engine")
    endif()
endif()
message(STATUS "ESP32 Engine: ${ENG_DIR}")
if(NOT EXISTS "${ENG_DIR}/components/eng_core/CMakeLists.txt")
    message(FATAL_ERROR
        "ESP32 Engine not found at '${ENG_DIR}'. Run:\n"
        "  git submodule update --init --recursive\n"
        "or set -DENG_DIR=<path to esp32-engine>.")
endif()
set(EXTRA_COMPONENT_DIRS "${ENG_DIR}/components")

# Board: chip, flash, PSRAM, partition table and the pins of SD card, status
# LED and RTC come from esp32-engine/boards/<BOARD>/. sdkconfig.defaults of
# this project comes second and overrides it.
set(BOARD "ebctester" CACHE STRING "Board folder in esp32-engine/boards")
set(SDKCONFIG_DEFAULTS "${ENG_DIR}/boards/${BOARD}/sdkconfig.defaults;sdkconfig.defaults")

# Build number: a local build with changes gets the next PATCH version, which
# is written to PROJECT_VER above once the build succeeded (see
# esp32-engine/tools/auto_version.cmake). GitHub Actions never counts.
include("${ENG_DIR}/tools/auto_version.cmake")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# Build only the components that main requires (directly or indirectly), so
# leftovers of other components in the tree are ignored.
idf_build_set_property(MINIMAL_BUILD ON)
project(EBCTester)
eng_auto_version_finish()
