# SPDX-FileCopyrightText: 2026 Thomas Stoll
# SPDX-License-Identifier: Apache-2.0
#
# Engine module "mqtt": optional Home Assistant integration (off by default).

idf_component_register(
    SRCS "ha_mqtt.c" "ha_mqtt_settings.c" "ha_mqtt_web.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES eng_core eng_network eng_web eng_i18n test_control espressif__cjson espressif__mqtt
                  esp_netif esp_wifi esp_timer esp_http_server
    EMBED_FILES "web/mqtt.html" "web/mqtt.js"
    EMBED_TXTFILES "i18n/mqtt_de.json"
    WHOLE_ARCHIVE
)
