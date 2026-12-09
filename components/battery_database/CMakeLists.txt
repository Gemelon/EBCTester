# SPDX-FileCopyrightText: 2026 Thomas Stoll
# SPDX-License-Identifier: Apache-2.0
#
# Library: the SQLite database on the SD card (eng_storage). It is opened
# whenever a card is mounted and serializes all access.

idf_component_register(
    SRCS "battery_database.cpp"
    INCLUDE_DIRS "include"
    REQUIRES sqlite3
    PRIV_REQUIRES eng_core eng_storage ebct_state heap esp_app_format esp_event esp_timer
    EMBED_TXTFILES "schema.sql" "resistance_schema.sql" "run_management_schema.sql"
)
