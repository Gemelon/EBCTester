# SPDX-FileCopyrightText: 2026 Thomas Stoll
# SPDX-License-Identifier: Apache-2.0

"""Exercise real SD recovery functions with injected host and mount failures."""

import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
compiler = os.environ.get("CC") or shutil.which("cl") or shutil.which("cc")
if not compiler:
    raise SystemExit("A host C compiler is required.")
source = (root / "external" / "sd-card-manager" / "components" /
          "sd_card_manager" / "sd_card_manager.c").read_text(encoding="utf-8")
header = (root / "external" / "sd-card-manager" / "components" /
          "sd_card_manager" / "include" / "sd_card_manager.h").read_text(encoding="utf-8")
status_type = header[header.index("typedef struct {"):
                     header.index("} sd_card_manager_status_t;") + len("} sd_card_manager_status_t;")]
constants = "\n".join(re.findall(r"^#define CARD_[^\n]+", source, re.M))
recovery = source[source.index("static void mark_card_unavailable"):
                  source.index("static esp_err_t send_error")]
worker = source[source.index("static void poll_card_locked"):
                source.index("static const httpd_uri_t routes")]
access = source[source.index("esp_err_t sd_card_manager_storage_acquire"):]

harness = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <setjmp.h>
typedef int esp_err_t;
typedef uint32_t TickType_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_TIMEOUT 0x107
#define ESP_ERR_INVALID_CRC 0x109
#define ESP_ERR_INVALID_RESPONSE 0x108
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define pdTRUE 1
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define portMAX_DELAY UINT32_MAX
#define SDSPI_DEFAULT_HOST 1
#define SD_MOUNT "/sdcard"
typedef struct { uint32_t opcode; esp_err_t error; } sdmmc_command_t;
typedef struct { int unused; } sdmmc_card_t;
static sdmmc_card_t test_card, *card;
static bool spi_bus_initialized, unmount_failed, present = true, held;
static unsigned retry_delay_ms, mount_calls, unmount_calls, spi_free_calls;
static unsigned command_calls, polls;
static TickType_t now, retry_started;
static int storage_token;
static void *storage_lock = &storage_token;
static esp_err_t transaction_result, command_error, mount_result, unmount_result, spi_result;
static esp_err_t (*card_do_transaction)(int, sdmmc_command_t *);
static jmp_buf worker_exit;
static TickType_t xTaskGetTickCount(void) { return now; }
static bool update_card_detect_locked(void) { assert(held); return present; }
static int xSemaphoreTake(void *lock, TickType_t ticks)
{
    (void)ticks;
    assert(lock == storage_lock);
    if (held) return 0;
    held = true;
    return pdTRUE;
}
static int xSemaphoreGive(void *lock)
{
    assert(lock == storage_lock && held);
    held = false;
    return pdTRUE;
}
static void vTaskDelay(TickType_t ticks)
{
    if (polls-- == 0) longjmp(worker_exit, 1);
    now += ticks;
}
static size_t strlcpy(char *out, const char *in, size_t size)
{
    size_t length = strlen(in);
    snprintf(out, size, "%s", in);
    return length;
}
static esp_err_t esp_vfs_fat_sdcard_unmount(const char *path, sdmmc_card_t *value)
{
    assert(held && value == &test_card && strcmp(path, SD_MOUNT) == 0);
    ++unmount_calls;
    return unmount_result;
}
static esp_err_t spi_bus_free(int slot)
{
    assert(held && slot == SDSPI_DEFAULT_HOST);
    ++spi_free_calls;
    return spi_result;
}
static esp_err_t mock_transaction(int slot, sdmmc_command_t *command)
{
    assert(held && slot == 1);
    ++command_calls;
    command->error = command_error;
    return transaction_result;
}
"""
harness += status_type + "\nstatic sd_card_manager_status_t status;\n" + constants + "\n" + recovery
harness += r"""
static esp_err_t mount_card(void)
{
    assert(held && card == NULL);
    ++mount_calls;
    sdmmc_command_t probe = {0};
    monitored_card_transaction(1, &probe);
    assert(!status.mounted);
    if (mount_result == ESP_OK) {
        card = &test_card;
        status.mounted = true;
    }
    return mount_result;
}
"""
harness += worker + access
harness += r"""
static void run_worker(unsigned count)
{
    polls = count;
    if (setjmp(worker_exit) == 0) retry_mount_task(NULL);
}
static void reset(void)
{
    memset(&status, 0, sizeof(status));
    status.mounted = true;
    status.free_space_known = true;
    status.total_bytes = 4096;
    card = &test_card;
    card_do_transaction = mock_transaction;
    retry_delay_ms = retry_started = now = 0;
    transaction_result = command_error = mount_result = unmount_result = spi_result = ESP_OK;
    command_calls = mount_calls = unmount_calls = spi_free_calls = 0;
    present = true;
    held = spi_bus_initialized = unmount_failed = false;
}
int main(void)
{
    reset();
    assert(sd_card_manager_storage_acquire(0) == ESP_OK);
    transaction_result = ESP_ERR_TIMEOUT;
    sdmmc_command_t command = {17, ESP_OK};
    assert(monitored_card_transaction(1, &command) == ESP_ERR_TIMEOUT);
    assert(!status.mounted && !status.free_space_known && status.total_bytes == 0);
    assert(command_calls == 1 && mount_calls == 0 && unmount_calls == 0);
    TickType_t started = retry_started;
    monitored_card_transaction(1, &command);
    assert(retry_started == started && retry_delay_ms == 1000);
    run_worker(4);
    assert(held && mount_calls == 0 && unmount_calls == 0);
    sd_card_manager_storage_release();
    assert(sd_card_manager_storage_acquire(0) == ESP_ERR_INVALID_STATE);
    assert(!held);
    run_worker(1);
    assert(status.mounted && mount_calls == 1 && unmount_calls == 1);
    assert(retry_delay_ms == 0);
    assert(sd_card_manager_storage_acquire(0) == ESP_OK);
    sd_card_manager_storage_release();

    reset();
    held = true;
    command_error = ESP_ERR_INVALID_CRC;
    assert(monitored_card_transaction(1, &command) == ESP_OK);
    assert(command.error == ESP_ERR_INVALID_CRC && !status.mounted);
    held = false;
    mount_result = ESP_FAIL;
    now = retry_started + retry_delay_ms - 250;
    run_worker(1);
    assert(!status.mounted && card == NULL && mount_calls == 1 && unmount_calls == 1);
    assert(retry_delay_ms == 2000);
    for (unsigned i = 0; i < 6; ++i) {
        unsigned previous = mount_calls;
        now = retry_started + retry_delay_ms - 251;
        run_worker(1);
        assert(mount_calls == previous);
        run_worker(1);
        assert(mount_calls == previous + 1);
    }
    assert(retry_delay_ms == 30000 && unmount_calls == 1);
    mount_result = ESP_OK;
    now = retry_started + retry_delay_ms - 250;
    run_worker(1);
    assert(status.mounted && retry_delay_ms == 0);

    reset();
    held = true;
    transaction_result = ESP_ERR_INVALID_ARG;
    monitored_card_transaction(1, &command);
    assert(status.mounted && retry_delay_ms == 0);
    transaction_result = ESP_ERR_INVALID_RESPONSE;
    now = UINT32_MAX - 100;
    monitored_card_transaction(1, &command);
    assert(!status.mounted);
    held = false;
    run_worker(3);
    assert(mount_calls == 0);
    run_worker(1);
    assert(mount_calls == 1 && status.mounted);

    reset();
    present = false;
    spi_bus_initialized = true;
    spi_result = ESP_FAIL;
    run_worker(1);
    assert(!status.mounted && card == NULL && unmount_calls == 1);
    assert(spi_bus_initialized && mount_calls == 0);
    spi_result = ESP_OK;
    now = retry_started + retry_delay_ms - 250;
    run_worker(1);
    assert(!spi_bus_initialized && spi_free_calls == 2 && unmount_calls == 1);
    present = true;
    run_worker(1);
    assert(status.mounted && mount_calls == 1);

    reset();
    status.mounted = false;
    unmount_result = ESP_FAIL;
    run_worker(1);
    assert(unmount_failed && card == NULL && !status.mounted);
    assert(strstr(status.message, "restart") != NULL);
    now = retry_started + retry_delay_ms - 250;
    run_worker(1);
    assert(unmount_calls == 1 && mount_calls == 0);
    present = false;
    run_worker(1);
    present = true;
    run_worker(1);
    assert(strstr(status.message, "restart") != NULL);
    assert(unmount_calls == 1 && mount_calls == 0);
    puts("SD recovery passed: host/command errors, guarded remount, backoff, "
         "tick wrap, SPI cleanup, reinsertion and failed-unmount safety.");
    return 0;
}
"""

with tempfile.TemporaryDirectory(prefix="ebctester-card-recovery-") as temporary:
    work = Path(temporary)
    test_source = work / "card_recovery.c"
    test_source.write_text(harness, encoding="ascii")
    executable = work / "card_recovery"
    if Path(compiler).name.lower() in ("cl", "cl.exe"):
        executable = executable.with_suffix(".exe")
        command = [compiler, "/nologo", "/std:c11", "/D_CRT_SECURE_NO_WARNINGS",
                   str(test_source), f"/Fe:{executable}"]
    else:
        command = [compiler, "-std=c11", "-Wall", "-Wextra", str(test_source),
                   "-o", str(executable)]
    subprocess.run(command, cwd=work, check=True)
    subprocess.run([str(executable)], cwd=work, check=True)
