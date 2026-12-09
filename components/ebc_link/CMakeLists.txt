# SPDX-FileCopyrightText: 2026 Thomas Stoll
# SPDX-License-Identifier: Apache-2.0
#
# Library: UART link to the EBC tester and the optional PC dongle bridge.
# Pins and baud rates in menuconfig -> EBCTester: UARTs.

idf_component_register(
    SRCS "ebc_link.c" "ebc_model.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES eng_core esp_driver_uart esp_driver_gpio esp_timer
)

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/Kconfig")
