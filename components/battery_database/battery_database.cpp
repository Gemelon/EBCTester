/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 */

#include "battery_database.h"
#include "eng_core.h"
#include "eng_storage.h"

#include <atomic>
#include <mutex>
#include <string>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <sqlite3.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "ebct_state.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "sqlite_esp.h"

extern const char schema_sql_start[] asm("_binary_schema_sql_start");
extern const char schema_sql_end[] asm("_binary_schema_sql_end");
extern const char resistance_schema_start[] asm("_binary_resistance_schema_sql_start");
extern const char run_management_schema_start[] asm("_binary_run_management_schema_sql_start");

static const char *TAG = "battery_database";
static constexpr TickType_t SD_LOCK_TIMEOUT = pdMS_TO_TICKS(1000);
static constexpr TickType_t RETRY_INTERVAL = pdMS_TO_TICKS(2000);
static constexpr UBaseType_t DATABASE_TASK_PRIORITY = tskIDLE_PRIORITY + 1;
static constexpr char DATABASE_FILE_NAME[] = "/ebc_a20.db";
static std::atomic<bool> database_ready{false};
static constexpr size_t MOUNT_POINT_MAX = 32;
static char mount_point[MOUNT_POINT_MAX];
static TaskHandle_t worker_task;

/* Tell the storage lock watchdog that SQLite is still working, so only a truly
 * stuck SD access leads to a restart. report_progress runs every
 * PROGRESS_STEPS virtual-machine steps (long CPU-bound queries),
 * report_io before every file read and write in the VFS (also inside single
 * long opcodes such as PRAGMA integrity_check). */
static constexpr int PROGRESS_STEPS = 20000;

/* Integrity check state (see battery_database.h). check_mutex guards
 * check_status, check_guard, active_jobs and check_loaded. */
static std::mutex check_mutex;
static battery_database_check_status_t check_status;
static battery_database_check_guard_t check_guard;
static int active_jobs;
static bool check_loaded;
static std::atomic<bool> check_active{false};
static std::atomic<bool> check_cancel_requested{false};
static std::atomic<uint32_t> check_bytes_read{0};
static TaskHandle_t volatile check_task_handle;
static int64_t check_started_us;

static void report_io(size_t bytes_read)
{
    eng_storage_keepalive(ENG_STORAGE_SD);
    if (bytes_read != 0 && check_active.load(std::memory_order_relaxed) &&
        xTaskGetCurrentTaskHandle() == check_task_handle) {
        check_bytes_read.fetch_add(static_cast<uint32_t>(bytes_read), std::memory_order_relaxed);
    }
}

static int report_progress(void *arg)
{
    (void)arg;
    eng_storage_keepalive(ENG_STORAGE_SD);
    return 0;
}

static void log_heap_state(const char *stage)
{
    ESP_LOGW(TAG,
             "Heap after %s: internal free=%u largest=%u, PSRAM free=%u largest=%u",
             stage,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
}

static void log_database_file_state(const char *database_path, const char *stage)
{
    if (LOG_LOCAL_LEVEL < ESP_LOG_DEBUG || esp_log_level_get(TAG) < ESP_LOG_DEBUG) {
        return;
    }
    unsigned char header[24];
    size_t bytes_read = 0;
    struct stat file_stat = {};
    int fd = open(database_path, O_RDONLY);
    if (fd < 0 || fstat(fd, &file_stat) != 0) {
        ESP_LOGE(TAG, "Cannot inspect database after %s (errno %d)", stage, errno);
        if (fd >= 0) {
            close(fd);
        }
        return;
    }
    while (bytes_read < sizeof(header)) {
        ssize_t result = read(fd, header + bytes_read, sizeof(header) - bytes_read);
        if (result > 0) {
            bytes_read += (size_t)result;
        } else if (result < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
    close(fd);

    char header_hex[sizeof(header) * 3 + 1] = {};
    size_t hex_length = 0;
    for (size_t i = 0; i < bytes_read; ++i) {
        int written = snprintf(header_hex + hex_length, sizeof(header_hex) - hex_length,
                               "%02X%s", header[i], i + 1 < bytes_read ? " " : "");
        if (written < 0 || (size_t)written >= sizeof(header_hex) - hex_length) {
            break;
        }
        hex_length += (size_t)written;
    }
    ESP_LOGD(TAG, "Database state after %s: size=%" PRId64 ", header[%u]=%s",
             stage, (int64_t)file_stat.st_size, (unsigned)bytes_read,
             bytes_read > 0 ? header_hex : "<empty>");
}

static esp_err_t preserve_invalid_database_file(const char *database_path)
{
    static const char sqlite_header[] = "SQLite format 3";
    char header[sizeof(sqlite_header)] = {0};
    int fd = open(database_path, O_RDONLY);
    if (fd < 0) {
        if (errno == ENOENT) {
            return ESP_OK;
        }
        ESP_LOGE(TAG, "Cannot inspect database file (errno %d)", errno);
        return ESP_FAIL;
    }

    size_t bytes_read = 0;
    while (bytes_read < sizeof(header)) {
        ssize_t result = read(fd, header + bytes_read, sizeof(header) - bytes_read);
        if (result > 0) {
            bytes_read += (size_t)result;
        } else if (result < 0 && errno == EINTR) {
            continue;
        } else if (result == 0) {
            break;
        } else {
            int saved_errno = errno;
            close(fd);
            ESP_LOGE(TAG, "Cannot read database header (errno %d)", saved_errno);
            return ESP_FAIL;
        }
    }

    int close_result = close(fd);
    if (close_result != 0) {
        ESP_LOGE(TAG, "Cannot close database header check (errno %d)", errno);
        return ESP_FAIL;
    }
    if (bytes_read == sizeof(header) &&
        memcmp(header, sqlite_header, sizeof(sqlite_header) - 1) == 0 &&
        header[sizeof(sqlite_header) - 1] == '\0') {
        return ESP_OK;
    }

    char preserved_path[MOUNT_POINT_MAX +
                        sizeof("/ebc_a20.db.invalid-00000000")];
    int path_length = snprintf(preserved_path, sizeof(preserved_path),
                               "%s.invalid-%08" PRIx32, database_path, esp_random());
    if (path_length <= 0 || (size_t)path_length >= sizeof(preserved_path)) {
        ESP_LOGE(TAG, "Cannot create a safe archive path for invalid database");
        return ESP_ERR_INVALID_SIZE;
    }
    if (rename(database_path, preserved_path) != 0) {
        ESP_LOGE(TAG, "Cannot preserve invalid database file (errno %d)", errno);
        return ESP_FAIL;
    }
    ESP_LOGW(TAG, "Preserved file without a valid SQLite header as %s", preserved_path);
    return ESP_OK;
}

static int read_schema_version(sqlite3 *database, int *schema_version)
{
    sqlite3_stmt *statement = NULL;
    int result = sqlite3_prepare_v2(
        database,
        "SELECT schema_version FROM ebc_schema_metadata WHERE singleton = 1;",
        -1, &statement, NULL);
    if (result == SQLITE_OK) {
        result = sqlite3_step(statement);
        if (result == SQLITE_ROW) {
            *schema_version = sqlite3_column_int(statement, 0);
            result = SQLITE_OK;
        } else if (result == SQLITE_DONE) {
            result = SQLITE_CORRUPT;
        }
    }
    sqlite3_finalize(statement);
    return result;
}

static int count_user_tables(sqlite3 *database, int *table_count)
{
    sqlite3_stmt *statement = NULL;
    int result = sqlite3_prepare_v2(
        database, "SELECT COUNT(*) FROM sqlite_master WHERE type = 'table';",
        -1, &statement, NULL);
    if (result == SQLITE_OK) {
        result = sqlite3_step(statement);
        if (result == SQLITE_ROW) {
            *table_count = sqlite3_column_int(statement, 0);
            result = SQLITE_OK;
        }
    }
    sqlite3_finalize(statement);
    return result;
}

static int validate_schema(sqlite3 *database)
{
    static const char *const expected_objects[] = {
        "ebc_test_plan",
        "ebc_test_plan_step",
        "ebc_battery",
        "ebc_test_run",
        "ebc_run_segment",
        "ebc_measurement",
        "ebc_schema_metadata",
        "ebc_measurement_view",
        "ebc_resistance_result",
        "ebc_resistance_result_view",
    };
    sqlite3_stmt *statement = NULL;
    int result = sqlite3_prepare_v2(
        database,
        "SELECT COUNT(*) FROM sqlite_master WHERE name IN ("
        "'ebc_test_plan', 'ebc_test_plan_step', 'ebc_battery', "
        "'ebc_test_run', 'ebc_run_segment', 'ebc_measurement', "
        "'ebc_schema_metadata', 'ebc_measurement_view', "
        "'ebc_resistance_result', 'ebc_resistance_result_view');",
        -1, &statement, NULL);
    if (result == SQLITE_OK) {
        result = sqlite3_step(statement);
        if (result == SQLITE_ROW) {
            int found = sqlite3_column_int(statement, 0);
            result = found == sizeof(expected_objects) / sizeof(expected_objects[0])
                         ? SQLITE_OK
                         : SQLITE_SCHEMA;
        }
    }
    sqlite3_finalize(statement);
    return result;
}

static esp_err_t initialize_database_locked(void)
{
    ESP_LOGI(TAG, "Opening SQLite database on mounted SD card");
    char database_path[MOUNT_POINT_MAX + sizeof(DATABASE_FILE_NAME)];
    int path_length = snprintf(database_path, sizeof(database_path), "%s%s",
                               mount_point, DATABASE_FILE_NAME);
    if (path_length <= 0 || (size_t)path_length >= sizeof(database_path)) {
        ESP_LOGE(TAG, "Database path exceeds buffer");
        return ESP_ERR_INVALID_SIZE;
    }
    esp_err_t preserve_err = preserve_invalid_database_file(database_path);
    if (preserve_err != ESP_OK) {
        return preserve_err;
    }

    sqlite3 *database = NULL;
    sqlite3_vfs *vfs = sqlite3_vfs_find("esp-fatfs");
    if (vfs == NULL || vfs->iVersion < 1) {
        ESP_LOGE(TAG, "The esp-fatfs SQLite VFS is unavailable or invalid");
        return ESP_ERR_INVALID_STATE;
    }
    ESP_LOGI(TAG, "Using SQLite VFS %s (version %d)", vfs->zName, vfs->iVersion);
    int result = sqlite3_open_v2(database_path, &database,
                                 SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
                                 vfs->zName);
    if (result != SQLITE_OK) {
        ESP_LOGE(TAG, "Cannot open %s: %s", database_path,
                 database != NULL ? sqlite3_errmsg(database) : sqlite3_errstr(result));
        if (database != NULL) {
            sqlite3_close(database);
        }
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "SQLite database opened");
    sqlite3_progress_handler(database, PROGRESS_STEPS, report_progress, NULL);
    log_database_file_state(database_path, "open");
    char *error = NULL;
    const char *setup_sql =
        "PRAGMA journal_mode=DELETE;"
        "PRAGMA synchronous=FULL;"
        "PRAGMA foreign_keys=ON;"
        "PRAGMA busy_timeout=5000;";
    result = sqlite3_exec(database, setup_sql, NULL, NULL, &error);
    if (result != SQLITE_OK) {
        ESP_LOGE(TAG, "SQLite configuration failed (%d): %s",
                 result, error != NULL ? error : sqlite3_errmsg(database));
    }
    log_database_file_state(database_path, "configuration");
    int table_count = 0;
    if (result == SQLITE_OK) {
        result = count_user_tables(database, &table_count);
        if (result != SQLITE_OK) {
            ESP_LOGE(TAG, "Cannot inspect SQLite tables (%d): %s",
                     result, sqlite3_errmsg(database));
            log_database_file_state(database_path, "table inspection failure");
        }
    }
    int schema_version = 0;
    if (result == SQLITE_OK && table_count != 0) {
        result = read_schema_version(database, &schema_version);
        if (result != SQLITE_OK) {
            ESP_LOGE(TAG, "Cannot read schema version (%d): %s",
                     result, sqlite3_errmsg(database));
        }
    }
    if (result == SQLITE_OK && schema_version > 3) {
        ESP_LOGE(TAG, "Database schema version %d is newer than supported version 3",
                 schema_version);
        result = SQLITE_ERROR;
    }
    if (result == SQLITE_OK && table_count == 0) {
        ESP_LOGI(TAG, "Creating initial SQLite schema");
        result = sqlite3_exec(database, "BEGIN IMMEDIATE;", NULL, NULL, &error);
        if (result == SQLITE_OK) {
            result = sqlite3_exec(database, schema_sql_start, NULL, NULL, &error);
            if (result != SQLITE_OK) {
                ESP_LOGE(TAG, "Cannot create SQLite schema (%d): %s",
                         result, error != NULL ? error : sqlite3_errmsg(database));
            }
        }
        if (result == SQLITE_OK) {
            result = sqlite3_exec(database, "COMMIT;", NULL, NULL, &error);
        }
        if (result != SQLITE_OK) {
            sqlite3_exec(database, "ROLLBACK;", NULL, NULL, NULL);
        }
    } else if (result == SQLITE_OK && schema_version != 1 && schema_version != 2 && schema_version != 3) {
        ESP_LOGE(TAG, "Unsupported database schema version %d", schema_version);
        result = SQLITE_ERROR;
    }
    if (result == SQLITE_OK && schema_version < 2) {
        ESP_LOGI(TAG, "Migrating SQLite schema to version 2 (DCIR results)");
        result = sqlite3_exec(database, "BEGIN IMMEDIATE;", NULL, NULL, &error);
        if (result == SQLITE_OK) {
            result = sqlite3_exec(database, resistance_schema_start, NULL, NULL, &error);
        }
        if (result == SQLITE_OK) {
            result = sqlite3_exec(database, "COMMIT;", NULL, NULL, &error);
        }
        if (result != SQLITE_OK) {
            ESP_LOGE(TAG, "DCIR migration failed: %s", error != NULL ? error : sqlite3_errmsg(database));
            sqlite3_exec(database, "ROLLBACK;", NULL, NULL, NULL);
        }
        if (result == SQLITE_OK) schema_version = 2;
    }
    if (result == SQLITE_OK && schema_version < 3) {
        ESP_LOGI(TAG, "Migrating SQLite schema to version 3 (test run names)");
        result = sqlite3_exec(database, "BEGIN IMMEDIATE;", NULL, NULL, &error);
        if (result == SQLITE_OK) {
            result = sqlite3_exec(database, run_management_schema_start, NULL, NULL, &error);
        }
        if (result == SQLITE_OK) {
            result = sqlite3_exec(database, "COMMIT;", NULL, NULL, &error);
        }
        if (result != SQLITE_OK) {
            ESP_LOGE(TAG, "Test run migration failed: %s", error != NULL ? error : sqlite3_errmsg(database));
            sqlite3_exec(database, "ROLLBACK;", NULL, NULL, NULL);
        }
    }
    if (result == SQLITE_OK) {
        result = validate_schema(database);
        if (result == SQLITE_OK) {
            sqlite3_stmt *columns = NULL;
            result = sqlite3_prepare_v2(database, "SELECT display_name FROM ebc_test_run LIMIT 0;",
                                        -1, &columns, NULL);
            sqlite3_finalize(columns);
        }
        if (result != SQLITE_OK) {
            ESP_LOGE(TAG, "SQLite schema validation failed: %s",
                     sqlite3_errmsg(database));
        }
    }
#if CONFIG_BATTERY_DB_STARTUP_INTEGRITY_CHECK
    /* Reads the whole file under the SD lock: minutes on a large database. */
    if (result == SQLITE_OK) {
        ESP_LOGI(TAG, "Running integrity check (can take long on a large database)");
        sqlite3_stmt *integrity = NULL;
        result = sqlite3_prepare_v2(database, "PRAGMA integrity_check;", -1,
                                    &integrity, NULL);
        if (result != SQLITE_OK) {
            ESP_LOGE(TAG, "Cannot prepare integrity check (%d): %s",
                     result, sqlite3_errmsg(database));
        }
        if (result == SQLITE_OK) {
            int step_result = sqlite3_step(integrity);
            const unsigned char *integrity_result =
                step_result == SQLITE_ROW ? sqlite3_column_text(integrity, 0) : NULL;
            if (integrity_result == NULL ||
                sqlite3_stricmp((const char *)integrity_result, "ok") != 0) {
                ESP_LOGE(TAG, "SQLite integrity check failed: %s",
                         integrity_result != NULL ? (const char *)integrity_result :
                                                    sqlite3_errmsg(database));
                result = step_result == SQLITE_ROW ? SQLITE_CORRUPT : step_result;
            } else if (sqlite3_step(integrity) != SQLITE_DONE) {
                ESP_LOGE(TAG, "SQLite integrity check returned unexpected extra results");
                result = SQLITE_CORRUPT;
            }
        }
        sqlite3_finalize(integrity);
    }
#else
    ESP_LOGI(TAG, "Startup integrity check disabled (CONFIG_BATTERY_DB_STARTUP_INTEGRITY_CHECK)");
#endif

    if (result != SQLITE_OK) {
        ESP_LOGE(TAG, "Cannot initialize database (SQLite result %d): %s",
                 result,
                 error != NULL ? error : sqlite3_errmsg(database));
        if ((result & 0xFF) == SQLITE_NOMEM) {
            log_heap_state("SQLite out-of-memory");
        }
        sqlite3_free(error);
        sqlite3_close(database);
        return ESP_FAIL;
    }
    sqlite3_free(error);
    result = sqlite3_close(database);
    if (result != SQLITE_OK) {
        ESP_LOGE(TAG, "Cannot close database cleanly: %s", sqlite3_errstr(result));
        return ESP_FAIL;
    }
    return ESP_OK;
}

static void database_worker(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "Initializing SQLite library");
    int sqlite_result = sqlite_esp_configure_memory();
    if (sqlite_result != SQLITE_OK) {
        ESP_LOGW(TAG, "Cannot install PSRAM-aware SQLite allocator: %s",
                 sqlite3_errstr(sqlite_result));
    }
    sqlite_result = sqlite3_initialize();
    if (sqlite_result != SQLITE_OK) {
        ESP_LOGE(TAG, "SQLite library initialization failed: %s",
                 sqlite3_errstr(sqlite_result));
        vTaskDelete(NULL);
    }
    ESP_LOGI(TAG, "SQLite library initialized");
    sqlite_esp_set_io_hook(report_io);

    /* Opens (or creates) the database whenever a card is mounted: at start
     * and after a card was removed and inserted again. */
    for (;;) {
        if (!database_ready.load() && eng_storage_is_mounted(ENG_STORAGE_SD)) {
            esp_err_t err = eng_storage_acquire(ENG_STORAGE_SD, SD_LOCK_TIMEOUT);
            if (err == ESP_OK) {
                err = initialize_database_locked();
                eng_storage_release(ENG_STORAGE_SD);
                eng_storage_notify_changed(ENG_STORAGE_SD);
                if (err == ESP_OK) {
                    database_ready.store(true);
                    ESP_LOGI(TAG, "SQLite database is ready on the SD card");
                } else {
                    ESP_LOGE(TAG, "Database initialization failed: %s", esp_err_to_name(err));
                    /* Wait for the next mount (another card) before retrying. */
                    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
                    continue;
                }
            }
        }
        ulTaskNotifyTake(pdTRUE, RETRY_INTERVAL);
    }
}

static void on_storage_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    if (data == NULL || *static_cast<const eng_storage_medium_t *>(data) != ENG_STORAGE_SD) {
        return;
    }
    if (id == ENG_STORAGE_EVENT_MOUNTED || id == ENG_STORAGE_EVENT_UNMOUNTED ||
        id == ENG_STORAGE_EVENT_FORMATTED) {
        database_ready.store(false);
        if (worker_task != NULL) {
            xTaskNotifyGive(worker_task);
        }
    }
}

bool battery_database_is_ready(void)
{
    return database_ready.load();
}

esp_err_t battery_database_execute(battery_database_operation_t operation, void *context,
                                   TickType_t timeout_ticks)
{
    if (operation == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!database_ready.load()) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = eng_storage_acquire(ENG_STORAGE_SD, timeout_ticks);
    if (err != ESP_OK) {
        return err;
    }
    char database_path[MOUNT_POINT_MAX + sizeof(DATABASE_FILE_NAME)];
    snprintf(database_path, sizeof(database_path), "%s%s",
             mount_point, DATABASE_FILE_NAME);
    sqlite3 *database = NULL;
    int result = sqlite3_open_v2(database_path, &database, SQLITE_OPEN_READWRITE, "esp-fatfs");
    if (result == SQLITE_OK) {
        sqlite3_progress_handler(database, PROGRESS_STEPS, report_progress, NULL);
        result = sqlite3_exec(database, "PRAGMA foreign_keys=ON;PRAGMA busy_timeout=5000;",
                              NULL, NULL, NULL);
    }
    if (result != SQLITE_OK) {
        ESP_LOGE(TAG, "Cannot open database for operation (%d): %s", result,
                 database != NULL ? sqlite3_errmsg(database) : sqlite3_errstr(result));
        if ((result & 0xFF) == SQLITE_NOMEM) {
            log_heap_state("SQLite open");
        }
        sqlite3_close(database);
        eng_storage_release(ENG_STORAGE_SD);
        return ESP_FAIL;
    }
    err = operation(database, context);
    result = sqlite3_close(database);
    if (result != SQLITE_OK) {
        ESP_LOGE(TAG, "Cannot close database after operation: %s", sqlite3_errstr(result));
        if (err == ESP_OK) {
            err = ESP_FAIL;
        }
    }
    eng_storage_release(ENG_STORAGE_SD);
    eng_storage_notify_changed(ENG_STORAGE_SD);
    return err;
}

esp_err_t battery_database_init(void)
{
    if (worker_task != NULL) {
        return ESP_OK;
    }
    strlcpy(mount_point, eng_storage_root(ENG_STORAGE_SD), sizeof(mount_point));
    esp_err_t err = esp_event_handler_register(ENG_STORAGE_EVENT, ESP_EVENT_ANY_ID, on_storage_event, NULL);
    if (err != ESP_OK) {
        return err;
    }
    if (eng_task_create(database_worker, "battery_db", 8192, NULL, DATABASE_TASK_PRIORITY,
                        &worker_task) != pdPASS) {
        ESP_LOGE(TAG, "Cannot create database task");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

/* ---- integrity check ---------------------------------------------------- */

static constexpr char CHECK_STATE_GROUP[] = "database";
static constexpr char CHECK_STATE_KEY[] = "check";
static constexpr uint8_t CHECK_STATE_VERSION = 1;
/* PRAGMA integrity_check(N) stops after N problems. */
static constexpr int CHECK_MAX_PROBLEMS = 100;
/* Progress callback interval during the check (SQLite steps); also the cancel latency. */
static constexpr int CHECK_PROGRESS_STEPS = 1000;
static constexpr uint32_t CHECK_TASK_STACK = 8192;

/* Result of the last finished check, kept in internal storage (ebct_state). */
struct StoredCheck {
    uint8_t version;
    uint8_t state;
    uint8_t reserved[2];
    uint32_t elapsed_s;
    uint32_t problems;
    uint32_t database_size;
    int64_t finished_at;
    char message[sizeof(battery_database_check_status_t::message)];
};

struct CheckResult {
    int sqlite_result;
    bool ok;
    uint32_t problems;
    std::string text;
};

/* Caller holds check_mutex. */
static void load_last_check_locked(void)
{
    if (check_loaded) {
        return;
    }
    check_loaded = true;
    StoredCheck stored = {};
    if (ebct_state_read(CHECK_STATE_GROUP, CHECK_STATE_KEY, &stored, sizeof(stored)) != ESP_OK ||
        stored.version != CHECK_STATE_VERSION || stored.state == BATTERY_DB_CHECK_RUNNING ||
        stored.state > BATTERY_DB_CHECK_FAILED) {
        return;
    }
    stored.message[sizeof(stored.message) - 1] = '\0';
    check_status.state = static_cast<battery_database_check_state_t>(stored.state);
    check_status.percent = stored.state == BATTERY_DB_CHECK_OK || stored.state == BATTERY_DB_CHECK_DAMAGED ? 100 : 0;
    check_status.elapsed_s = stored.elapsed_s;
    check_status.problems = stored.problems;
    check_status.database_size = stored.database_size;
    check_status.finished_at = stored.finished_at;
    strlcpy(check_status.message, stored.message, sizeof(check_status.message));
}

/* Caller holds check_mutex. */
static void store_last_check_locked(void)
{
    StoredCheck stored = {};
    stored.version = CHECK_STATE_VERSION;
    stored.state = static_cast<uint8_t>(check_status.state);
    stored.elapsed_s = check_status.elapsed_s;
    stored.problems = check_status.problems;
    stored.database_size = check_status.database_size;
    stored.finished_at = check_status.finished_at;
    strlcpy(stored.message, check_status.message, sizeof(stored.message));
    const esp_err_t err = ebct_state_write(CHECK_STATE_GROUP, CHECK_STATE_KEY, &stored, sizeof(stored));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Cannot store the check result: %s", esp_err_to_name(err));
    }
}

/* Caller holds check_mutex. `probe_sd` briefly takes the SD lock to see
 * whether a file transfer or a format is running. */
static const char *blocked_reason_locked(bool probe_sd)
{
    if (check_active.load()) {
        return "A database check is already running.";
    }
    if (!database_ready.load()) {
        return "The database is not ready. Check the SD card.";
    }
    if (active_jobs > 0) {
        return "A MariaDB transfer is running. Try again when it has finished.";
    }
    if (check_guard != NULL) {
        const char *reason = check_guard();
        if (reason != NULL) {
            return reason;
        }
    }
    if (probe_sd) {
        if (eng_storage_acquire(ENG_STORAGE_SD, pdMS_TO_TICKS(300)) != ESP_OK) {
            return "The SD card is busy (file transfer or formatting). Try again later.";
        }
        eng_storage_release(ENG_STORAGE_SD);
    }
    return NULL;
}

static int check_progress(void *arg)
{
    (void)arg;
    eng_storage_keepalive(ENG_STORAGE_SD);
    return check_cancel_requested.load() ? 1 : 0; /* non-zero interrupts the check */
}

/* Runs under the SD lock (battery_database_execute). */
static esp_err_t check_operation(sqlite3 *database, void *context)
{
    CheckResult &result = *static_cast<CheckResult *>(context);
    sqlite3_progress_handler(database, CHECK_PROGRESS_STEPS, check_progress, NULL);
    char sql[40];
    snprintf(sql, sizeof(sql), "PRAGMA integrity_check(%d);", CHECK_MAX_PROBLEMS);
    sqlite3_stmt *statement = NULL;
    int rc = sqlite3_prepare_v2(database, sql, -1, &statement, NULL);
    while (rc == SQLITE_OK || rc == SQLITE_ROW) {
        rc = sqlite3_step(statement);
        if (rc != SQLITE_ROW) {
            break;
        }
        const char *line = reinterpret_cast<const char *>(sqlite3_column_text(statement, 0));
        if (line == NULL) {
            continue;
        }
        if (result.problems == 0 && !result.ok && sqlite3_stricmp(line, "ok") == 0) {
            result.ok = true;
            continue;
        }
        result.ok = false;
        ++result.problems;
        ESP_LOGW(TAG, "Integrity check: %s", line);
        if (result.text.size() < sizeof(battery_database_check_status_t::message) - 1) {
            if (!result.text.empty()) {
                result.text += "; ";
            }
            result.text += line;
        }
    }
    if (rc != SQLITE_DONE && rc != SQLITE_INTERRUPT) {
        ESP_LOGE(TAG, "Integrity check stopped (%d): %s", rc, sqlite3_errmsg(database));
    }
    sqlite3_finalize(statement);
    sqlite3_progress_handler(database, 0, NULL, NULL);
    result.sqlite_result = rc;
    return ESP_OK;
}

static void check_task(void *arg)
{
    (void)arg;
    check_task_handle = xTaskGetCurrentTaskHandle();
    CheckResult result = {SQLITE_OK, false, 0, std::string()};
    const esp_err_t err = battery_database_execute(check_operation, &result, pdMS_TO_TICKS(5000));
    {
        std::lock_guard<std::mutex> lock(check_mutex);
        battery_database_check_status_t &s = check_status;
        s.elapsed_s = static_cast<uint32_t>((esp_timer_get_time() - check_started_us) / 1000000);
        s.problems = result.problems;
        const char *message = NULL;
        if (err == ESP_ERR_TIMEOUT) {
            s.state = BATTERY_DB_CHECK_FAILED;
            message = "The SD card is busy. Try again later.";
        } else if (err == ESP_ERR_INVALID_STATE) {
            s.state = BATTERY_DB_CHECK_FAILED;
            message = "The database is not ready. Check the SD card.";
        } else if (err != ESP_OK) {
            s.state = BATTERY_DB_CHECK_FAILED;
            message = "The database could not be opened. See the device log.";
        } else if (result.sqlite_result == SQLITE_INTERRUPT || check_cancel_requested.load()) {
            s.state = BATTERY_DB_CHECK_CANCELLED;
            message = "The check was cancelled.";
        } else if (result.sqlite_result != SQLITE_DONE) {
            s.state = BATTERY_DB_CHECK_FAILED;
            message = "The check stopped with an SQLite error. See the device log.";
        } else if (result.ok && result.problems == 0) {
            s.state = BATTERY_DB_CHECK_OK;
            message = "No problems found.";
        } else {
            s.state = BATTERY_DB_CHECK_DAMAGED;
        }
        if (message != NULL) {
            strlcpy(s.message, message, sizeof(s.message));
        } else {
            strlcpy(s.message, result.text.c_str(), sizeof(s.message));
        }
        if (s.state == BATTERY_DB_CHECK_OK || s.state == BATTERY_DB_CHECK_DAMAGED) {
            s.percent = 100;
        }
        const time_t now = time(NULL);
        s.finished_at = now > 1600000000 ? static_cast<int64_t>(now) : 0;
        store_last_check_locked();
        ESP_LOGI(TAG, "Integrity check finished after %" PRIu32 " s: state %d, %" PRIu32 " problems",
                 s.elapsed_s, static_cast<int>(s.state), s.problems);
        check_task_handle = NULL;
        check_active.store(false);
    }
    vTaskDelete(NULL);
}

extern "C" void battery_database_set_check_guard(battery_database_check_guard_t guard)
{
    std::lock_guard<std::mutex> lock(check_mutex);
    check_guard = guard;
}

extern "C" const char *battery_database_check_blocked_reason(void)
{
    std::lock_guard<std::mutex> lock(check_mutex);
    return blocked_reason_locked(false);
}

extern "C" esp_err_t battery_database_check_start(const char **reason)
{
    std::lock_guard<std::mutex> lock(check_mutex);
    load_last_check_locked();
    const char *blocked = blocked_reason_locked(true);
    if (blocked != NULL) {
        if (reason != NULL) {
            *reason = blocked;
        }
        return ESP_ERR_INVALID_STATE;
    }
    char database_path[MOUNT_POINT_MAX + sizeof(DATABASE_FILE_NAME)];
    snprintf(database_path, sizeof(database_path), "%s%s", mount_point, DATABASE_FILE_NAME);
    struct stat file_stat = {};
    const uint32_t size = stat(database_path, &file_stat) == 0 ? static_cast<uint32_t>(file_stat.st_size) : 0;

    check_cancel_requested.store(false);
    check_bytes_read.store(0);
    check_active.store(true);
    check_started_us = esp_timer_get_time();
    check_status.state = BATTERY_DB_CHECK_RUNNING;
    check_status.percent = 0;
    check_status.elapsed_s = 0;
    check_status.problems = 0;
    check_status.database_size = size;
    check_status.message[0] = '\0';
    TaskHandle_t handle = NULL;
    if (eng_task_create(check_task, "db_check", CHECK_TASK_STACK, NULL, DATABASE_TASK_PRIORITY, &handle) != pdPASS) {
        check_active.store(false);
        check_status.state = BATTERY_DB_CHECK_FAILED;
        strlcpy(check_status.message, "Not enough memory to start the check.", sizeof(check_status.message));
        if (reason != NULL) {
            *reason = "Not enough memory to start the check.";
        }
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "Integrity check started (%" PRIu32 " bytes)", size);
    return ESP_OK;
}

extern "C" void battery_database_check_cancel(void)
{
    if (check_active.load()) {
        check_cancel_requested.store(true);
        ESP_LOGI(TAG, "Integrity check: cancel requested");
    }
}

extern "C" bool battery_database_check_running(void)
{
    return check_active.load();
}

extern "C" void battery_database_get_check_status(battery_database_check_status_t *status)
{
    if (status == NULL) {
        return;
    }
    std::lock_guard<std::mutex> lock(check_mutex);
    load_last_check_locked();
    *status = check_status;
    if (check_active.load()) {
        status->state = BATTERY_DB_CHECK_RUNNING;
        status->elapsed_s = static_cast<uint32_t>((esp_timer_get_time() - check_started_us) / 1000000);
        if (status->database_size > 0) {
            const uint64_t percent = static_cast<uint64_t>(check_bytes_read.load()) * 100u / status->database_size;
            status->percent = static_cast<uint8_t>(percent > 99 ? 99 : percent);
        }
    }
}

extern "C" bool battery_database_job_begin(void)
{
    std::lock_guard<std::mutex> lock(check_mutex);
    if (check_active.load()) {
        return false;
    }
    ++active_jobs;
    return true;
}

extern "C" void battery_database_job_end(void)
{
    std::lock_guard<std::mutex> lock(check_mutex);
    if (active_jobs > 0) {
        --active_jobs;
    }
}
