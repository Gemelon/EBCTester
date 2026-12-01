/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * Engine module "mqtt": Home Assistant MQTT integration. Off by default.
 * The broker settings are engine settings (Settings -> Home Assistant MQTT);
 * a settings extension shows the connection state and a connection test.
 * Changed settings are applied immediately.
 */

#include "ha_mqtt_web.h"

#include <cstdio>
#include <cstring>
#include <mutex>

#include "cJSON.h"
#include "eng_core.h"
#include "eng_i18n.h"
#include "eng_web.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "ha_mqtt.h"
#include "ha_mqtt_settings.h"
#include "test_control.h"

extern const unsigned char mqtt_html_start[] asm("_binary_mqtt_html_start");
extern const unsigned char mqtt_html_end[] asm("_binary_mqtt_html_end");
extern const unsigned char mqtt_js_start[] asm("_binary_mqtt_js_start");
extern const unsigned char mqtt_js_end[] asm("_binary_mqtt_js_end");
extern const char mqtt_de_start[] asm("_binary_mqtt_de_json_start");
extern const char mqtt_de_end[] asm("_binary_mqtt_de_json_end");

namespace {

constexpr char TAG[] = "ha_mqtt_web";
constexpr char MODULE[] = "mqtt";

std::mutex client_mutex;

void load_settings(ha_mqtt_settings_t &settings)
{
    ha_mqtt_settings_defaults(&settings);
    settings.enabled = true;
    eng_settings_get_str(MODULE, "host", settings.host, sizeof(settings.host));
    settings.port = static_cast<uint16_t>(eng_settings_get_int(MODULE, "port"));
    eng_settings_get_str(MODULE, "user", settings.username, sizeof(settings.username));
    eng_settings_get_str(MODULE, "password", settings.password, sizeof(settings.password));
    eng_settings_get_str(MODULE, "prefix", settings.topic_prefix, sizeof(settings.topic_prefix));
    settings.allow_remote_start = eng_settings_get_bool(MODULE, "remote");
    /* Measurements are published when the recorder stores one (same average). */
    settings.measurement_interval_seconds = static_cast<uint32_t>(eng_settings_get_int("tester", "averaging"));
    settings.command_callback = test_control_handle_mqtt_command;
}

esp_err_t apply_settings()
{
    std::lock_guard<std::mutex> lock(client_mutex);
    esp_err_t err = ha_mqtt_stop();
    if (err != ESP_OK) {
        return err;
    }
    ha_mqtt_settings_t settings;
    load_settings(settings);
    if (settings.host[0] == '\0') {
        return ESP_OK;
    }
    err = ha_mqtt_start(&settings);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Cannot start MQTT: %s", esp_err_to_name(err));
    }
    return err;
}

const char *state_name(ha_mqtt_state_t state)
{
    switch (state) {
    case HA_MQTT_STATE_DISABLED: return "disabled";
    case HA_MQTT_STATE_NOT_CONFIGURED: return "not_configured";
    case HA_MQTT_STATE_CONNECTING: return "connecting";
    case HA_MQTT_STATE_CONNECTED: return "connected";
    case HA_MQTT_STATE_DISCONNECTED: return "disconnected";
    default: return "error";
    }
}

void current_status(ha_mqtt_status_t &status)
{
    status = {};
    ha_mqtt_get_status(&status);
    char host[HA_MQTT_HOST_MAX];
    eng_settings_get_str(MODULE, "host", host, sizeof(host));
    if (host[0] == '\0') {
        status.state = HA_MQTT_STATE_NOT_CONFIGURED;
        std::snprintf(status.message, sizeof(status.message), "Enter a broker host and save settings");
    }
}

/* GET /api/mqtt/status */
esp_err_t status_handler(httpd_req_t *req)
{
    ha_mqtt_status_t status;
    current_status(status);
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "state", state_name(status.state));
    cJSON_AddStringToObject(root, "message", status.message);
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    const esp_err_t err = eng_web_send_json(req, "200 OK", json != nullptr ? json : "{}");
    cJSON_free(json);
    return err;
}

/* POST /api/mqtt/test: reconnects with the saved settings. */
esp_err_t test_handler(httpd_req_t *req)
{
    char host[HA_MQTT_HOST_MAX];
    eng_settings_get_str(MODULE, "host", host, sizeof(host));
    if (host[0] == '\0') {
        return eng_web_send_error(req, "400 Bad Request", "Enter an MQTT broker host first.");
    }
    if (apply_settings() != ESP_OK) {
        return eng_web_send_error(req, "500 Internal Server Error", "Could not start MQTT connection test.");
    }
    return eng_web_send_json(req, "202 Accepted",
                             "{\"message\":\"Connection attempt started; the state is updated below.\"}");
}

const eng_web_route_t routes[] = {
    {.uri = "/api/mqtt/status", .method = HTTP_GET, .handler = status_handler,
     .access = ENG_WEB_ACCESS_PROTECTED, .user_ctx = nullptr},
    {.uri = "/api/mqtt/test", .method = HTTP_POST, .handler = test_handler,
     .access = ENG_WEB_ACCESS_PROTECTED, .user_ctx = nullptr},
};

eng_web_page_t page = {
    .id = "mqtt-state", .title = "Connection", .placement = ENG_WEB_PLACEMENT_SETTINGS, .order = 0,
    .html = mqtt_html_start, .html_len = 0, .js = mqtt_js_start, .js_len = 0,
    .section = nullptr, .settings_group = MODULE, .advanced = false,
};

void on_setting_changed(void *, esp_event_base_t, int32_t, void *data)
{
    const auto *changed = static_cast<const eng_event_setting_t *>(data);
    if (std::strcmp(changed->module, MODULE) == 0 && std::strcmp(changed->key, "enabled") != 0) {
        apply_settings();
    }
}

esp_err_t mqtt_init()
{
    page.html_len = static_cast<size_t>(mqtt_html_end - mqtt_html_start);
    page.js_len = static_cast<size_t>(mqtt_js_end - mqtt_js_start);
    esp_err_t err = eng_settings_register(MODULE, ha_mqtt_settings, ha_mqtt_settings_count);
    if (err == ESP_OK) err = eng_i18n_add_catalog("de", mqtt_de_start, static_cast<size_t>(mqtt_de_end - mqtt_de_start));
    if (err == ESP_OK) err = eng_web_register_page(&page);
    for (size_t i = 0; err == ESP_OK && i < ENG_ARRAY_SIZE(routes); ++i) {
        err = eng_web_register_route(&routes[i]);
    }
    return err;
}

esp_err_t mqtt_start()
{
    esp_err_t err = esp_event_handler_register(ENG_EVENT, ENG_EVENT_SETTING_CHANGED, on_setting_changed, nullptr);
    if (err != ESP_OK) {
        return err;
    }
    /* Missing Wi-Fi or broker is a normal state; the client reconnects on its own. */
    apply_settings();
    return ESP_OK;
}

void mqtt_stop()
{
    std::lock_guard<std::mutex> lock(client_mutex);
    ha_mqtt_stop();
}

void mqtt_describe(eng_status_t *st)
{
    ha_mqtt_status_t status;
    current_status(status);
    eng_status_add(st, "State", "%s", state_name(status.state));
    char host[HA_MQTT_HOST_MAX];
    eng_settings_get_str(MODULE, "host", host, sizeof(host));
    eng_status_add(st, "Broker", "%s:%ld", host[0] ? host : "-", (long)eng_settings_get_int(MODULE, "port"));
}

const char *const deps[] = {"network", "web", "i18n", "tester", nullptr};

eng_module_t mqtt_module = {
    .name = MODULE,
    .title = "Home Assistant MQTT",
    .depends = deps,
    .init = mqtt_init,
    .start = mqtt_start,
    .stop = mqtt_stop,
    .describe = mqtt_describe,
    .can_disable = true,
    .off_by_default = true,
    .hardware = false,
    .pins = nullptr,
    .next_registered = nullptr,
    .state = ENG_MODULE_REGISTERED,
    .error = ESP_OK,
};
ENG_MODULE_REGISTER(mqtt_module);

} // namespace

extern "C" bool ha_mqtt_web_running(void)
{
    return eng_module_is_running(MODULE);
}
