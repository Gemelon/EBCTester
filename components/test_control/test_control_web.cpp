/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 */

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "battery_database.h"
#include "cJSON.h"
#include "eng_core.h"
#include "eng_i18n.h"
#include "sdkconfig.h"
#include "ebc_link.h"
#include "ebc_model.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "test_control_internal.h"
#include "tester_settings.h"
#include "eng_web.h"

extern const unsigned char battery_html_start[] asm("_binary_battery_html_start");
extern const unsigned char battery_html_end[] asm("_binary_battery_html_end");
extern const unsigned char battery_js_start[] asm("_binary_battery_js_start");
extern const unsigned char battery_js_end[] asm("_binary_battery_js_end");
extern const unsigned char manual_html_start[] asm("_binary_manual_html_start");
extern const unsigned char manual_html_end[] asm("_binary_manual_html_end");
extern const unsigned char manual_js_start[] asm("_binary_manual_js_start");
extern const unsigned char manual_js_end[] asm("_binary_manual_js_end");
extern const unsigned char auto_html_start[] asm("_binary_auto_html_start");
extern const unsigned char auto_html_end[] asm("_binary_auto_html_end");
extern const unsigned char auto_js_start[] asm("_binary_auto_js_start");
extern const unsigned char auto_js_end[] asm("_binary_auto_js_end");
extern const unsigned char resistance_html_start[] asm("_binary_resistance_html_start");
extern const unsigned char resistance_html_end[] asm("_binary_resistance_html_end");
extern const unsigned char resistance_js_start[] asm("_binary_resistance_js_start");
extern const unsigned char resistance_js_end[] asm("_binary_resistance_js_end");
extern const char tester_de_start[] asm("_binary_tester_de_json_start");
extern const char tester_de_end[] asm("_binary_tester_de_json_end");
extern const unsigned char tester_html_start[] asm("_binary_tester_html_start");
extern const unsigned char tester_html_end[] asm("_binary_tester_html_end");
extern const unsigned char tester_js_start[] asm("_binary_tester_js_start");
extern const unsigned char tester_js_end[] asm("_binary_tester_js_end");
extern const unsigned char bridge_html_start[] asm("_binary_bridge_html_start");
extern const unsigned char bridge_html_end[] asm("_binary_bridge_html_end");
extern const unsigned char bridge_js_start[] asm("_binary_bridge_js_start");
extern const unsigned char bridge_js_end[] asm("_binary_bridge_js_end");
extern const unsigned char header_html_start[] asm("_binary_header_html_start");
extern const unsigned char header_html_end[] asm("_binary_header_html_end");
extern const unsigned char header_js_start[] asm("_binary_header_js_start");
extern const unsigned char header_js_end[] asm("_binary_header_js_end");
extern const unsigned char db_check_html_start[] asm("_binary_db_check_html_start");
extern const unsigned char db_check_html_end[] asm("_binary_db_check_html_end");
extern const unsigned char db_check_js_start[] asm("_binary_db_check_js_start");
extern const unsigned char db_check_js_end[] asm("_binary_db_check_js_end");

namespace test_control {
namespace {

const char *TAG = "tester_web";
constexpr size_t MAX_BODY = 2048;

/* Numbers for JSON. A float goes through its shortest decimal form, so 0.1f
 * is sent as 0.1 and not as 0.10000000149011612. */
double json_number(float value)
{
    char text[24];
    snprintf(text, sizeof(text), "%.7g", static_cast<double>(value));
    return strtod(text, nullptr);
}

template <typename T> double json_number(T value)
{
    return static_cast<double>(value);
}

template <typename T> cJSON *add_number(cJSON *object, const char *name, T value)
{
    return cJSON_AddNumberToObject(object, name, json_number(value));
}

void common_headers(httpd_req_t *req)
{
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
}

/* Replies {"message": ...} for 2xx and {"error": ...} otherwise; the web
 * interface translates both. */
esp_err_t send_text(httpd_req_t *req, const char *status, const std::string &message)
{
    common_headers(req);
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, status[0] == '2' ? "message" : "error", message.c_str());
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    const esp_err_t err = eng_web_send_json(req, status, json != nullptr ? json : "{}");
    cJSON_free(json);
    return err;
}

/* Sends the success message, or 409 with the error message (English). */
esp_err_t send_result(httpd_req_t *req, const std::string &error, const char *success)
{
    return error.empty() ? send_text(req, "200 OK", success) : send_text(req, "409 Conflict", error);
}

esp_err_t send_json(httpd_req_t *req, cJSON *root)
{
    char *json = root != nullptr ? cJSON_PrintUnformatted(root) : nullptr;
    cJSON_Delete(root);
    if (json == nullptr) {
        return send_text(req, "500 Internal Server Error", "Could not create response.");
    }
    common_headers(req);
    httpd_resp_set_type(req, "application/json");
    const esp_err_t err = httpd_resp_sendstr(req, json);
    cJSON_free(json);
    return err;
}

/* Parses the JSON request body; sends an error response and returns nullptr on failure. */
cJSON *read_json(httpd_req_t *req)
{
    if (req->content_len == 0 || req->content_len > MAX_BODY) {
        send_text(req, "413 Payload Too Large", "Request empty or too large.");
        return nullptr;
    }
    std::string body(req->content_len, '\0');
    size_t received = 0;
    while (received < body.size()) {
        const int result = httpd_req_recv(req, body.data() + received, body.size() - received);
        if (result == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (result <= 0) {
            send_text(req, "400 Bad Request", "Incomplete request.");
            return nullptr;
        }
        received += static_cast<size_t>(result);
    }
    cJSON *root = cJSON_Parse(body.c_str());
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        send_text(req, "400 Bad Request", "Invalid JSON.");
        return nullptr;
    }
    return root;
}

std::string get_string(const cJSON *root, const char *name)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, name);
    return cJSON_IsString(item) && item->valuestring != nullptr ? item->valuestring : "";
}

double get_number(const cJSON *root, const char *name)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, name);
    return cJSON_IsNumber(item) ? item->valuedouble : NAN;
}

bool valid_text(const std::string &value, size_t max_length)
{
    if (value.size() > max_length) {
        return false;
    }
    for (unsigned char ch : value) {
        if (ch < 0x20 || ch == 0x7F) {
            return false;
        }
    }
    return true;
}

bool valid_date(const std::string &value)
{
    if (value.empty()) {
        return true;
    }
    int year = 0;
    int month = 0;
    int day = 0;
    char tail = 0;
    return value.size() == 10 && sscanf(value.c_str(), "%4d-%2d-%2d%c", &year, &month, &day, &tail) == 3 &&
           year >= 1990 && year <= 2100 && month >= 1 && month <= 12 && day >= 1 && day <= 31;
}

cJSON *battery_json(const test_store::Battery &battery)
{
    cJSON *object = cJSON_CreateObject();
    cJSON_AddStringToObject(object, "label", battery.label.c_str());
    cJSON_AddStringToObject(object, "manufacturer", battery.manufacturer.c_str());
    cJSON_AddStringToObject(object, "serial", battery.serial_number.c_str());
    cJSON_AddStringToObject(object, "date", battery.manufactured_on.c_str());
    cJSON_AddStringToObject(object, "notes", battery.notes.c_str());
    add_number(object, "capacity", battery.nominal_capacity_ah);
    return object;
}

cJSON *steps_json(const std::vector<test_store::PlanStep> &steps)
{
    cJSON *array = cJSON_CreateArray();
    for (const test_store::PlanStep &step : steps) {
        const int values[4] = {step.mode, step.p1, step.p2, step.p3};
        cJSON_AddItemToArray(array, cJSON_CreateIntArray(values, 4));
    }
    return array;
}

/* GET /api/tester/header: small state for the top bar, polled every second
 * on every page. Model: the detected one while connected, else the
 * configured one. */
esp_err_t header_handler(httpd_req_t *req)
{
    const Settings settings = get_settings();
    ebc_link_status_t link;
    ebc_link_get_status(&link);
    ebc_model_limits_t limits;
    ebc_model_get_limits(settings.model, &limits);
    const char *model = link.connected && link.has_model && link.model_name != nullptr
                            ? link.model_name
                            : (settings.model != 0 ? limits.name : "");
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "model", model);
    cJSON_AddBoolToObject(root, "connected", link.connected);
    add_number(root, "framesOk", link.frames_ok);
    return send_json(req, root);
}

esp_err_t status_handler(httpd_req_t *req)
{
    const PlanStatus plan = get_plan_status();
    const Settings settings = get_settings();
    ebc_link_status_t link;
    ebc_link_get_status(&link);
    const test_store::RecorderStatus recorder = test_store::recorder_status();

    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "controlsBusy", controls_busy());
    cJSON_AddBoolToObject(root, "bridgeEnabled", settings.bridge_enabled);
    cJSON_AddBoolToObject(root, "bridgeActive", settings.bridge_active);
    cJSON *ebc = cJSON_AddObjectToObject(root, "link");
    cJSON_AddBoolToObject(ebc, "connected", link.connected);
    cJSON_AddBoolToObject(ebc, "hasFrame", link.has_frame);
    cJSON_AddBoolToObject(ebc, "hasModel", settings.model != 0);
    cJSON_AddBoolToObject(ebc, "autoConnect", link.auto_connect);
    cJSON_AddBoolToObject(ebc, "pending", link.command_pending);
    add_number(ebc, "mode", link.frame.mode);
    cJSON_AddStringToObject(ebc, "modeName", link.has_frame ? ebc_link_mode_name(link.frame.mode) : "-");
    cJSON_AddBoolToObject(ebc, "active", link.has_frame && ebc_link_mode_is_active(link.frame.mode));
    add_number(ebc, "model", settings.model);
    add_number(ebc, "detectedModel", link.model);
    cJSON_AddBoolToObject(ebc, "hasDetectedModel", link.has_model);
    cJSON_AddStringToObject(ebc, "detectedModelName",
                            link.model_name == nullptr ? "Unknown" : link.model_name);
    cJSON_AddBoolToObject(ebc, "detectedModelKnown", link.model_known);
    cJSON_AddBoolToObject(ebc, "detectedModelEnabled", link.model_enabled);
    cJSON_AddBoolToObject(ebc, "detectedVersionKnown", link.model_version_known);
    cJSON_AddBoolToObject(ebc, "detectedVersionPending", link.model_version_pending);
    add_number(ebc, "detectedVersion", link.firmware_version);
    cJSON_AddBoolToObject(ebc, "controlEnabled", link.control_enabled);
    cJSON_AddBoolToObject(ebc, "modelMismatch", link.model_mismatch);
    ebc_model_limits_t limits;
    ebc_model_get_limits(settings.model, &limits);
    cJSON_AddStringToObject(ebc, "modelName", limits.name);
    cJSON_AddBoolToObject(ebc, "modelKnown", limits.known);
    std::string connection_error;
    if (settings.bridge_active) {
        connection_error = "The PC dongle controls the tester in bridge mode.";
    } else if (link.model_mismatch) {
        char ident[16];
        snprintf(ident, sizeof(ident), " (ident 0x%02X)", link.model);
        connection_error = "Tester mismatch: selected " + std::string(limits.name) + ", received " +
            (link.model_name == nullptr ? "Unknown" : link.model_name) + ident +
            ". Connection closed. Select the correct tester in Settings and reconnect.";
    }
    cJSON_AddStringToObject(ebc, "error", connection_error.c_str());
    cJSON *model_limits = cJSON_AddObjectToObject(ebc, "limits");
    add_number(model_limits, "chargeVoltage", limits.max_charge_voltage_v);
    add_number(model_limits, "dischargeVoltage", limits.max_discharge_voltage_v);
    add_number(model_limits, "chargeCurrent", limits.max_charge_current_a);
    add_number(model_limits, "dischargeCurrent", limits.max_discharge_current_a);
    add_number(model_limits, "power", limits.max_power_w);
    add_number(ebc, "current", link.frame.current_a);
    add_number(ebc, "voltage", link.frame.voltage_v);
    add_number(ebc, "capacity", link.frame.capacity_ah);
    add_number(ebc, "power", link.frame.current_a * link.frame.voltage_v);
    add_number(ebc, "setpoint1", link.frame.setpoint_1);
    add_number(ebc, "setpoint2", link.frame.setpoint_2);
    add_number(ebc, "setpoint3", link.frame.setpoint_3);
    add_number(ebc, "framesOk", link.frames_ok);
    add_number(ebc, "framesBad", link.frames_bad);
    add_number(ebc, "ageMs", link.last_frame_age_ms == UINT32_MAX ? -1 : link.last_frame_age_ms);

    cJSON *run = cJSON_AddObjectToObject(root, "plan");
    cJSON_AddStringToObject(run, "state", run_state_name(plan.state));
    add_number(run, "step", plan.step_index + 1);
    add_number(run, "steps", settings.plan.steps.size());
    add_number(run, "cycle", plan.cycle_pass);
    add_number(run, "stepElapsed", plan.step_elapsed_s);
    cJSON_AddStringToObject(run, "message", plan.message.c_str());
    cJSON_AddStringToObject(run, "name", settings.plan.name.c_str());

    cJSON *record = cJSON_AddObjectToObject(root, "recorder");
    cJSON_AddBoolToObject(record, "active", recorder.active);
    cJSON_AddBoolToObject(record, "failed", recorder.failed);
    cJSON_AddStringToObject(record, "runId", recorder.run_id.c_str());
    add_number(record, "written", recorder.samples_written);
    add_number(record, "pending", recorder.samples_pending);
    add_number(record, "dropped", recorder.samples_dropped);
    cJSON_AddStringToObject(record, "error", recorder.error.c_str());

    cJSON_AddStringToObject(root, "battery", settings.battery.label.c_str());
    cJSON_AddBoolToObject(root, "databaseReady", battery_database_is_ready());
    return send_json(req, root);
}

esp_err_t settings_handler(httpd_req_t *req)
{
    const Settings settings = get_settings();
    cJSON *root = cJSON_CreateObject();
    add_number(root, "model", settings.model);
    cJSON *manual = cJSON_AddObjectToObject(root, "manual");
    add_number(manual, "chargeCurrent", settings.manual.charge_current_a);
    add_number(manual, "chargeVoltage", settings.manual.charge_voltage_v);
    add_number(manual, "chargeCutoff", settings.manual.charge_cutoff_a);
    add_number(manual, "dischargeCurrent", settings.manual.discharge_current_a);
    add_number(manual, "dischargeCutoff", settings.manual.discharge_cutoff_v);
    add_number(manual, "dischargeMinutes", settings.manual.discharge_minutes);
    add_number(manual, "power", settings.manual.power_w);
    add_number(manual, "powerCutoff", settings.manual.power_cutoff_v);
    add_number(manual, "powerMinutes", settings.manual.power_minutes);
    cJSON_AddBoolToObject(root, "autoConnect", settings.auto_connect);
    cJSON_AddItemToObject(root, "battery", battery_json(settings.battery));
    cJSON *plan = cJSON_AddObjectToObject(root, "plan");
    cJSON_AddStringToObject(plan, "name", settings.plan.name.c_str());
    cJSON_AddItemToObject(plan, "steps", steps_json(settings.plan.steps));
    return send_json(req, root);
}

esp_err_t model_handler(httpd_req_t *req)
{
    cJSON *root = read_json(req);
    if (root == nullptr) {
        return ESP_OK;
    }
    const double model = get_number(root, "model");
    cJSON_Delete(root);
    if (!std::isfinite(model) || model < 1 || model > UINT8_MAX || std::floor(model) != model) {
        return send_text(req, "400 Bad Request", "Invalid tester model.");
    }
    return send_result(req, set_model(static_cast<uint8_t>(model)), "Tester model saved and applied.");
}

esp_err_t bridge_handler(httpd_req_t *req)
{
    cJSON *root = read_json(req);
    if (!root) return ESP_OK;
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, "enabled");
    const bool valid = cJSON_IsBool(item);
    const bool enabled = cJSON_IsTrue(item);
    cJSON_Delete(root);
    if (!valid) return send_text(req, "400 Bad Request", "Expected a boolean bridge setting.");
    return send_result(req, set_bridge(enabled), "Dongle bridge setting saved for the next restart.");
}

void add_uart(cJSON *parent, const char *name, int baud, int tx, int rx)
{
    cJSON *item = cJSON_AddObjectToObject(parent, name);
    add_number(item, "baud", baud);
    add_number(item, "tx", tx);
    add_number(item, "rx", rx);
}

esp_err_t bridge_log_handler(httpd_req_t *req)
{
    constexpr size_t MAX_ENTRIES = 48;
    uint32_t since = 0;
    char query[32];
    char value[12];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
        httpd_query_key_value(query, "since", value, sizeof(value)) == ESP_OK) {
        char *end = nullptr;
        const unsigned long parsed = std::strtoul(value, &end, 10);
        if (end == value || *end != '\0' || parsed > UINT32_MAX) {
            return send_text(req, "400 Bad Request", "Invalid log position.");
        }
        since = static_cast<uint32_t>(parsed);
    }
    std::vector<ebc_bridge_log_entry_t> entries(MAX_ENTRIES);
    ebc_bridge_stats_t stats;
    const size_t count = ebc_link_bridge_read(since, entries.data(), entries.size(), &stats);

    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "active", stats.active);
    add_number(root, "oldestSeq", stats.oldest_seq);
    add_number(root, "nextSeq", stats.next_seq);
    add_number(root, "nowUs", static_cast<double>(stats.now_us));
    cJSON_AddBoolToObject(root, "more", count == MAX_ENTRIES);
    cJSON *levels = cJSON_AddArrayToObject(root, "rxLevel");
    for (const int8_t level : stats.rx_level) cJSON_AddItemToArray(levels, cJSON_CreateNumber(level));
    cJSON *uarts = cJSON_AddObjectToObject(root, "uart");
    ebc_link_uart_t tester_uart;
    ebc_link_uart_t dongle_uart;
    ebct_tester_uarts(&tester_uart, &dongle_uart);
    add_uart(uarts, "tester", tester_uart.baud, tester_uart.tx_gpio, tester_uart.rx_gpio);
    add_uart(uarts, "dongle", dongle_uart.baud, dongle_uart.tx_gpio, dongle_uart.rx_gpio);
    cJSON *counters = cJSON_AddArrayToObject(root, "counters");
    for (const ebc_bridge_counters_t &c : stats.counters) {
        cJSON *item = cJSON_CreateObject();
        add_number(item, "bytes", c.bytes);
        add_number(item, "writeErrors", c.write_errors);
        add_number(item, "parityErrors", c.parity_errors);
        add_number(item, "frameErrors", c.frame_errors);
        add_number(item, "overflows", c.overflows);
        add_number(item, "breaks", c.breaks);
        cJSON_AddItemToArray(counters, item);
    }
    cJSON *list = cJSON_AddArrayToObject(root, "entries");
    for (size_t i = 0; i < count; ++i) {
        const ebc_bridge_log_entry_t &entry = entries[i];
        char hex[EBC_BRIDGE_LOG_DATA_MAX * 2 + 1];
        for (uint8_t b = 0; b < entry.length; ++b) {
            snprintf(hex + b * 2, 3, "%02X", entry.data[b]);
        }
        hex[entry.length * 2] = '\0';
        cJSON *item = cJSON_CreateObject();
        add_number(item, "seq", entry.seq);
        add_number(item, "us", static_cast<double>(entry.time_us));
        add_number(item, "dir", entry.direction);
        add_number(item, "flags", entry.flags);
        cJSON_AddStringToObject(item, "hex", hex);
        cJSON_AddItemToArray(list, item);
    }
    return send_json(req, root);
}

esp_err_t bridge_test_handler(httpd_req_t *req)
{
    cJSON *root = read_json(req);
    if (!root) return ESP_OK;
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, "action");
    const std::string action = cJSON_IsString(item) ? item->valuestring : "";
    cJSON_Delete(root);
    ebc_bridge_test_t test;
    const char *success;
    if (action == "connect") {
        test = EBC_BRIDGE_TEST_CONNECT;
        success = "Connect command sent to the tester.";
    } else if (action == "disconnect") {
        test = EBC_BRIDGE_TEST_DISCONNECT;
        success = "Disconnect command sent to the tester.";
    } else if (action == "dongle") {
        test = EBC_BRIDGE_TEST_DONGLE_TEXT;
        success = "Test line sent to the PC dongle.";
    } else {
        return send_text(req, "400 Bad Request", "Unknown bridge test.");
    }
    const esp_err_t err = ebc_link_bridge_send_test(test);
    if (err == ESP_ERR_INVALID_STATE) return send_text(req, "409 Conflict", "The bridge is not active.");
    if (err != ESP_OK) return send_text(req, "500 Internal Server Error", "Could not send the test bytes.");
    return send_text(req, "200 OK", success);
}

esp_err_t command_handler(httpd_req_t *req)
{
    cJSON *root = read_json(req);
    if (root == nullptr) {
        return ESP_OK;
    }
    const std::string action = get_string(root, "action");
    const float current = static_cast<float>(get_number(root, "current"));
    const float voltage = static_cast<float>(get_number(root, "voltage"));
    const float cutoff = static_cast<float>(get_number(root, "cutoff"));
    const float power = static_cast<float>(get_number(root, "power"));
    const double minutes = get_number(root, "minutes");
    const bool enabled = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "enabled"));
    cJSON_Delete(root);
    const bool minutes_ok = std::isfinite(minutes) && minutes >= 0 && minutes <= 239 &&
                            std::floor(minutes) == minutes;
    const uint16_t whole_minutes = minutes_ok ? static_cast<uint16_t>(minutes) : 0;

    if (action == "connect") {
        return send_result(req, connect(), "Connection request sent.");
    }
    if (action == "disconnect") {
        return send_result(req, disconnect(), "Disconnect sent; keypad lock will be released.");
    }
    if (action == "stop") {
        return send_result(req, stop(), "Stop sent.");
    }
    if (action == "auto_connect") {
        return send_result(req, set_auto_connect(enabled),
                           enabled ? "Automatic connection enabled." : "Automatic connection disabled.");
    }
    if (action == "charge") {
        return send_result(req, start_charge(current, voltage, cutoff), "Starting charge (C-CV).");
    }
    if (action == "discharge_cc") {
        return send_result(req, minutes_ok ? start_discharge_cc(current, cutoff, whole_minutes) : "Time 0-239 min.",
                           "Starting discharge (D-CC).");
    }
    if (action == "discharge_cp") {
        return send_result(req, minutes_ok ? start_discharge_cp(power, cutoff, whole_minutes) : "Time 0-239 min.",
                           "Starting discharge (D-CP).");
    }
    return send_text(req, "400 Bad Request", "Unknown action.");
}

esp_err_t battery_handler(httpd_req_t *req)
{
    cJSON *root = read_json(req);
    if (root == nullptr) {
        return ESP_OK;
    }
    const std::string action = get_string(root, "action");
    const std::string label = get_string(root, "label");
    const std::string previous_label = get_string(root, "previousLabel");
    test_store::Battery battery;
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "battery");
    if (cJSON_IsObject(data)) {
        battery.label = get_string(data, "label");
        battery.manufacturer = get_string(data, "manufacturer");
        battery.serial_number = get_string(data, "serial");
        battery.manufactured_on = get_string(data, "date");
        battery.notes = get_string(data, "notes");
        const double capacity = get_number(data, "capacity");
        battery.nominal_capacity_ah = std::isfinite(capacity) ? capacity : 0.0;
    }
    cJSON_Delete(root);

    if (action == "load_db") {
        if (!valid_text(label, 64) || label.empty()) {
            return send_text(req, "400 Bad Request", "Please select a battery.");
        }
        test_store::Battery loaded;
        const esp_err_t err = test_store::load_battery(label, loaded);
        if (err == ESP_ERR_NOT_FOUND) {
            return send_text(req, "404 Not Found", "Battery not found.");
        }
        if (err != ESP_OK) {
            return send_text(req, "503 Service Unavailable", "SD database unavailable.");
        }
        return send_result(req, set_battery(loaded), "Battery loaded from database.");
    }
    if (action == "delete_db") {
        if (!valid_text(label, 64) || label.empty()) {
            return send_text(req, "400 Bad Request", "Please select a battery.");
        }
        return send_result(req, delete_battery(label), "Battery deleted from the SD database.");
    }
    if (action != "save" && action != "save_db") {
        return send_text(req, "400 Bad Request", "Unknown action.");
    }
    if (!valid_text(battery.label, 64) || !valid_text(battery.manufacturer, 64) ||
        !valid_text(battery.serial_number, 64) || !valid_text(battery.notes, 255) ||
        !valid_date(battery.manufactured_on) || battery.nominal_capacity_ah < 0 ||
        battery.nominal_capacity_ah > 10000) {
        return send_text(req, "400 Bad Request", "Invalid battery data (lengths, date or capacity).");
    }
    if (action == "save_db") {
        if (battery.label.empty()) {
            return send_text(req, "400 Bad Request", "A label is required for the database.");
        }
        if (!valid_text(previous_label, 64)) {
            return send_text(req, "400 Bad Request", "Invalid previous battery label.");
        }
        if (!previous_label.empty()) {
            const std::string rename_error = rename_battery(previous_label, battery.label);
            if (!rename_error.empty()) {
                return send_result(req, rename_error, "Battery renamed.");
            }
        }
        if (test_store::save_battery(battery) != ESP_OK) {
            return send_text(req, "503 Service Unavailable", "Could not save to SD database.");
        }
    }
    return send_result(req, set_battery(battery),
                       action == "save_db" ? "Battery saved and stored in database."
                                           : "Battery applied for next test.");
}

esp_err_t catalog_handler(httpd_req_t *req)
{
    std::vector<std::string> batteries;
    std::vector<std::string> plans;
    const bool ready = battery_database_is_ready();
    bool ok = ready && test_store::list_batteries(batteries) == ESP_OK && test_store::list_plans(plans) == ESP_OK;
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "databaseReady", ok);
    cJSON *battery_array = cJSON_AddArrayToObject(root, "batteries");
    for (const std::string &label : batteries) {
        cJSON_AddItemToArray(battery_array, cJSON_CreateString(label.c_str()));
    }
    cJSON *plan_array = cJSON_AddArrayToObject(root, "plans");
    for (const std::string &name : plans) {
        cJSON_AddItemToArray(plan_array, cJSON_CreateString(name.c_str()));
    }
    return send_json(req, root);
}

esp_err_t plan_handler(httpd_req_t *req)
{
    cJSON *root = read_json(req);
    if (root == nullptr) {
        return ESP_OK;
    }
    test_store::Plan plan;
    plan.name = get_string(root, "name");
    bool valid = valid_text(plan.name, 64);
    const cJSON *steps = cJSON_GetObjectItemCaseSensitive(root, "steps");
    valid = valid && cJSON_IsArray(steps) && cJSON_GetArraySize(steps) <= static_cast<int>(test_store::MAX_PLAN_STEPS);
    const cJSON *row = nullptr;
    if (valid) {
        cJSON_ArrayForEach(row, steps)
        {
            double values[4] = {};
            valid = valid && cJSON_IsArray(row) && cJSON_GetArraySize(row) == 4;
            for (int index = 0; valid && index < 4; ++index) {
                const cJSON *item = cJSON_GetArrayItem(row, index);
                valid = cJSON_IsNumber(item) && item->valuedouble >= 0 && item->valuedouble <= 65535 &&
                        item->valuedouble == std::floor(item->valuedouble);
                values[index] = valid ? item->valuedouble : 0;
            }
            if (valid) {
                plan.steps.push_back({static_cast<uint8_t>(values[0]), static_cast<uint16_t>(values[1]),
                                      static_cast<uint16_t>(values[2]), static_cast<uint16_t>(values[3])});
            }
        }
    }
    cJSON_Delete(root);
    if (!valid) {
        return send_text(req, "400 Bad Request", "Invalid plan (name up to 64 characters, up to 10 steps).");
    }
    return send_result(req, set_plan(plan), "Plan saved.");
}

esp_err_t plan_action_handler(httpd_req_t *req)
{
    cJSON *root = read_json(req);
    if (root == nullptr) {
        return ESP_OK;
    }
    const std::string action = get_string(root, "action");
    const std::string name = get_string(root, "name");
    cJSON_Delete(root);
    if (action == "start") {
        return send_result(req, start_plan(), "Plan started.");
    }
    if (action == "abort") {
        return send_result(req, abort_plan(), "Plan aborted; stop sent.");
    }
    if (action == "reset") {
        return send_result(req, reset_plan(), "Plan status reset.");
    }
    if (action == "load_db") {
        if (name.empty() || !valid_text(name, 64)) {
            return send_text(req, "400 Bad Request", "Please select a plan.");
        }
        test_store::Plan plan;
        const esp_err_t err = test_store::load_plan(name, plan);
        if (err == ESP_ERR_NOT_FOUND) {
            return send_text(req, "404 Not Found", "Plan not found.");
        }
        if (err != ESP_OK) {
            return send_text(req, "503 Service Unavailable", "SD database unavailable.");
        }
        return send_result(req, set_plan(plan), "Plan loaded from database.");
    }
    if (action == "save_db") {
        const test_store::Plan plan = get_settings().plan;
        if (plan.name.empty()) {
            return send_text(req, "400 Bad Request", "Please give the plan a name.");
        }
        const std::string error = test_store::validate_plan(plan.steps);
        if (!error.empty()) {
            return send_text(req, "400 Bad Request", error);
        }
        if (test_store::save_plan(plan) != ESP_OK) {
            return send_text(req, "503 Service Unavailable", "Could not save to SD database.");
        }
        return send_text(req, "200 OK", "Plan saved to database.");
    }
    return send_text(req, "400 Bad Request", "Unknown action.");
}

esp_err_t resistance_status_handler(httpd_req_t *req)
{
    const auto config = resistance_test::get_config();
    const auto status = resistance_test::get_status();
    cJSON *root = cJSON_CreateObject();
    cJSON *settings_json = cJSON_AddObjectToObject(root, "config");
    cJSON_AddBoolToObject(settings_json, "automatic", config.automatic);
    for (const auto &field : resistance_test::fields)
        add_number(settings_json, field.name, config.*field.member);
    cJSON_AddBoolToObject(root, "busy", status.busy);
    cJSON_AddStringToObject(root, "phase", status.phase.c_str());
    cJSON_AddStringToObject(root, "message", status.message.c_str());
    cJSON_AddStringToObject(root, "runId", status.runId.c_str());
    add_number(root, "elapsed", status.elapsed);
    add_number(root, "removedAh", status.removedAh);
    add_number(root, "targetAh", status.targetAh);
    add_number(root, "baselineVoltage", status.baselineVoltage);
    add_number(root, "baselineCurrent", status.baselineCurrent);
    add_number(root, "onsetUncertainty", status.onsetUncertainty);
    cJSON *results = cJSON_AddArrayToObject(root, "results");
    for (const auto &result : status.results) {
        cJSON *r = cJSON_CreateObject();
        cJSON_AddItemToArray(results, r);
        cJSON_AddBoolToObject(r, "captured", result.captured);
        cJSON_AddBoolToObject(r, "valid", result.valid);
        add_number(r, "requested", result.requested);
        add_number(r, "actual", result.actual);
        if (result.epoch_ms > 0) add_number(r, "epochMs", static_cast<double>(result.epoch_ms));
        else cJSON_AddNullToObject(r, "epochMs");
        add_number(r, "voltage", result.voltage);
        add_number(r, "current", result.current);
        if (result.valid) add_number(r, "milliohms", result.milliohms);
        else cJSON_AddNullToObject(r, "milliohms");
        cJSON_AddStringToObject(r, "error", result.error.c_str());
    }
    return send_json(req, root);
}

esp_err_t resistance_action_handler(httpd_req_t *req)
{
    cJSON *root = read_json(req);
    if (root == nullptr) return ESP_OK;
    const std::string action = get_string(root, "action");
    if (action == "abort") {
        cJSON_Delete(root);
        return send_result(req, abort_resistance(), "Abort requested; waiting for stop confirmation.");
    }
    const cJSON *input = cJSON_GetObjectItemCaseSensitive(root, "config");
    const cJSON *automatic = cJSON_GetObjectItemCaseSensitive(input, "automatic");
    bool valid = cJSON_IsObject(input) && cJSON_IsBool(automatic);
    resistance_test::Config config;
    config.automatic = cJSON_IsTrue(automatic);
    for (const auto &field : resistance_test::fields) {
        const double value = get_number(input, field.name);
        valid = valid && std::isfinite(value);
        config.*field.member = value;
    }
    cJSON_Delete(root);
    if (!valid) return send_text(req, "400 Bad Request", "All measurement parameters are required.");
    if (action == "save") return send_result(req, save_resistance_config(config), "Measurement parameters saved.");
    if (action == "start") return send_result(req, start_resistance(config), "Measurement started.");
    return send_text(req, "400 Bad Request", "Unknown measurement action.");
}

esp_err_t resistance_history_handler(httpd_req_t *req)
{
    cJSON *root = cJSON_CreateArray();
    if (root == nullptr) return send_text(req, "500 Internal Server Error", "Not enough memory for history.");
    const esp_err_t err = battery_database_execute([](sqlite3 *db, void *context) {
        auto *array = static_cast<cJSON *>(context);
        sqlite3_stmt *statement = nullptr;
        int result = sqlite3_prepare_v2(db,
            "SELECT r.run_id, COALESCE(b.label, ''), r.status, r.started_at_utc, r.notes "
            "FROM ebc_test_run r LEFT JOIN ebc_battery b ON b.battery_id = r.battery_id "
            "WHERE r.notes LIKE 'DCIR v1;%' ORDER BY r.rowid DESC LIMIT 20;",
            -1, &statement, nullptr);
        if (result == SQLITE_OK) {
            while ((result = sqlite3_step(statement)) == SQLITE_ROW) {
                cJSON *row = cJSON_CreateObject();
                const char *names[] = {"runId", "battery", "status", "started", "notes"};
                for (int i = 0; i < 5; ++i) {
                    const auto *text = sqlite3_column_text(statement, i);
                    cJSON_AddStringToObject(row, names[i], text != nullptr ? reinterpret_cast<const char *>(text) : "");
                }
                sqlite3_stmt *results = nullptr;
                int result_status = sqlite3_prepare_v2(db,
                    "SELECT result_number, captured_at_utc, requested_seconds, actual_seconds, "
                    "baseline_voltage_v, baseline_current_a, load_voltage_v, load_current_a, "
                    "resistance_mohm, valid, error FROM ebc_resistance_result WHERE run_id = ?1 ORDER BY result_number;",
                    -1, &results, nullptr);
                if (result_status == SQLITE_OK) {
                    sqlite3_bind_text(results, 1, reinterpret_cast<const char *>(sqlite3_column_text(statement, 0)),
                                      -1, SQLITE_TRANSIENT);
                    cJSON *items = cJSON_AddArrayToObject(row, "results");
                    while ((result_status = sqlite3_step(results)) == SQLITE_ROW) {
                        cJSON *item = cJSON_CreateObject();
                        const char *keys[] = {"number", "capturedUtc", "requested", "actual", "baselineVoltage",
                            "baselineCurrent", "voltage", "current", "milliohms", "valid", "error"};
                        for (int col = 0; col < 11; ++col) {
                            if (sqlite3_column_type(results, col) == SQLITE_NULL) cJSON_AddNullToObject(item, keys[col]);
                            else if (col == 1 || col == 10)
                                cJSON_AddStringToObject(item, keys[col], reinterpret_cast<const char *>(sqlite3_column_text(results, col)));
                            else add_number(item, keys[col], sqlite3_column_double(results, col));
                        }
                        cJSON_AddItemToArray(items, item);
                    }
                }
                sqlite3_finalize(results);
                if (result_status != SQLITE_DONE) {
                    ESP_LOGE(TAG, "Cannot load resistance values: %s", sqlite3_errmsg(db));
                    cJSON_Delete(row);
                    sqlite3_finalize(statement);
                    return ESP_FAIL;
                }
                cJSON_AddItemToArray(array, row);
            }
        }
        sqlite3_finalize(statement);
        if (result != SQLITE_DONE) {
            ESP_LOGE(TAG, "Cannot load DCIR history (%d): %s", result, sqlite3_errmsg(db));
            return ESP_FAIL;
        }
        return ESP_OK;
    }, root, pdMS_TO_TICKS(1000));
    if (err != ESP_OK) {
        cJSON_Delete(root);
        return send_text(req, "503 Service Unavailable", "SD history unavailable.");
    }
    return send_json(req, root);
}

const char *check_state_name(battery_database_check_state_t state)
{
    switch (state) {
    case BATTERY_DB_CHECK_RUNNING: return "running";
    case BATTERY_DB_CHECK_OK: return "ok";
    case BATTERY_DB_CHECK_DAMAGED: return "damaged";
    case BATTERY_DB_CHECK_CANCELLED: return "cancelled";
    case BATTERY_DB_CHECK_FAILED: return "failed";
    default: return "none";
    }
}

/* GET /api/tester/db-check: state of the integrity check and whether it can start. */
esp_err_t db_check_status_handler(httpd_req_t *req)
{
    battery_database_check_status_t status;
    battery_database_get_check_status(&status);
    cJSON *root = cJSON_CreateObject();
    if (root == nullptr) {
        return send_text(req, "500 Internal Server Error", "Could not create response.");
    }
    cJSON_AddStringToObject(root, "state", check_state_name(status.state));
    add_number(root, "percent", status.percent);
    add_number(root, "elapsedS", status.elapsed_s);
    add_number(root, "problems", status.problems);
    add_number(root, "finishedAt", status.finished_at);
    add_number(root, "databaseSize", status.database_size);
    cJSON_AddStringToObject(root, "message", status.message);
    const char *blocked = battery_database_check_blocked_reason();
    cJSON_AddBoolToObject(root, "canStart", blocked == nullptr);
    cJSON_AddStringToObject(root, "blockedReason", blocked != nullptr ? blocked : "");
    return send_json(req, root);
}

/* POST /api/tester/db-check {"action":"start"|"cancel"} */
esp_err_t db_check_action_handler(httpd_req_t *req)
{
    cJSON *root = read_json(req);
    if (root == nullptr) {
        return ESP_OK;
    }
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, "action");
    const std::string action = cJSON_IsString(item) ? item->valuestring : "";
    cJSON_Delete(root);
    if (action == "cancel") {
        battery_database_check_cancel();
        return send_text(req, "200 OK", "Cancelling the check ...");
    }
    if (action != "start") {
        return send_text(req, "400 Bad Request", "Unknown action.");
    }
    const char *reason = nullptr;
    const esp_err_t err = battery_database_check_start(&reason);
    if (err != ESP_OK) {
        return send_text(req, "409 Conflict", reason != nullptr ? reason : "The check cannot start now.");
    }
    return send_text(req, "200 OK", "Database check started.");
}

#define ROUTE(path, verb, fn) {.uri = (path), .method = (verb), .handler = (fn), .access = ENG_WEB_ACCESS_PROTECTED, .user_ctx = nullptr}

const eng_web_route_t routes[] = {
    ROUTE("/api/tester/status", HTTP_GET, status_handler),
    ROUTE("/api/tester/header", HTTP_GET, header_handler),
    ROUTE("/api/tester/settings", HTTP_GET, settings_handler),
    ROUTE("/api/tester/command", HTTP_POST, command_handler),
    ROUTE("/api/tester/battery", HTTP_POST, battery_handler),
    ROUTE("/api/tester/catalog", HTTP_GET, catalog_handler),
    ROUTE("/api/tester/plan", HTTP_POST, plan_handler),
    ROUTE("/api/tester/plan/action", HTTP_POST, plan_action_handler),
    ROUTE("/api/tester/resistance", HTTP_GET, resistance_status_handler),
    ROUTE("/api/tester/resistance", HTTP_POST, resistance_action_handler),
    ROUTE("/api/tester/resistance/history", HTTP_GET, resistance_history_handler),
    ROUTE("/api/tester/model", HTTP_POST, model_handler),
    ROUTE("/api/tester/bridge", HTTP_POST, bridge_handler),
    ROUTE("/api/tester/bridge/log", HTTP_GET, bridge_log_handler),
    ROUTE("/api/tester/bridge/test", HTTP_POST, bridge_test_handler),
    ROUTE("/api/tester/db-check", HTTP_GET, db_check_status_handler),
    ROUTE("/api/tester/db-check", HTTP_POST, db_check_action_handler),
};

#define PAGE(var, page_id, page_title, place, ord, name)                                        \
    eng_web_page_t var = {.id = (page_id), .title = (page_title), .placement = (place),          \
                          .order = (ord), .html = name##_html_start,                             \
                          .html_len = static_cast<size_t>(name##_html_end - name##_html_start),  \
                          .js = name##_js_start,                                                 \
                          .js_len = static_cast<size_t>(name##_js_end - name##_js_start),        \
                          .section = SECTION, .settings_group = nullptr, .advanced = false}

constexpr const char *SECTION = "tester";
const eng_web_section_t section = {.id = SECTION, .title = "Tester", .order = 10};

PAGE(battery_page, "battery", "Battery", ENG_WEB_PLACEMENT_TAB, 20, battery);
PAGE(manual_page, "manual", "Manual", ENG_WEB_PLACEMENT_TAB, 30, manual);
PAGE(auto_page, "auto", "Automatic", ENG_WEB_PLACEMENT_TAB, 40, auto);
PAGE(resistance_page, "resistance", "Internal resistance", ENG_WEB_PLACEMENT_TAB, 50, resistance);
PAGE(bridge_page, "bridge", "Bridge log", ENG_WEB_PLACEMENT_TAB, 70, bridge);
PAGE(tester_page, "tester-settings", "EBC tester", ENG_WEB_PLACEMENT_SETTINGS, 0, tester);
PAGE(header_page, "tester-header", "Tester", ENG_WEB_PLACEMENT_HEADER, 0, header);
PAGE(db_check_page, "db-check", "SD database", ENG_WEB_PLACEMENT_SETTINGS, 10, db_check);

esp_err_t tester_web_init()
{
    /* Settings extension: model selection, inside the tester's settings card. */
    tester_page.section = nullptr;
    tester_page.settings_group = "tester";
    header_page.section = nullptr;
    /* Settings card "SD database": integrity check (own card, also in bridge mode). */
    db_check_page.section = nullptr;
    esp_err_t err = eng_i18n_add_catalog("de", tester_de_start, static_cast<size_t>(tester_de_end - tester_de_start));
    if (err == ESP_OK) err = eng_web_register_section(&section);
    /* Top bar: logo, tester model, flash of the dot for every valid frame. */
    if (err == ESP_OK) err = eng_web_register_page(&header_page);
    if (err == ESP_OK) err = eng_web_register_page(&db_check_page);
    for (size_t i = 0; err == ESP_OK && i < ENG_ARRAY_SIZE(routes); ++i) {
        err = eng_web_register_route(&routes[i]);
    }
    return err;
}

/* Pages are registered in start: stored settings are loaded after all init
 * calls, and the bridge setting decides which pages exist. */
esp_err_t tester_web_start()
{
    const bool bridge = eng_settings_get_bool("tester", "bridge");
    eng_web_page_t *const normal[] = {&battery_page, &manual_page, &auto_page, &resistance_page, &tester_page};
    eng_web_page_t *const bridged[] = {&bridge_page, &tester_page};
    const size_t count = bridge ? ENG_ARRAY_SIZE(bridged) : ENG_ARRAY_SIZE(normal);
    for (size_t i = 0; i < count; ++i) {
        eng_web_page_t *page = bridge ? bridged[i] : normal[i];
        const esp_err_t err = eng_web_register_page(page);
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) { /* already registered after a restart of the module */
            ESP_LOGE(TAG, "Cannot register page %s: %s", page->id, esp_err_to_name(err));
            return err;
        }
    }
    return ESP_OK;
}

const char *const tester_web_deps[] = {"web", "i18n", "tester", nullptr};

eng_module_t tester_web_module = {
    .name = "tester_web",
    .title = "Tester web pages",
    .depends = tester_web_deps,
    .init = tester_web_init,
    .start = tester_web_start,
    .stop = nullptr,
    .describe = nullptr,
    .can_disable = false,
    .off_by_default = false,
    .hardware = false,
    .pins = nullptr,
    .next_registered = nullptr,
    .state = ENG_MODULE_REGISTERED,
    .error = ESP_OK,
};
ENG_MODULE_REGISTER(tester_web_module);

} // namespace
} // namespace test_control
