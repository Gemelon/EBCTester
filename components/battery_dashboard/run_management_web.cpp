/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 */

#include "run_management.h"
#include "battery_database.h"
#include "test_store.h"
#include "eng_web.h"
#include "eng_core.h"
#include "cJSON.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

extern const unsigned char runs_html_start[] asm("_binary_test_runs_html_start");
extern const unsigned char runs_html_end[] asm("_binary_test_runs_html_end");
extern const unsigned char runs_js_start[] asm("_binary_test_runs_js_start");
extern const unsigned char runs_js_end[] asm("_binary_test_runs_js_end");

namespace {
constexpr const char *TAG = "test_runs";
using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;
constexpr TickType_t TIMEOUT = pdMS_TO_TICKS(10000);

esp_err_t reply(httpd_req_t *req, const char *status, const char *message)
{
    if (status[0] != '2') ESP_LOGW(TAG, "%s %s: %s", status, req->uri, message);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, status[0] == '2' ? "message" : "error", message);
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    const esp_err_t err = eng_web_send_json(req, status, json != nullptr ? json : "{}");
    cJSON_free(json);
    return err;
}

esp_err_t database_error(httpd_req_t *req, esp_err_t err)
{
    return reply(req, err == ESP_ERR_INVALID_STATE || err == ESP_ERR_TIMEOUT ?
                 "503 Service Unavailable" : "500 Internal Server Error",
                 err == ESP_ERR_INVALID_STATE ? "Database not ready. Check the SD card." :
                 err == ESP_ERR_TIMEOUT ? "SD card is busy. Please try again." :
                 "Test run operation failed. See the device log.");
}

int hex(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 :
           c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

bool parameter(const char *query, const char *key, std::string &value)
{
    char encoded[1201];
    const esp_err_t err = httpd_query_key_value(query, key, encoded, sizeof(encoded));
    if (err == ESP_ERR_NOT_FOUND) { value.clear(); return true; }
    if (err != ESP_OK) return false;
    value.clear();
    for (size_t i = 0; encoded[i]; ++i) {
        char c = encoded[i];
        if (c == '%') {
            if (!encoded[i + 1] || !encoded[i + 2]) return false;
            const int high = hex(encoded[i + 1]), low = hex(encoded[i + 2]);
            if (high < 0 || low < 0) return false;
            c = static_cast<char>(high * 16 + low);
            i += 2;
        } else if (c == '+') c = ' ';
        if (c == '\0') return false;
        value += c;
    }
    return true;
}

struct ListContext {
    run_management::Filter filter;
    run_management::Catalog catalog;
};
esp_err_t list_operation(sqlite3 *db, void *context)
{
    auto &args = *static_cast<ListContext *>(context);
    const int result = run_management::list(db, args.filter, args.catalog);
    if (result == SQLITE_OK) return ESP_OK;
    ESP_LOGE(TAG, "Run list failed (%d): %s", result, sqlite3_errmsg(db));
    return ESP_FAIL;
}

esp_err_t list_handler(httpd_req_t *req)
{
    ListContext args;
    char query[1601] = {};
    if (httpd_req_get_url_query_len(req) > 0 &&
        httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK)
        return reply(req, "400 Bad Request", "Invalid test run filters.");
    std::string page;
    if (!parameter(query, "battery", args.filter.battery) || !parameter(query, "status", args.filter.status) ||
        !parameter(query, "from", args.filter.from) || !parameter(query, "until", args.filter.until) ||
        !parameter(query, "search", args.filter.search) || !parameter(query, "page", page))
        return reply(req, "400 Bad Request", "Invalid test run filters.");
    if (!page.empty()) {
        if (page.size() > 7) return reply(req, "400 Bad Request", "Invalid page number.");
        for (char c : page) {
            if (c < '0' || c > '9') return reply(req, "400 Bad Request", "Invalid page number.");
            args.filter.page = args.filter.page * 10 + c - '0';
        }
    }
    if (!run_management::valid_filter(args.filter))
        return reply(req, "400 Bad Request", "Invalid test run filters.");
    const esp_err_t err = battery_database_execute(list_operation, &args, TIMEOUT);
    if (err != ESP_OK) return database_error(req, err);
    Json root(cJSON_CreateObject(), cJSON_Delete);
    if (!root) return database_error(req, ESP_ERR_NO_MEM);
    auto *runs = cJSON_AddArrayToObject(root.get(), "runs");
    auto *batteries = cJSON_AddArrayToObject(root.get(), "batteries");
    const auto recorder = test_store::recorder_status();
    bool ok = runs && batteries && cJSON_AddNumberToObject(root.get(), "total", args.catalog.total) &&
        cJSON_AddNumberToObject(root.get(), "page", args.filter.page) &&
        cJSON_AddNumberToObject(root.get(), "pageSize", run_management::PAGE_SIZE);
    for (const auto &run : args.catalog.runs) {
        Json row(cJSON_CreateObject(), cJSON_Delete);
        ok = ok && row && cJSON_AddStringToObject(row.get(), "id", run.id.c_str()) &&
            cJSON_AddStringToObject(row.get(), "name", run.name.c_str()) &&
            cJSON_AddStringToObject(row.get(), "battery", run.battery.c_str()) &&
            cJSON_AddStringToObject(row.get(), "started", run.started.c_str()) &&
            cJSON_AddStringToObject(row.get(), "plan", run.plan.c_str()) &&
            cJSON_AddStringToObject(row.get(), "status", run.status.c_str()) &&
            cJSON_AddNumberToObject(row.get(), "batteryId", static_cast<double>(run.battery_id)) &&
            cJSON_AddBoolToObject(row.get(), "protected", run.status == "RUNNING" ||
                                  (recorder.active && recorder.run_id == run.id));
        if (!ok || !cJSON_AddItemToArray(runs, row.get())) { ok = false; break; }
        row.release();
    }
    for (const auto &battery : args.catalog.batteries) {
        Json row(cJSON_CreateObject(), cJSON_Delete);
        ok = ok && row && cJSON_AddNumberToObject(row.get(), "id", static_cast<double>(battery.id)) &&
             cJSON_AddStringToObject(row.get(), "label", battery.label.c_str());
        if (!ok || !cJSON_AddItemToArray(batteries, row.get())) { ok = false; break; }
        row.release();
    }
    std::unique_ptr<char, decltype(&cJSON_free)> body(ok ? cJSON_PrintUnformatted(root.get()) : nullptr, cJSON_free);
    if (!body) return database_error(req, ESP_ERR_NO_MEM);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, body.get());
}

struct ChangeContext {
    std::string id, name, active_id;
    bool rename = false;
    int result = SQLITE_OK;
};
esp_err_t change_operation(sqlite3 *db, void *context)
{
    auto &args = *static_cast<ChangeContext *>(context);
    args.result = run_management::change(db, args.id, args.rename ? &args.name : nullptr, args.active_id);
    if (args.result == SQLITE_OK || args.result == run_management::PROTECTED || args.result == SQLITE_NOTFOUND) return ESP_OK;
    ESP_LOGE(TAG, "Run change failed (%d): %s", args.result, sqlite3_errmsg(db));
    return ESP_FAIL;
}

/* ---- Background deletion ------------------------------------------------
 * Deleting a long run removes hundreds of thousands of measurements. Done in
 * one transaction inside the web server task, that blocked the SD card and
 * the whole web UI for many minutes. A worker task now deletes the selected
 * runs one after the other in small transactions (DELETE_CHUNK measurements
 * each) and releases the SD card between them; the page polls the progress. */
constexpr int DELETE_CHUNK = 2000;
constexpr size_t DELETE_MAX_RUNS = 500;
constexpr size_t DELETE_MAX_BODY = 40000;
constexpr int DELETE_RETRIES = 20;
constexpr uint32_t DELETE_TASK_STACK = 10240;

struct DeleteJob {
    bool active = false;
    uint32_t number = 0;
    std::vector<std::string> ids, deleted;
    size_t index = 0, skipped = 0;
    sqlite3_int64 run_rows = 0, run_done = 0, rows = 0;
    std::string error;
};
std::mutex job_mutex;
DeleteJob job;

struct ChunkContext {
    std::string id, active_id;
    bool count = false;
    sqlite3_int64 total = 0;
    int deleted = 0;
    int result = SQLITE_OK;
};

esp_err_t chunk_operation(sqlite3 *db, void *context)
{
    auto &args = *static_cast<ChunkContext *>(context);
    if (args.count) {
        args.result = run_management::count_measurements(db, args.id, args.total);
        if (args.result != SQLITE_OK) {
            ESP_LOGE(TAG, "Counting measurements failed (%d): %s", args.result, sqlite3_errmsg(db));
            return ESP_FAIL;
        }
    }
    args.result = run_management::delete_measurements(db, args.id, args.active_id, DELETE_CHUNK, args.deleted);
    if (args.result == SQLITE_OK || args.result == run_management::PROTECTED || args.result == SQLITE_NOTFOUND) return ESP_OK;
    ESP_LOGE(TAG, "Deleting measurements failed (%d): %s", args.result, sqlite3_errmsg(db));
    return ESP_FAIL;
}

std::string active_run()
{
    const auto recorder = test_store::recorder_status();
    return recorder.active ? recorder.run_id : std::string();
}

/* Waits for the SD card (e.g. while the recorder or the MariaDB backup writes). */
esp_err_t execute(battery_database_operation_t operation, void *context)
{
    esp_err_t err = ESP_FAIL;
    for (int attempt = 0; attempt < DELETE_RETRIES; ++attempt) {
        err = battery_database_execute(operation, context, TIMEOUT);
        if (err != ESP_ERR_TIMEOUT) break;
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    return err;
}

const char *failure_text(esp_err_t err)
{
    return err == ESP_ERR_TIMEOUT ? "SD card is busy. Please try again." :
           err == ESP_ERR_INVALID_STATE ? "Database not ready. Check the SD card." :
           "Test run operation failed. See the device log.";
}

enum class Outcome { DELETED, SKIPPED, FAILED };

Outcome delete_run(const std::string &id, const char *&failure)
{
    for (bool first = true;; first = false) {
        ChunkContext args;
        args.id = id;
        args.active_id = active_run();
        args.count = first;
        const esp_err_t err = execute(chunk_operation, &args);
        if (err != ESP_OK) { failure = failure_text(err); return Outcome::FAILED; }
        {
            std::lock_guard<std::mutex> lock(job_mutex);
            if (first) job.run_rows = args.total;
            job.run_done += args.deleted;
            job.rows += args.deleted;
        }
        if (args.result == run_management::PROTECTED) return Outcome::SKIPPED;
        if (args.result == SQLITE_NOTFOUND) return Outcome::DELETED;
        if (args.deleted < DELETE_CHUNK) break;
        vTaskDelay(pdMS_TO_TICKS(20)); /* let the recorder and the web UI use the SD card */
    }
    /* Measurements are gone: remove segments, results, sync state and the run row. */
    ChangeContext args;
    args.id = id;
    args.active_id = active_run();
    const esp_err_t err = execute(change_operation, &args);
    if (err != ESP_OK) { failure = failure_text(err); return Outcome::FAILED; }
    return args.result == run_management::PROTECTED ? Outcome::SKIPPED : Outcome::DELETED;
}

void delete_task(void *)
{
    for (;;) {
        std::string id;
        {
            std::lock_guard<std::mutex> lock(job_mutex);
            if (job.index >= job.ids.size()) break;
            id = job.ids[job.index];
            job.run_rows = 0;
            job.run_done = 0;
        }
        const char *failure = nullptr;
        const Outcome outcome = delete_run(id, failure);
        std::lock_guard<std::mutex> lock(job_mutex);
        if (outcome == Outcome::FAILED) {
            job.error = failure;
            break;
        }
        if (outcome == Outcome::DELETED) job.deleted.push_back(id); else ++job.skipped;
        ESP_LOGI(TAG, "%s test run %s", outcome == Outcome::DELETED ? "Deleted" : "Skipped running", id.c_str());
        ++job.index;
    }
    {
        std::lock_guard<std::mutex> lock(job_mutex);
        ESP_LOGI(TAG, "Deletion finished: %u deleted, %u skipped, %lld measurements%s%s",
                 static_cast<unsigned>(job.deleted.size()), static_cast<unsigned>(job.skipped),
                 static_cast<long long>(job.rows), job.error.empty() ? "" : ", error: ", job.error.c_str());
        job.active = false;
    }
    vTaskDelete(nullptr);
}

bool valid_id(const std::string &id)
{
    if (id.empty() || id.size() > 63) return false;
    for (char c : id) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '-' || c == '_' || c == '.' || c == ':')) return false;
    }
    return true;
}

esp_err_t send_json(httpd_req_t *req, const cJSON *root)
{
    std::unique_ptr<char, decltype(&cJSON_free)> body(root ? cJSON_PrintUnformatted(root) : nullptr, cJSON_free);
    if (!body) return database_error(req, ESP_ERR_NO_MEM);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, body.get());
}

/* POST {"ids":["..."]} (or {"id":"..."}): starts the background deletion. */
esp_err_t delete_handler(httpd_req_t *req)
{
    if (req->content_len < 1 || req->content_len > DELETE_MAX_BODY)
        return reply(req, "400 Bad Request", "Invalid test run request.");
    std::string body(req->content_len, '\0');
    size_t received = 0;
    while (received < body.size()) {
        const int count = httpd_req_recv(req, body.data() + received, body.size() - received);
        if (count <= 0) return reply(req, "400 Bad Request", "Incomplete test run request.");
        received += static_cast<size_t>(count);
    }
    if (body.find('\0') != std::string::npos || body.find("\\u0000") != std::string::npos)
        return reply(req, "400 Bad Request", "Null characters are not allowed.");
    Json root(cJSON_ParseWithLengthOpts(body.c_str(), body.size() + 1, nullptr, true), cJSON_Delete);
    if (!cJSON_IsObject(root.get()) || cJSON_GetArraySize(root.get()) != 1)
        return reply(req, "400 Bad Request", "Invalid test run request.");
    const cJSON *single = cJSON_GetObjectItemCaseSensitive(root.get(), "id");
    const cJSON *list = cJSON_GetObjectItemCaseSensitive(root.get(), "ids");
    std::vector<std::string> ids;
    if (cJSON_IsString(single) && single->valuestring) {
        ids.emplace_back(single->valuestring);
    } else if (cJSON_IsArray(list)) {
        const cJSON *item = nullptr;
        cJSON_ArrayForEach(item, list) {
            if (!cJSON_IsString(item) || !item->valuestring) return reply(req, "400 Bad Request", "Invalid test run request.");
            if (ids.size() >= DELETE_MAX_RUNS)
                return reply(req, "400 Bad Request", "Too many test runs selected. Delete at most 500 at once.");
            ids.emplace_back(item->valuestring);
        }
    } else {
        return reply(req, "400 Bad Request", "Invalid test run request.");
    }
    if (ids.empty()) return reply(req, "400 Bad Request", "Invalid test run request.");
    std::vector<std::string> unique;
    for (const auto &id : ids) {
        if (!valid_id(id)) return reply(req, "400 Bad Request", "Invalid test run ID.");
        if (std::find(unique.begin(), unique.end(), id) == unique.end()) unique.push_back(id);
    }
    if (!battery_database_is_ready()) return database_error(req, ESP_ERR_INVALID_STATE);
    std::unique_lock<std::mutex> lock(job_mutex);
    if (job.active) {
        lock.unlock();
        return reply(req, "409 Conflict", "Another deletion is still running. Please wait until it has finished.");
    }
    const uint32_t number = job.number + 1;
    job = DeleteJob{};
    job.number = number;
    job.active = true;
    job.ids = std::move(unique);
    const unsigned total = static_cast<unsigned>(job.ids.size());
    lock.unlock();
    if (eng_task_create(delete_task, "run_delete", DELETE_TASK_STACK, nullptr, tskIDLE_PRIORITY + 1, nullptr) != pdPASS) {
        lock.lock();
        job.active = false;
        job.error = "Not enough memory to start the deletion.";
        lock.unlock();
        return reply(req, "503 Service Unavailable", "Not enough memory to start the deletion.");
    }
    ESP_LOGI(TAG, "Deleting %u test run(s) in the background", total);
    return reply(req, "202 Accepted", "Deletion started.");
}

/* GET: progress of the current or last deletion. */
esp_err_t delete_status_handler(httpd_req_t *req)
{
    Json root(cJSON_CreateObject(), cJSON_Delete);
    if (!root) return database_error(req, ESP_ERR_NO_MEM);
    {
        std::lock_guard<std::mutex> lock(job_mutex);
        cJSON *out = root.get();
        cJSON_AddBoolToObject(out, "active", job.active);
        cJSON_AddNumberToObject(out, "job", job.number);
        cJSON_AddNumberToObject(out, "total", static_cast<double>(job.ids.size()));
        cJSON_AddNumberToObject(out, "index", static_cast<double>(job.index));
        cJSON_AddNumberToObject(out, "skipped", static_cast<double>(job.skipped));
        cJSON_AddStringToObject(out, "current", job.active && job.index < job.ids.size() ? job.ids[job.index].c_str() : "");
        cJSON_AddNumberToObject(out, "runRows", static_cast<double>(job.run_rows));
        cJSON_AddNumberToObject(out, "runDone", static_cast<double>(job.run_done));
        cJSON_AddNumberToObject(out, "rows", static_cast<double>(job.rows));
        cJSON_AddStringToObject(out, "error", job.error.c_str());
        cJSON *deleted = cJSON_AddArrayToObject(out, "deleted");
        for (const auto &id : job.deleted) cJSON_AddItemToArray(deleted, cJSON_CreateString(id.c_str()));
    }
    return send_json(req, root.get());
}

esp_err_t change_handler(httpd_req_t *req, bool rename)
{
    if (req->content_len < 1 || req->content_len > 2048)
        return reply(req, "400 Bad Request", "Invalid test run request.");
    std::string body(req->content_len, '\0');
    size_t received = 0;
    while (received < body.size()) {
        const int count = httpd_req_recv(req, body.data() + received, body.size() - received);
        if (count <= 0) return reply(req, "400 Bad Request", "Incomplete test run request.");
        received += static_cast<size_t>(count);
    }
    bool null_escape = false;
    for (size_t i = 0; i + 1 < body.size(); ++i) {
        if (body[i] == '\\') {
            if (body.compare(i, 6, "\\u0000") == 0) null_escape = true;
            ++i;
        }
    }
    if (body.find('\0') != std::string::npos || null_escape)
        return reply(req, "400 Bad Request", "Null characters are not allowed.");
    Json root(cJSON_ParseWithLengthOpts(body.c_str(), body.size() + 1, nullptr, true), cJSON_Delete);
    const cJSON *id = root ? cJSON_GetObjectItemCaseSensitive(root.get(), "id") : nullptr;
    const cJSON *name = root ? cJSON_GetObjectItemCaseSensitive(root.get(), "name") : nullptr;
    ChangeContext args;
    args.rename = rename;
    if (!cJSON_IsObject(root.get()) || !cJSON_IsString(id) || !id->valuestring ||
        cJSON_GetArraySize(root.get()) != (rename ? 2 : 1) ||
        (args.rename && (!cJSON_IsString(name) || !name->valuestring)))
        return reply(req, "400 Bad Request", "Invalid test run request.");
    args.id = id->valuestring;
    if (args.id.empty() || args.id.size() > 63) return reply(req, "400 Bad Request", "Invalid test run ID.");
    for (char c : args.id) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '-' || c == '_' || c == '.' || c == ':'))
            return reply(req, "400 Bad Request", "Invalid test run ID.");
    }
    if (args.rename) {
        args.name = name->valuestring;
        const size_t first = args.name.find_first_not_of(" \t\r\n");
        args.name = first == std::string::npos ? "" :
            args.name.substr(first, args.name.find_last_not_of(" \t\r\n") - first + 1);
        if (!run_management::valid_name(args.name))
            return reply(req, "400 Bad Request", "Name must contain at most 100 characters without control characters.");
    }
    const auto recorder = test_store::recorder_status();
    if (recorder.active) args.active_id = recorder.run_id;
    const esp_err_t err = battery_database_execute(change_operation, &args, TIMEOUT);
    if (err != ESP_OK) return database_error(req, err);
    if (args.result == run_management::PROTECTED) return reply(req, "409 Conflict", "Running test runs cannot be renamed or deleted.");
    if (args.result == SQLITE_NOTFOUND) return reply(req, "404 Not Found", "Test run not found.");
    ESP_LOGI(TAG, "%s test run %s", args.rename ? "Renamed" : "Deleted", args.id.c_str());
    return reply(req, "200 OK", args.rename ? "Test run name saved." :
                 "Test run deleted from the SD card. Existing MariaDB backups are unchanged.");
}

esp_err_t rename_handler(httpd_req_t *req) { return change_handler(req, true); }
#define ROUTE(path, verb, fn) {.uri = (path), .method = (verb), .handler = (fn), .access = ENG_WEB_ACCESS_PROTECTED, .user_ctx = nullptr}
const eng_web_route_t routes[] = {
    ROUTE("/api/test-runs", HTTP_GET, list_handler),
    ROUTE("/api/test-runs/rename", HTTP_POST, rename_handler),
    ROUTE("/api/test-runs/delete", HTTP_POST, delete_handler),
    ROUTE("/api/test-runs/delete-status", HTTP_GET, delete_status_handler),
};
eng_web_page_t page = {
    .id = "test-runs", .title = "Test runs", .placement = ENG_WEB_PLACEMENT_TAB, .order = 60,
    .html = runs_html_start, .html_len = 0, .js = runs_js_start, .js_len = 0,
    .section = "tester", .settings_group = nullptr, .advanced = false,
};
}

esp_err_t run_management_init()
{
    page.html_len = static_cast<size_t>(runs_html_end - runs_html_start);
    page.js_len = static_cast<size_t>(runs_js_end - runs_js_start);
    esp_err_t err = eng_web_register_page(&page);
    for (size_t i = 0; err == ESP_OK && i < sizeof(routes) / sizeof(routes[0]); ++i) {
        err = eng_web_register_route(&routes[i]);
    }
    if (err != ESP_OK) ESP_LOGE(TAG, "Cannot register test run management: %s", esp_err_to_name(err));
    return err;
}
