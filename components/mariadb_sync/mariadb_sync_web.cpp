/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 */

#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <string>

#include "battery_database.h"
#include "cJSON.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "mariadb_sync_internal.h"
#include "eng_core.h"
#include "eng_i18n.h"
#include "eng_network.h"
#include "eng_web.h"

extern const unsigned char mariadb_html_start[] asm("_binary_mariadb_html_start");
extern const unsigned char mariadb_html_end[] asm("_binary_mariadb_html_end");
extern const unsigned char mariadb_js_start[] asm("_binary_mariadb_js_start");
extern const unsigned char mariadb_js_end[] asm("_binary_mariadb_js_end");
extern const char mariadb_de_start[] asm("_binary_mariadb_de_json_start");
extern const char mariadb_de_end[] asm("_binary_mariadb_de_json_end");

namespace mariadb_sync {
namespace {

const char *TAG = "mariadb_web";
constexpr size_t MAX_BODY = 1024;

void common_headers(httpd_req_t *req)
{
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
}

esp_err_t send_text(httpd_req_t *req, const char *status, const char *message)
{
    common_headers(req);
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, status[0] == '2' ? "message" : "error", message);
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    const esp_err_t err = eng_web_send_json(req, status, json != nullptr ? json : "{}");
    cJSON_free(json);
    return err;
}

const char *state_name(State state)
{
    switch (state) {
    case State::Testing:
        return "testing";
    case State::Syncing:
        return "syncing";
    case State::Ok:
        return "ok";
    case State::Error:
        return "error";
    default:
        return "idle";
    }
}

const char *schema_state_name(SchemaState state)
{
    switch (state) {
    case SchemaState::Ready:
        return "ready";
    case SchemaState::NeedsMigration:
        return "needsMigration";
    case SchemaState::Incompatible:
        return "incompatible";
    case SchemaState::Disabled:
        return "disabled";
    case SchemaState::Error:
        return "error";
    default:
        return "unknown";
    }
}

esp_err_t status_handler(httpd_req_t *req)
{
    const Settings settings = get_settings();
    const Status status = get_status();
    eng_network_status_t network = {};
    eng_network_get_status(&network);

    cJSON *root = cJSON_CreateObject();
    cJSON *config = cJSON_AddObjectToObject(root, "settings");
    bool ok = root != nullptr && config != nullptr &&
              cJSON_AddBoolToObject(config, "enabled", settings.enabled) != nullptr &&
              cJSON_AddStringToObject(config, "host", settings.host.c_str()) != nullptr &&
              cJSON_AddNumberToObject(config, "port", settings.port) != nullptr &&
              cJSON_AddStringToObject(config, "user", settings.user.c_str()) != nullptr &&
              cJSON_AddStringToObject(config, "database", settings.database.c_str()) != nullptr &&
              cJSON_AddNumberToObject(config, "intervalMinutes", settings.interval_minutes) != nullptr &&
              cJSON_AddBoolToObject(config, "passwordSet", !settings.password.empty()) != nullptr &&
              cJSON_AddStringToObject(root, "state", state_name(status.state)) != nullptr &&
              cJSON_AddBoolToObject(root, "busy", status.busy) != nullptr &&
              cJSON_AddStringToObject(root, "message", status.message.c_str()) != nullptr &&
              cJSON_AddStringToObject(root, "schemaState", schema_state_name(status.schema_state)) != nullptr &&
              cJSON_AddStringToObject(root, "schemaMessage", status.schema_message.c_str()) != nullptr &&
              cJSON_AddNumberToObject(root, "lastSuccess", static_cast<double>(status.last_success)) != nullptr &&
              cJSON_AddNumberToObject(root, "lastAttempt", static_cast<double>(status.last_attempt)) != nullptr &&
              cJSON_AddNumberToObject(root, "lastRuns", status.last_runs) != nullptr &&
              cJSON_AddNumberToObject(root, "lastMeasurements", status.last_measurements) != nullptr &&
              cJSON_AddNumberToObject(root, "pendingRuns", status.pending_runs) != nullptr &&
              cJSON_AddStringToObject(root, "serverVersion", status.server_version.c_str()) != nullptr &&
              cJSON_AddBoolToObject(root, "networkConnected", network.connected) != nullptr &&
              cJSON_AddBoolToObject(root, "databaseReady", battery_database_is_ready()) != nullptr;
    char *json = ok ? cJSON_PrintUnformatted(root) : nullptr;
    cJSON_Delete(root);
    if (json == nullptr) {
        return send_text(req, "500 Internal Server Error", "Could not create status.");
    }
    common_headers(req);
    httpd_resp_set_type(req, "application/json");
    esp_err_t err = httpd_resp_sendstr(req, json);
    cJSON_free(json);
    return err;
}

bool read_body(httpd_req_t *req, std::string &body)
{
    if (req->content_len > MAX_BODY) {
        send_text(req, "413 Payload Too Large", "Request too large.");
        return false;
    }
    body.resize(req->content_len);
    size_t received = 0;
    while (received < body.size()) {
        const int result = httpd_req_recv(req, body.data() + received, body.size() - received);
        if (result == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (result <= 0) {
            send_text(req, "400 Bad Request", "Incomplete request.");
            return false;
        }
        received += static_cast<size_t>(result);
    }
    return true;
}

bool read_string(cJSON *root, const char *name, size_t max_length, std::string &out)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, name);
    if (!cJSON_IsString(item) || item->valuestring == nullptr || strlen(item->valuestring) > max_length) {
        return false;
    }
    out = item->valuestring;
    return true;
}

bool printable(const std::string &value)
{
    for (unsigned char ch : value) {
        if (ch < 0x20 || ch == 0x7F) {
            return false;
        }
    }
    return true;
}

esp_err_t migration_handler(httpd_req_t *req)
{
    std::string body;
    if (!read_body(req, body)) {
        return ESP_OK;
    }
    cJSON *root = cJSON_ParseWithLength(body.c_str(), body.size());
    if (root == nullptr) {
        return send_text(req, "400 Bad Request", "Invalid JSON.");
    }
    std::string user;
    std::string password;
    const bool valid = read_string(root, "user", 64, user) &&
                       read_string(root, "password", 64, password) &&
                       !user.empty() && !password.empty() && printable(user) && printable(password);
    cJSON *password_item = cJSON_GetObjectItemCaseSensitive(root, "password");
    if (password_item != nullptr && cJSON_IsString(password_item) && password_item->valuestring != nullptr) {
        memset(password_item->valuestring, 0, strlen(password_item->valuestring));
    }
    cJSON_Delete(root);
    std::fill(body.begin(), body.end(), '\0');
    if (!valid) {
        std::fill(password.begin(), password.end(), '\0');
        return send_text(req, "400 Bad Request", "A valid migration user and password are required.");
    }
    const esp_err_t err = request_schema_migration(user, password);
    std::fill(password.begin(), password.end(), '\0');
    if (err != ESP_OK) {
        return send_text(req, "409 Conflict", "MariaDB is busy or migration credentials are incomplete.");
    }
    return send_text(req, "202 Accepted", "One-time schema migration started.");
}

esp_err_t migration_declined_handler(httpd_req_t *req)
{
    const esp_err_t err = disable_after_migration_declined();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Cannot disable MariaDB after declined migration: %s", esp_err_to_name(err));
        return send_text(req, "500 Internal Server Error", "Could not disable MariaDB.");
    }
    return send_text(req, "200 OK", "MariaDB disabled.");
}

esp_err_t start_command(httpd_req_t *req, uint32_t command, const char *accepted)
{
    if (request(command) != ESP_OK) {
        const Status status = get_status();
        if (get_settings().enabled && !status.busy) {
            return send_text(req, "409 Conflict",
                             "Manual MariaDB operations are disabled while automatic backup is enabled.");
        }
        if (status.schema_state == SchemaState::Disabled) {
            return send_text(req, "409 Conflict", "MariaDB is disabled. Re-enable it in MariaDB settings.");
        }
        return send_text(req, "409 Conflict", "A MariaDB operation is already running.");
    }
    return send_text(req, "202 Accepted", accepted);
}

esp_err_t test_handler(httpd_req_t *req)
{
    return start_command(req, COMMAND_TEST, "Connection test started.");
}

esp_err_t sync_handler(httpd_req_t *req)
{
    return start_command(req, COMMAND_SYNC, "Synchronization started.");
}

esp_err_t full_sync_handler(httpd_req_t *req)
{
    return start_command(req, COMMAND_SYNC | COMMAND_FULL_SYNC, "Full transfer started.");
}

#define ROUTE(path, verb, fn) {.uri = (path), .method = (verb), .handler = (fn), .access = ENG_WEB_ACCESS_PROTECTED, .user_ctx = nullptr}
const eng_web_route_t routes[] = {
    ROUTE("/api/mariadb/status", HTTP_GET, status_handler),
    ROUTE("/api/mariadb/migrate", HTTP_POST, migration_handler),
    ROUTE("/api/mariadb/decline-migration", HTTP_POST, migration_declined_handler),
    ROUTE("/api/mariadb/test", HTTP_POST, test_handler),
    ROUTE("/api/mariadb/sync", HTTP_POST, sync_handler),
    ROUTE("/api/mariadb/full-sync", HTTP_POST, full_sync_handler),
};

eng_web_page_t page = {
    .id = "mariadb-state", .title = "Backup", .placement = ENG_WEB_PLACEMENT_SETTINGS, .order = 0,
    .html = mariadb_html_start, .html_len = 0, .js = mariadb_js_start, .js_len = 0,
    .section = nullptr, .settings_group = "mariadb", .advanced = false,
};

} // namespace

esp_err_t register_web_extension()
{
    page.html_len = static_cast<size_t>(mariadb_html_end - mariadb_html_start);
    page.js_len = static_cast<size_t>(mariadb_js_end - mariadb_js_start);
    esp_err_t err = eng_i18n_add_catalog("de", mariadb_de_start, static_cast<size_t>(mariadb_de_end - mariadb_de_start));
    if (err == ESP_OK) err = eng_web_register_page(&page);
    for (size_t i = 0; err == ESP_OK && i < ENG_ARRAY_SIZE(routes); ++i) {
        err = eng_web_register_route(&routes[i]);
    }
    if (err != ESP_OK) ESP_LOGE(TAG, "Cannot register MariaDB page: %s", esp_err_to_name(err));
    return err;
}

} // namespace mariadb_sync
