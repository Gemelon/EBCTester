/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * ebct_state: small run-time state that must survive a restart (selected
 * battery, test plan, manual setpoints, a running plan) as files in the
 * engine's internal memory (eng_storage, /flash/state/<group>/<key>).
 *
 * User settings go through eng_settings; this library is only for state the
 * application keeps for itself. Writes are atomic (temporary file + rename).
 */

#pragma once

#include <stddef.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Largest value stored by this library. */
#define EBCT_STATE_MAX_SIZE 8192

/** Stores `len` bytes under group/key (names: a-z, 0-9, '_', max. 31). */
esp_err_t ebct_state_write(const char *group, const char *key, const void *data, size_t len);

/**
 * Reads a value of exactly `len` bytes. ESP_ERR_NOT_FOUND when missing,
 * ESP_ERR_INVALID_SIZE when the stored size differs.
 */
esp_err_t ebct_state_read(const char *group, const char *key, void *data, size_t len);

/** Stores a NUL-terminated string. */
esp_err_t ebct_state_write_str(const char *group, const char *key, const char *value);

/**
 * Reads a string into a new buffer (free() it). ESP_ERR_NOT_FOUND when
 * missing, ESP_ERR_INVALID_SIZE when longer than `max_len`.
 */
esp_err_t ebct_state_read_str(const char *group, const char *key, size_t max_len, char **out);

/** Removes a value; missing values are not an error. */
esp_err_t ebct_state_erase(const char *group, const char *key);

#ifdef __cplusplus
}
#endif
