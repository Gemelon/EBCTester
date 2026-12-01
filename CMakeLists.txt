# SPDX-FileCopyrightText: 2026 Thomas Stoll
# SPDX-License-Identifier: Apache-2.0
#
# EBCTester 3: application modules on top of ESP32 Engine
# (https://github.com/Gemelon/ESP32-Engine). See docs/ARCHITECTURE_V3.md.

cmake_minimum_required(VERSION 3.22)

set(PROJECT_VER "3.0.0")

# The engine is a Git submodule (see README, "Building").
set(ENG_DIR "${CMAKE_CURRENT_LIST_DIR}/external/esp32-engine" CACHE PATH "Path to esp32-engine")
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

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# Build only the components that main requires (directly or indirectly), so
# leftovers of other components in the tree are ignored.
idf_build_set_property(MINIMAL_BUILD ON)
project(EBCTester)
