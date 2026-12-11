# SPDX-FileCopyrightText: 2026 Thomas Stoll
# SPDX-License-Identifier: Apache-2.0
#
# Module selection: every component listed in REQUIRES is built and its
# engine modules are started in dependency order. See docs/ARCHITECTURE_V3.md.

idf_component_register(
    SRCS "main.c" "ebct_glue.c" "ebct_mdns.c" "ebct_brand.c"
    INCLUDE_DIRS "."
    REQUIRES
        # ESP32 Engine
        eng_core eng_network eng_network_web eng_web eng_storage eng_storage_web
        eng_i18n eng_i18n_storage eng_skins eng_skins_storage
        eng_ota eng_ota_web eng_status_led eng_status_led_web eng_rtc eng_log
        # EBCTester
        test_control battery_dashboard battery_database ha_mqtt mariadb_sync ebc_link
    PRIV_REQUIRES esp_timer esp_http_server espressif__mdns
    EMBED_FILES "brand/brand_icon.png" "brand/brand_logo.png" "brand/ebct.css"
    EMBED_TXTFILES "brand/ebctester.css" "i18n/ebct_de.json"
    WHOLE_ARCHIVE
)
