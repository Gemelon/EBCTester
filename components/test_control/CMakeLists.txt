# SPDX-FileCopyrightText: 2026 Thomas Stoll
# SPDX-License-Identifier: Apache-2.0

idf_component_register(
    SRCS "test_control.cpp" "test_control_web.cpp" "battery_deletion.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES ebc_link test_store resistance_test battery_database web_interface esp_http_server
                  espressif__cjson nvs_flash esp_timer sqlite3 ebc_config
    EMBED_FILES "assets/battery.html" "assets/battery.js" "assets/manual.html" "assets/manual.js"
                "assets/auto.html" "assets/auto.js" "assets/resistance.html" "assets/resistance.js"
                "assets/validation.js"
                "assets/tester.html" "assets/tester.js" "assets/bridge.html" "assets/bridge.js"
)
