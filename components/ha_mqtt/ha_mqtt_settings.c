/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 */

#include "ha_mqtt_settings.h"

#include <string.h>

#include "eng_core.h"
#include "ha_mqtt.h"

static bool valid_host(const char *value)
{
    return strchr(value, '/') == NULL && strchr(value, ' ') == NULL;
}

static bool valid_prefix(const char *value)
{
    return strchr(value, '+') == NULL && strchr(value, '#') == NULL && strchr(value, ' ') == NULL;
}

const eng_setting_def_t ha_mqtt_settings[] = {
    {.key = "host", .label = "Broker host", .help = "Name or IP address of the MQTT broker, without mqtt://.",
     .type = ENG_SETTING_TYPE_STRING, .def_str = "", .min = 0, .max = HA_MQTT_HOST_MAX - 1, .validate = valid_host},
    ENG_SETTING_INT("port", "Port", NULL, 1883, 1, 65535, 0),
    ENG_SETTING_STRING("user", "User name", "A dedicated broker user with restricted topic permissions is recommended.",
                       "", 0, HA_MQTT_USERNAME_MAX - 1, 0),
    ENG_SETTING_STRING("password", "Password", NULL, "", 0, HA_MQTT_PASSWORD_MAX - 1, ENG_SETTING_F_SECRET),
    {.key = "prefix", .label = "Topic prefix", .help = "State and command topics start with this text.",
     .type = ENG_SETTING_TYPE_STRING, .flags = ENG_SETTING_F_ADVANCED, .def_str = "ebctester", .min = 1,
     .max = HA_MQTT_TOPIC_PREFIX_MAX - 1, .validate = valid_prefix},
    ENG_SETTING_BOOL("remote", "Allow remote start",
                     "Home Assistant may start a test plan. Stop and abort are always accepted.", false, 0),
};

const size_t ha_mqtt_settings_count = ENG_ARRAY_SIZE(ha_mqtt_settings);
