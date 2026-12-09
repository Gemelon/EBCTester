# SPDX-FileCopyrightText: 2026 Thomas Stoll
# SPDX-License-Identifier: Apache-2.0
#
# Engine modules "tester" (EBC link, test recorder, plans, internal
# resistance) and "tester_web" (pages Battery, Manual, Automatic, Internal
# resistance, Bridge log and the tester settings).

idf_component_register(
    SRCS "tester_settings.c" "test_control.cpp" "test_control_web.cpp" "battery_deletion.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES eng_core eng_web eng_i18n ebc_link ebct_state test_store resistance_test battery_database
                  esp_http_server espressif__cjson esp_timer sqlite3
    EMBED_FILES "web/battery.html" "web/battery.js" "web/manual.html" "web/manual.js"
                "web/auto.html" "web/auto.js" "web/resistance.html" "web/resistance.js"
                "web/tester.html" "web/tester.js" "web/bridge.html" "web/bridge.js"
                "web/header.html" "web/header.js" "web/db_check.html" "web/db_check.js"
    EMBED_TXTFILES "i18n/tester_de.json"
    WHOLE_ARCHIVE
)
