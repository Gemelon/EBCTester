/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 */

#include "ebct_state.h"

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "eng_storage.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"

static const char *TAG = "ebct_state";
static const TickType_t LOCK_TIMEOUT = pdMS_TO_TICKS(2000);

static bool name_valid(const char *name)
{
    if (name == NULL || name[0] == '\0' || strlen(name) > 31) {
        return false;
    }
    for (const char *c = name; *c; ++c) {
        if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '_')) {
            return false;
        }
    }
    return true;
}

static esp_err_t build_path(const char *group, const char *key, char *dir, size_t dir_len, char *file,
                            size_t file_len)
{
    if (!name_valid(group) || !name_valid(key)) {
        return ESP_ERR_INVALID_ARG;
    }
    char rel[80];
    snprintf(rel, sizeof(rel), "state/%s", group);
    esp_err_t err = eng_storage_path(ENG_STORAGE_FLASH, rel, dir, dir_len);
    if (err == ESP_OK) {
        snprintf(rel, sizeof(rel), "state/%s/%s", group, key);
        err = eng_storage_path(ENG_STORAGE_FLASH, rel, file, file_len);
    }
    return err;
}

static void make_dirs(const char *dir)
{
    char parent[160];
    strlcpy(parent, dir, sizeof(parent));
    char *slash = strrchr(parent, '/');
    if (slash != NULL && slash != parent) {
        *slash = '\0';
        mkdir(parent, 0775); /* ".../state" */
    }
    mkdir(dir, 0775);
}

esp_err_t ebct_state_write(const char *group, const char *key, const void *data, size_t len)
{
    if ((data == NULL && len > 0) || len > EBCT_STATE_MAX_SIZE) {
        return ESP_ERR_INVALID_ARG;
    }
    char dir[160];
    char file[200];
    char temp[210];
    esp_err_t err = build_path(group, key, dir, sizeof(dir), file, sizeof(file));
    if (err != ESP_OK) {
        return err;
    }
    snprintf(temp, sizeof(temp), "%s.tmp", file);
    err = eng_storage_acquire(ENG_STORAGE_FLASH, LOCK_TIMEOUT);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Internal memory unavailable; %s/%s not saved", group, key);
        return err;
    }
    make_dirs(dir);
    FILE *f = fopen(temp, "wb");
    if (f == NULL) {
        err = ESP_FAIL;
    } else {
        const bool ok = (len == 0 || fwrite(data, 1, len, f) == len);
        const bool closed = fclose(f) == 0;
        if (!ok || !closed) {
            err = ESP_FAIL;
        } else if (rename(temp, file) != 0) {
            /* Some file systems refuse to replace an existing file. */
            unlink(file);
            err = rename(temp, file) == 0 ? ESP_OK : ESP_FAIL;
        }
    }
    if (err != ESP_OK) {
        unlink(temp);
        ESP_LOGE(TAG, "Cannot save %s/%s (errno %d)", group, key, errno);
    }
    eng_storage_release(ENG_STORAGE_FLASH);
    eng_storage_notify_changed(ENG_STORAGE_FLASH);
    return err;
}

static esp_err_t read_file(const char *group, const char *key, size_t max_len, void **out, size_t *out_len,
                           bool add_nul)
{
    char dir[160];
    char file[200];
    esp_err_t err = build_path(group, key, dir, sizeof(dir), file, sizeof(file));
    if (err != ESP_OK) {
        return err;
    }
    err = eng_storage_acquire(ENG_STORAGE_FLASH, LOCK_TIMEOUT);
    if (err != ESP_OK) {
        return err;
    }
    struct stat st;
    FILE *f = NULL;
    if (stat(file, &st) != 0) {
        err = ESP_ERR_NOT_FOUND;
    } else if ((size_t)st.st_size > max_len) {
        err = ESP_ERR_INVALID_SIZE;
    } else if ((f = fopen(file, "rb")) == NULL) {
        err = ESP_FAIL;
    } else {
        const size_t size = (size_t)st.st_size;
        char *buf = malloc(size + (add_nul ? 1 : 0) + 1);
        if (buf == NULL) {
            err = ESP_ERR_NO_MEM;
        } else if (fread(buf, 1, size, f) != size) {
            free(buf);
            err = ESP_FAIL;
        } else {
            buf[size] = '\0';
            *out = buf;
            *out_len = size;
        }
        fclose(f);
    }
    eng_storage_release(ENG_STORAGE_FLASH);
    return err;
}

esp_err_t ebct_state_read(const char *group, const char *key, void *data, size_t len)
{
    void *buf = NULL;
    size_t size = 0;
    esp_err_t err = read_file(group, key, EBCT_STATE_MAX_SIZE, &buf, &size, false);
    if (err != ESP_OK) {
        return err;
    }
    if (size != len) {
        err = ESP_ERR_INVALID_SIZE;
    } else {
        memcpy(data, buf, len);
    }
    free(buf);
    return err;
}

esp_err_t ebct_state_write_str(const char *group, const char *key, const char *value)
{
    return ebct_state_write(group, key, value != NULL ? value : "", value != NULL ? strlen(value) : 0);
}

esp_err_t ebct_state_read_str(const char *group, const char *key, size_t max_len, char **out)
{
    size_t size = 0;
    return read_file(group, key, max_len, (void **)out, &size, true);
}

esp_err_t ebct_state_erase(const char *group, const char *key)
{
    char dir[160];
    char file[200];
    esp_err_t err = build_path(group, key, dir, sizeof(dir), file, sizeof(file));
    if (err != ESP_OK) {
        return err;
    }
    err = eng_storage_acquire(ENG_STORAGE_FLASH, LOCK_TIMEOUT);
    if (err != ESP_OK) {
        return err;
    }
    unlink(file);
    eng_storage_release(ENG_STORAGE_FLASH);
    eng_storage_notify_changed(ENG_STORAGE_FLASH);
    return ESP_OK;
}
