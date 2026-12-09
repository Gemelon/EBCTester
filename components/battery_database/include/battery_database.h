/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sqlite3.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Runs while the shared SD-card lock is held; the connection is closed afterwards. */
typedef esp_err_t (*battery_database_operation_t)(sqlite3 *database, void *context);

/* Starts the background task that opens, creates and validates the SD database. */
esp_err_t battery_database_init(void);
bool battery_database_is_ready(void);
/* Serializes all SQLite access; returns ESP_ERR_INVALID_STATE until the database is ready. */
esp_err_t battery_database_execute(battery_database_operation_t operation, void *context,
                                   TickType_t timeout_ticks);

/* ---- integrity check ------------------------------------------------------
 * Runs PRAGMA integrity_check over the whole database in its own task. It
 * holds the SD card for the whole time (minutes on a large database), so it
 * only starts when nothing else uses the database. Messages are English
 * texts that the web interface translates. */

typedef enum {
    BATTERY_DB_CHECK_NONE,      /* never checked */
    BATTERY_DB_CHECK_RUNNING,
    BATTERY_DB_CHECK_OK,
    BATTERY_DB_CHECK_DAMAGED,   /* problems found, see message */
    BATTERY_DB_CHECK_CANCELLED,
    BATTERY_DB_CHECK_FAILED,    /* could not run, see message */
} battery_database_check_state_t;

typedef struct {
    battery_database_check_state_t state;
    /* Estimate from the bytes read (0-100); 100 only when finished. */
    uint8_t percent;
    uint32_t elapsed_s;      /* running: so far; finished: total duration */
    uint32_t problems;       /* number of problem lines reported (max. 100) */
    int64_t finished_at;     /* UTC seconds of the last finished check, 0 = none */
    uint32_t database_size;  /* bytes */
    char message[256];
} battery_database_check_status_t;

/*
 * Optional application guard: returns NULL when a check may start now, or an
 * English reason ("A test is running."). Called before every start; must not
 * block. The database itself refuses while a database job (MariaDB) runs or
 * the SD card is busy.
 */
typedef const char *(*battery_database_check_guard_t)(void);
void battery_database_set_check_guard(battery_database_check_guard_t guard);

/* NULL when a check could start now, otherwise the English reason. Never blocks. */
const char *battery_database_check_blocked_reason(void);
/* Starts the check. On refusal returns ESP_ERR_INVALID_STATE and sets *reason. */
esp_err_t battery_database_check_start(const char **reason);
/* Asks a running check to stop; it ends within about a second. */
void battery_database_check_cancel(void);
bool battery_database_check_running(void);
void battery_database_get_check_status(battery_database_check_status_t *status);

/*
 * Long database jobs of other modules (e.g. a MariaDB transfer) announce
 * themselves so no check starts in between. begin() returns false while a
 * check runs; then the job must not run now. Every successful begin() needs
 * exactly one end().
 */
bool battery_database_job_begin(void);
void battery_database_job_end(void);

#ifdef __cplusplus
}
#endif
