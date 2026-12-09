/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Route SQLite heap allocations to PSRAM when available, falling back to
 * internal RAM. Must be called before sqlite3_initialize().
 *
 * @return SQLITE_OK or an SQLite error code.
 */
int sqlite_esp_configure_memory(void);

/**
 * Installs a function that the esp-fatfs VFS calls before every read and
 * write of a database file (NULL removes it). `bytes_read` is the size of a
 * read, 0 for a write. Used to tell a lock watchdog that SQLite is still
 * doing I/O, also inside single long opcodes such as PRAGMA integrity_check,
 * and to estimate the progress of such a check. Must be cheap; called from
 * the task that runs SQLite.
 */
void sqlite_esp_set_io_hook(void (*hook)(size_t bytes_read));

#ifdef __cplusplus
}
#endif
