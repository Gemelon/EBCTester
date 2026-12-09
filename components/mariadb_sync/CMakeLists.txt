# SPDX-FileCopyrightText: 2026 Thomas Stoll
# SPDX-License-Identifier: Apache-2.0
#
# Engine module "mariadb": optional MariaDB backup of the SD database.

idf_component_register(
    SRCS "mariadb_settings.c" "mariadb_schema.cpp" "mariadb_client.cpp" "mariadb_sync.cpp" "mariadb_sync_web.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES eng_core eng_network eng_web eng_i18n battery_database sqlite3 esp_http_server
                  espressif__cjson mbedtls lwip esp_timer
    EMBED_FILES "web/mariadb.html" "web/mariadb.js"
    EMBED_TXTFILES "i18n/mariadb_de.json"
    WHOLE_ARCHIVE
)
