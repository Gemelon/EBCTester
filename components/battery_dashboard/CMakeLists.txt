# SPDX-FileCopyrightText: 2026 Thomas Stoll
# SPDX-License-Identifier: Apache-2.0
#
# Engine module "dashboard": measurement charts (Chart.js) and test run
# management on top of the SD database.

idf_component_register(
    SRCS "battery_dashboard.cpp" "run_management.cpp" "run_management_web.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES eng_core eng_web battery_database esp_http_server espressif__cjson test_store sqlite3
    EMBED_FILES "web/dashboard.html" "web/dashboard.js" "assets/chart.umd.js"
                "web/test_runs.html" "web/test_runs.js"
    WHOLE_ARCHIVE
)
