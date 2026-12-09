/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * Settings of the module "tester" (defined in C: the ENG_SETTING_* macros use
 * designated initializers that C++ does not accept partially).
 */

#pragma once

#include <stddef.h>

#include "ebc_link.h"
#include "eng_pins.h"
#include "eng_setting_types.h"

#ifdef __cplusplus
extern "C" {
#endif

extern const eng_setting_def_t ebct_tester_settings[];
extern const size_t ebct_tester_settings_count;

/** UART pins and baud rates from the settings. */
void ebct_tester_uarts(ebc_link_uart_t *tester, ebc_link_uart_t *dongle);
/** GPIOs of the tester module for the maker-mode check. */
void ebct_tester_pins(eng_pins_t *pins);

#ifdef __cplusplus
}
#endif
