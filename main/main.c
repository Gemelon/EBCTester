/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * EBCTester 3: everything is an engine module. The modules are selected in
 * main/CMakeLists.txt; see docs/ARCHITECTURE_V3.md.
 */

#include "eng_core.h"
#include "esp_err.h"

void app_main(void)
{
    /* Starts every module in dependency order. */
    ESP_ERROR_CHECK(eng_start());
}
