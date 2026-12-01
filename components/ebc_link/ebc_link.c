/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 */

#include "ebc_link.h"
#include "ebc_model.h"

#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "eng_core.h"
#include "sdkconfig.h"

#define TESTER_UART UART_NUM_1
#define DONGLE_UART UART_NUM_2

static ebc_link_uart_t tester_uart = {.tx_gpio = -1, .rx_gpio = -1, .baud = 9600};
static ebc_link_uart_t dongle_uart = {.tx_gpio = -1, .rx_gpio = -1, .baud = 9600};
static bool dongle_ready;
#define STATUS_FRAME_LENGTH 19
#define COMMAND_FRAME_LENGTH 10
#define FRAME_START 0xFA
#define FRAME_END 0xF8
#define CONNECTION_TIMEOUT_US (5 * 1000 * 1000)
#define CONNECT_RETRY_US (3 * 1000 * 1000)
#define TICK_US (500 * 1000)
/* Bytes arriving later than this start a new log line (a 19-byte frame takes ~20 ms at 9600 baud). */
#define BRIDGE_GAP_US (30 * 1000)

static const char *TAG = "ebc_link";

static SemaphoreHandle_t lock;
static ebc_link_listener_t listener;
static bool connected;
static bool has_frame;
static bool auto_connect;
static bool pending_valid;
static uint8_t pending_command;
static uint16_t pending_params[3];
static ebc_frame_t last_frame;
static uint32_t frames_ok;
static uint32_t frames_bad;
static int64_t last_rx_us;
static int64_t last_bad_rx_us;
static bool last_message_invalid;
static int64_t last_connect_try_us;
static uint8_t active_model;
static bool active_model_valid;
static uint8_t expected_model;
static bool accepting_frames;
static bool model_mismatch;
static bool active_version_known;
static uint16_t active_version;
static ebc_model_detection_t active_detection;
static bool control_enabled;
static bool bridge_active;
static QueueHandle_t bridge_queues[2];
static SemaphoreHandle_t bridge_lock;
static ebc_bridge_log_entry_t *bridge_log_entries;
static uint32_t bridge_next_seq;
static int64_t bridge_last_byte_us;
static ebc_bridge_counters_t bridge_counters[2];
static bool bridge_rx_error[2];

const char *ebc_link_mode_name(uint8_t mode)
{
    switch (mode) {
    case 0x00:
        return "D-CC stopped";
    case 0x01:
        return "D-CP stopped";
    case 0x02:
        return "C-CV stopped";
    case 0x0A:
        return "D-CC active";
    case 0x0B:
        return "D-CP active";
    case 0x0C:
        return "C-CV active";
    case 0x14:
        return "D-CC completed";
    case 0x15:
        return "D-CP completed";
    case 0x16:
        return "C-CV completed";
    default:
        return "unknown";
    }
}

bool ebc_link_mode_is_active(uint8_t mode)
{
    return mode == 0x0A || mode == 0x0B || mode == 0x0C;
}

bool ebc_link_mode_is_idle(uint8_t mode)
{
    return mode == 0x00 || mode == 0x01 || mode == 0x02 || mode == 0x14 || mode == 0x15 || mode == 0x16;
}

static void build_command_frame(uint8_t command, uint16_t p1, uint16_t p2, uint16_t p3,
                                uint8_t frame[COMMAND_FRAME_LENGTH])
{
    const uint8_t bytes[COMMAND_FRAME_LENGTH] = {
        FRAME_START, command,
        (uint8_t)(p1 / 240), (uint8_t)(p1 % 240),
        (uint8_t)(p2 / 240), (uint8_t)(p2 % 240),
        (uint8_t)(p3 / 240), (uint8_t)(p3 % 240),
        0, FRAME_END};
    memcpy(frame, bytes, sizeof(bytes));
    uint8_t checksum = 0;
    for (int i = 1; i <= 7; ++i) {
        checksum ^= frame[i];
    }
    frame[8] = checksum;
}

static void send_frame(uint8_t command, uint16_t p1, uint16_t p2, uint16_t p3)
{
    uint8_t frame[COMMAND_FRAME_LENGTH];
    build_command_frame(command, p1, p2, p3, frame);
    ESP_LOGI(TAG, "Sending command 0x%02X (%u, %u, %u)", command, p1, p2, p3);
    uart_write_bytes(TESTER_UART, frame, sizeof(frame));
}

bool ebc_frame_parse(const uint8_t *buffer, size_t length, ebc_frame_t *frame)
{
    if (buffer == NULL || frame == NULL || length != STATUS_FRAME_LENGTH ||
        buffer[0] != FRAME_START || buffer[18] != FRAME_END) {
        return false;
    }
    uint8_t checksum = 0;
    for (int i = 1; i <= 16; ++i) {
        checksum ^= buffer[i];
    }
    /* EBC-A20 may clear the high nibble of 0xF0..0xFF to avoid frame markers. */
    const bool folded_checksum = (checksum & 0xF0) == 0xF0 &&
                                 buffer[17] == (checksum & 0x0F);
    if (buffer[17] != checksum && !folded_checksum) {
        ESP_LOGW(TAG, "Checksum mismatch: received 0x%02X, calculated 0x%02X",
                 buffer[17], checksum);
        return false;
    }
#define VALUE(i) ((int)buffer[i] * 240 + buffer[(i) + 1])
    memset(frame, 0, sizeof(*frame));
    frame->mode = buffer[1];
    frame->model = (uint8_t)(buffer[16] % 100);
    frame->version_known = frame->mode >= 100;
    if (frame->version_known) {
        frame->firmware_version = (uint16_t)VALUE(10);
    }
    frame->auxiliary = (frame->mode >= 0x64 && frame->mode <= 0x66) ||
                       (frame->mode >= 0x6E && frame->mode <= 0x70);
    if (!frame->auxiliary) {
        const uint8_t high = buffer[6];
        const uint8_t low = buffer[7];
        if ((high & 0xE0) == 0xE0) {
            frame->capacity_ah = ((high & 0x3F) * 240 + low - 0x1C00) / 10.0f;
        } else if (high & 0x80) {
            frame->capacity_ah = ((high & 0x7F) * 240 + low - 0x800) / 100.0f;
        } else {
            frame->capacity_ah = (high * 240 + low) / 1000.0f;
        }
        frame->current_a = VALUE(2) * 0.01f;
        frame->voltage_v = VALUE(4) * 0.001f;
        frame->setpoint_1 = VALUE(10) * 0.01f;
        frame->setpoint_2 = VALUE(12) * 0.01f;
        frame->setpoint_3 = VALUE(14) * 0.01f;
    }
#undef VALUE
    return true;
}

static void handle_frame(const uint8_t *buffer, int64_t now)
{
    ebc_frame_t frame;
    if (!ebc_frame_parse(buffer, STATUS_FRAME_LENGTH, &frame)) {
        xSemaphoreTake(lock, portMAX_DELAY);
        frames_bad++;
        last_bad_rx_us = now;
        last_message_invalid = true;
        xSemaphoreGive(lock);
        return;
    }
    bool model_changed = false;
    xSemaphoreTake(lock, portMAX_DELAY);
    frames_ok++;
    last_rx_us = now;
    last_message_invalid = false;
    if (frame.version_known) {
        active_version = frame.firmware_version;
        active_version_known = true;
    } else if (active_version_known) {
        frame.version_known = true;
        frame.firmware_version = active_version;
    }
    ebc_model_detection_t detection;
    ebc_model_detect(frame.model, active_version_known, active_version, &detection);
    const bool disconnect_requested = pending_valid && pending_command == EBC_CMD_DISCONNECT;
    const bool selected_model_mismatch =
        accepting_frames && detection.status == EBC_MODEL_SUPPORTED &&
        !ebc_model_selection_matches(expected_model, frame.model,
                                     active_version_known, active_version);
    if (disconnect_requested || selected_model_mismatch) {
        const bool was_connected = connected;
        if (!disconnect_requested) {
            active_model = frame.model;
            active_model_valid = true;
            active_detection = detection;
            control_enabled = false;
            model_mismatch = true;
            ESP_LOGE(TAG, "Tester mismatch: selected 0x%02X, received %s (ident 0x%02X); disconnecting",
                     expected_model, detection.name, frame.model);
        }
        connected = false;
        has_frame = false;
        accepting_frames = false;
        pending_valid = false;
        xSemaphoreGive(lock);
        send_frame(EBC_CMD_DISCONNECT, 0, 0, 0);
        if (was_connected && listener.on_connection_lost != NULL) {
            listener.on_connection_lost(listener.context);
        }
        return;
    }
    if (!accepting_frames) {
        xSemaphoreGive(lock);
        return;
    }
    model_changed = !active_model_valid || active_model != frame.model ||
                    active_detection.status != detection.status ||
                    active_detection.version_known != detection.version_known ||
                    active_detection.version != detection.version ||
                    strcmp(active_detection.name, detection.name) != 0;
    if (!connected) {
        connected = true;
        ESP_LOGI(TAG, "Connected to tester (ident 0x%02X)", frame.model);
    }
    if (!active_model_valid || active_model != frame.model) {
        active_model = frame.model;
        active_model_valid = true;
    }
    active_detection = detection;
    control_enabled = detection.status == EBC_MODEL_SUPPORTED &&
                      ebc_model_selection_matches(expected_model, frame.model,
                                                  active_version_known, active_version);
    if (!frame.auxiliary) {
        last_frame = frame;
        has_frame = true;
    }
    xSemaphoreGive(lock);

    if (model_changed) {
        if (detection.status == EBC_MODEL_UNKNOWN) {
            if (detection.version_known) {
                ESP_LOGW(TAG, "Unknown device (ident 0x%02X, firmware V%u.%02u)",
                         detection.ident, detection.version / 100, detection.version % 100);
            } else {
                ESP_LOGW(TAG, "Unknown device (ident 0x%02X, firmware version unknown)",
                         detection.ident);
            }
        } else if (detection.status == EBC_MODEL_UNSUPPORTED) {
            ESP_LOGW(TAG, "Detected %s (ident 0x%02X); controls disabled",
                     detection.name, detection.ident);
        } else {
            ESP_LOGI(TAG, "Detected %s (ident 0x%02X)", detection.name, detection.ident);
        }
        if (detection.status == EBC_MODEL_VERSION_PENDING) {
            ESP_LOGI(TAG, "Tester model variant is pending firmware version detection");
        }
    }

    if (listener.on_frame != NULL) {
        listener.on_frame(&frame, listener.context);
    }

    /* Commands are only sent directly after a valid frame to avoid collisions. */
    xSemaphoreTake(lock, portMAX_DELAY);
    const bool send = pending_valid;
    const uint8_t command = pending_command;
    uint16_t params[3];
    memcpy(params, pending_params, sizeof(params));
    pending_valid = false;
    const bool disconnecting = send && command == EBC_CMD_DISCONNECT;
    if (disconnecting) {
        connected = false;
        has_frame = false;
        accepting_frames = false;
    }
    xSemaphoreGive(lock);
    if (send) {
        send_frame(command, params[0], params[1], params[2]);
    }
    if (disconnecting && listener.on_connection_lost != NULL) {
        listener.on_connection_lost(listener.context);
    }
}

static void bridge_log(int direction, const uint8_t *bytes, int count, uint8_t flags, int64_t now)
{
    xSemaphoreTake(bridge_lock, portMAX_DELAY);
    if ((flags & EBC_BRIDGE_FLAG_INJECTED) == 0) bridge_counters[direction].bytes += (uint32_t)count;
    if ((flags & EBC_BRIDGE_FLAG_WRITE_FAILED) != 0) bridge_counters[direction].write_errors++;
    for (int i = 0; i < count; ++i) {
        ebc_bridge_log_entry_t *entry = bridge_next_seq > 0
            ? &bridge_log_entries[(bridge_next_seq - 1) % EBC_BRIDGE_LOG_CAPACITY] : NULL;
        if (entry == NULL || entry->direction != direction || entry->flags != flags ||
            entry->length == EBC_BRIDGE_LOG_DATA_MAX || bytes[i] == FRAME_START ||
            now - bridge_last_byte_us > BRIDGE_GAP_US) {
            entry = &bridge_log_entries[bridge_next_seq % EBC_BRIDGE_LOG_CAPACITY];
            memset(entry, 0, sizeof(*entry));
            entry->seq = bridge_next_seq++;
            entry->time_us = now;
            entry->direction = (uint8_t)direction;
            entry->flags = flags;
        }
        entry->data[entry->length++] = bytes[i];
        bridge_last_byte_us = now;
    }
    xSemaphoreGive(bridge_lock);
}

static void drain_uart_events(int direction)
{
    uart_event_t event;
    while (xQueueReceive(bridge_queues[direction], &event, 0) == pdTRUE) {
        xSemaphoreTake(bridge_lock, portMAX_DELAY);
        ebc_bridge_counters_t *counters = &bridge_counters[direction];
        switch (event.type) {
        case UART_PARITY_ERR: counters->parity_errors++; bridge_rx_error[direction] = true; break;
        case UART_FRAME_ERR: counters->frame_errors++; bridge_rx_error[direction] = true; break;
        case UART_FIFO_OVF:
        case UART_BUFFER_FULL: counters->overflows++; bridge_rx_error[direction] = true; break;
        case UART_BREAK: counters->breaks++; bridge_rx_error[direction] = true; break;
        default: break;
        }
        xSemaphoreGive(bridge_lock);
    }
}

/* direction 0 reads the tester and writes the dongle, direction 1 the reverse. */
static int forward_bytes(int direction)
{
    const uart_port_t from = direction == EBC_BRIDGE_TESTER_TO_DONGLE ? TESTER_UART : DONGLE_UART;
    const uart_port_t to = direction == EBC_BRIDGE_TESTER_TO_DONGLE ? DONGLE_UART : TESTER_UART;
    uint8_t bytes[256];
    drain_uart_events(direction);
    int count = uart_read_bytes(from, bytes, sizeof(bytes), 0);
    if (count < 0) {
        ESP_LOGE(TAG, "Bridge read failed on UART%d", (int)from);
        return -1;
    }
    if (count == 0) return 0;
    uint8_t flags = 0;
    if (bridge_rx_error[direction]) {
        bridge_rx_error[direction] = false;
        flags |= EBC_BRIDGE_FLAG_RX_ERROR;
    }
    if (uart_write_bytes(to, bytes, count) != count) {
        ESP_LOGE(TAG, "Bridge transfer failed: UART%d to UART%d", (int)from, (int)to);
        flags |= EBC_BRIDGE_FLAG_WRITE_FAILED;
    }
    bridge_log(direction, bytes, count, flags, esp_timer_get_time());
    return count;
}

static void bridge_task(void *arg)
{
    (void)arg;
    for (;;) {
        int replies = forward_bytes(EBC_BRIDGE_TESTER_TO_DONGLE);
        int commands = forward_bytes(EBC_BRIDGE_DONGLE_TO_TESTER);
        if (replies <= 0 && commands <= 0) vTaskDelay(1);
    }
}

bool ebc_link_bridge_active(void)
{
    return bridge_active;
}

size_t ebc_link_bridge_read(uint32_t since, ebc_bridge_log_entry_t *entries, size_t max,
                            ebc_bridge_stats_t *stats)
{
    memset(stats, 0, sizeof(*stats));
    if (!bridge_active) return 0;
    size_t count = 0;
    xSemaphoreTake(bridge_lock, portMAX_DELAY);
    const uint32_t oldest = bridge_next_seq > EBC_BRIDGE_LOG_CAPACITY
        ? bridge_next_seq - EBC_BRIDGE_LOG_CAPACITY : 0;
    for (uint32_t seq = since < oldest ? oldest : since; seq < bridge_next_seq && count < max; ++seq) {
        entries[count++] = bridge_log_entries[seq % EBC_BRIDGE_LOG_CAPACITY];
    }
    stats->active = true;
    stats->oldest_seq = oldest;
    stats->next_seq = bridge_next_seq;
    memcpy(stats->counters, bridge_counters, sizeof(bridge_counters));
    xSemaphoreGive(bridge_lock);
    stats->now_us = esp_timer_get_time();
    const int rx_gpio[2] = {tester_uart.rx_gpio, dongle_ready ? dongle_uart.rx_gpio : -1};
    for (int i = 0; i < 2; ++i) {
        stats->rx_level[i] = rx_gpio[i] >= 0 ? (int8_t)gpio_get_level((gpio_num_t)rx_gpio[i]) : -1;
    }
    return count;
}

esp_err_t ebc_link_bridge_send_test(ebc_bridge_test_t test)
{
    static const char text[] = "EBCTester UART2 test\r\n";
    if (!bridge_active) return ESP_ERR_INVALID_STATE;
    uint8_t frame[COMMAND_FRAME_LENGTH];
    const uint8_t *bytes = frame;
    int count = COMMAND_FRAME_LENGTH;
    uart_port_t port = TESTER_UART;
    int direction = EBC_BRIDGE_DONGLE_TO_TESTER;
    switch (test) {
    case EBC_BRIDGE_TEST_CONNECT:
        build_command_frame(EBC_CMD_CONNECT, 0, 0, 0, frame);
        break;
    case EBC_BRIDGE_TEST_DISCONNECT:
        build_command_frame(EBC_CMD_DISCONNECT, 0, 0, 0, frame);
        break;
    case EBC_BRIDGE_TEST_DONGLE_TEXT:
        bytes = (const uint8_t *)text;
        count = (int)sizeof(text) - 1;
        port = DONGLE_UART;
        direction = EBC_BRIDGE_TESTER_TO_DONGLE;
        break;
    default:
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t flags = EBC_BRIDGE_FLAG_INJECTED;
    if (uart_write_bytes(port, bytes, count) != count) flags |= EBC_BRIDGE_FLAG_WRITE_FAILED;
    bridge_log(direction, bytes, count, flags, esp_timer_get_time());
    ESP_LOGI(TAG, "Bridge test: sent %d bytes on UART%d", count, (int)port);
    return (flags & EBC_BRIDGE_FLAG_WRITE_FAILED) != 0 ? ESP_FAIL : ESP_OK;
}

static void link_task(void *arg)
{
    uint8_t chunk[64];
    uint8_t frame[STATUS_FRAME_LENGTH];
    size_t length = 0;
    bool in_frame = false;
    int64_t last_tick = 0;
    for (;;) {
        const int received = uart_read_bytes(TESTER_UART, chunk, sizeof(chunk), pdMS_TO_TICKS(50));
        const int64_t now = esp_timer_get_time();
        for (int i = 0; i < received; ++i) {
            const uint8_t byte = chunk[i];
            /* A raw XOR checksum may itself equal a frame marker. */
            if (byte == FRAME_START && (!in_frame || length != STATUS_FRAME_LENGTH - 2)) {
                frame[0] = byte;
                length = 1;
                in_frame = true;
                continue;
            }
            if (!in_frame) {
                continue;
            }
            if (length >= STATUS_FRAME_LENGTH) {
                in_frame = false;
                xSemaphoreTake(lock, portMAX_DELAY);
                frames_bad++;
                last_bad_rx_us = now;
                last_message_invalid = true;
                xSemaphoreGive(lock);
                ESP_LOGW(TAG, "Frame too long; discarded");
                continue;
            }
            frame[length++] = byte;
            if (length < STATUS_FRAME_LENGTH &&
                (byte != FRAME_END || length == STATUS_FRAME_LENGTH - 1)) {
                continue;
            }
            in_frame = false;
            if (length != STATUS_FRAME_LENGTH) {
                xSemaphoreTake(lock, portMAX_DELAY);
                frames_bad++;
                last_bad_rx_us = now;
                last_message_invalid = true;
                xSemaphoreGive(lock);
                ESP_LOGW(TAG, "Frame length %u is invalid; discarded", (unsigned)length);
                continue;
            }
            handle_frame(frame, now);
        }

        if (dongle_ready) {
            uart_flush_input(DONGLE_UART);
        }

        bool lost = false;
        bool try_connect = false;
        xSemaphoreTake(lock, portMAX_DELAY);
        if (connected && now - last_rx_us > CONNECTION_TIMEOUT_US) {
            connected = false;
            has_frame = false;
            accepting_frames = false;
            active_version_known = false;
            control_enabled = false;
            if (pending_valid) {
                ESP_LOGW(TAG, "Discarding pending command 0x%02X after connection loss", pending_command);
                pending_valid = false;
            }
            lost = true;
        }
        if (!connected && auto_connect && expected_model != 0 && !model_mismatch &&
            now - last_connect_try_us >= CONNECT_RETRY_US) {
            last_connect_try_us = now;
            accepting_frames = true;
            active_version_known = false;
            active_version = 0;
            try_connect = true;
        }
        xSemaphoreGive(lock);
        if (lost) {
            ESP_LOGW(TAG, "No valid frames received for 5 seconds; connection lost");
            if (listener.on_connection_lost != NULL) {
                listener.on_connection_lost(listener.context);
            }
        }
        if (try_connect) {
            send_frame(EBC_CMD_CONNECT, 0, 0, 0);
        }
        if (now - last_tick >= TICK_US) {
            last_tick = now;
            if (listener.on_tick != NULL) {
                listener.on_tick(listener.context);
            }
        }
    }
}

/* Releases the EBC keypad lock before a planned restart (e.g. after OTA). */
static void shutdown_handler(void)
{
    if (connected) {
        send_frame(EBC_CMD_DISCONNECT, 0, 0, 0);
        uart_wait_tx_done(TESTER_UART, pdMS_TO_TICKS(50));
    }
}

static esp_err_t configure_uart(uart_port_t port, int tx, int rx, int baud, QueueHandle_t *queue)
{
    const uart_config_t config = {
        .baud_rate = baud,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_ODD,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t err = uart_driver_install(port, 1024, 256, queue != NULL ? 32 : 0, queue, 0);
    if (err == ESP_OK) {
        err = uart_param_config(port, &config);
    }
    if (err == ESP_OK) {
        err = uart_set_pin(port, tx, rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "UART%d setup failed: %s", (int)port, esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "UART%d ready: TX=%d RX=%d %d baud 8O1", (int)port, tx, rx, baud);
    return ESP_OK;
}

esp_err_t ebc_link_init(const ebc_link_listener_t *link_listener, bool bridge, const ebc_link_uart_t *tester,
                        const ebc_link_uart_t *dongle)
{
    if (lock != NULL || bridge_active) {
        return ESP_ERR_INVALID_STATE;
    }
    if (tester == NULL || tester->tx_gpio < 0 || tester->rx_gpio < 0) {
        ESP_LOGE(TAG, "Tester UART pins are not set");
        return ESP_ERR_INVALID_ARG;
    }
    const bool with_dongle = dongle != NULL && dongle->tx_gpio >= 0 && dongle->rx_gpio >= 0;
    if (bridge && !with_dongle) {
        ESP_LOGE(TAG, "The dongle bridge needs the dongle UART pins");
        return ESP_ERR_INVALID_ARG;
    }
    tester_uart = *tester;
    if (with_dongle) {
        dongle_uart = *dongle;
    }
    if (link_listener != NULL) {
        listener = *link_listener;
    }
    if (bridge) {
        bridge_log_entries = calloc(EBC_BRIDGE_LOG_CAPACITY, sizeof(*bridge_log_entries));
        bridge_lock = xSemaphoreCreateMutex();
        if (bridge_log_entries == NULL || bridge_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    esp_err_t err = configure_uart(TESTER_UART, tester_uart.tx_gpio, tester_uart.rx_gpio, tester_uart.baud,
                                   bridge ? &bridge_queues[EBC_BRIDGE_TESTER_TO_DONGLE] : NULL);
    if (err == ESP_OK && with_dongle) {
        err = configure_uart(DONGLE_UART, dongle_uart.tx_gpio, dongle_uart.rx_gpio, dongle_uart.baud,
                             bridge ? &bridge_queues[EBC_BRIDGE_DONGLE_TO_TESTER] : NULL);
        dongle_ready = err == ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }
    if (bridge) {
        /* No protocol task, command mutex or shutdown command in passthrough mode. */
        bridge_active = true;
        if (eng_task_create(bridge_task, "ebc_bridge", 4096, NULL, 6, NULL) != pdPASS) {
            bridge_active = false;
            return ESP_ERR_NO_MEM;
        }
        ESP_LOGI(TAG, "Dongle bridge active; PC software owns the tester");
        return ESP_OK;
    }
    lock = xSemaphoreCreateMutex();
    if (lock == NULL) {
        return ESP_ERR_NO_MEM;
    }
    err = esp_register_shutdown_handler(shutdown_handler);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Cannot register shutdown handler: %s", esp_err_to_name(err));
    }
    if (eng_task_create(link_task, "ebc_link", 8192, NULL, 6, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void ebc_link_get_status(ebc_link_status_t *status)
{
    memset(status, 0, sizeof(*status));
    status->last_frame_age_ms = UINT32_MAX;
    status->last_invalid_frame_age_ms = UINT32_MAX;
    if (lock == NULL) {
        return;
    }
    const int64_t now = esp_timer_get_time();
    xSemaphoreTake(lock, portMAX_DELAY);
    status->connected = connected;
    status->has_frame = has_frame;
    status->has_model = active_model_valid;
    status->model = active_model;
    status->expected_model = expected_model;
    status->model_known = active_model_valid && active_detection.known;
    status->model_enabled = active_model_valid && active_detection.enabled;
    status->model_version_known = active_model_valid && active_detection.version_known;
    status->model_version_pending =
        active_model_valid && active_detection.status == EBC_MODEL_VERSION_PENDING;
    status->control_enabled = control_enabled;
    status->firmware_version = active_detection.version;
    status->model_name = active_model_valid ? active_detection.name : NULL;
    status->model_mismatch = model_mismatch;
    status->auto_connect = auto_connect;
    status->command_pending = pending_valid;
    status->frame = last_frame;
    status->frames_ok = frames_ok;
    status->frames_bad = frames_bad;
    status->last_frame_age_ms = last_rx_us > 0 ? (uint32_t)((now - last_rx_us) / 1000) : UINT32_MAX;
    status->last_invalid_frame_age_ms = last_bad_rx_us > 0 ? (uint32_t)((now - last_bad_rx_us) / 1000) : UINT32_MAX;
    status->last_message_invalid = last_message_invalid;
    xSemaphoreGive(lock);
}

void ebc_link_set_expected_model(uint8_t model)
{
    if (lock == NULL) {
        return;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    if (expected_model != model) {
        expected_model = model;
        model_mismatch = false;
        active_version_known = false;
        active_version = 0;
        control_enabled = false;
        memset(&active_detection, 0, sizeof(active_detection));
        accepting_frames = false;
        active_model_valid = false;
        has_frame = false;
        if (connected) {
            pending_valid = true;
            pending_command = EBC_CMD_DISCONNECT;
            memset(pending_params, 0, sizeof(pending_params));
        }
    }
    xSemaphoreGive(lock);
}

esp_err_t ebc_link_queue_command(uint8_t command, uint16_t p1, uint16_t p2, uint16_t p3)
{
    if (bridge_active) return ESP_ERR_INVALID_STATE;
    if (lock == NULL || p1 > EBC_PARAM_MAX || p2 > EBC_PARAM_MAX || p3 > EBC_PARAM_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    /* Stop and disconnect are safety commands and replace any pending command. */
    const bool priority = command == EBC_CMD_STOP || command == EBC_CMD_DISCONNECT;
    esp_err_t err = ESP_OK;
    xSemaphoreTake(lock, portMAX_DELAY);
    if (!connected || !accepting_frames || model_mismatch ||
        (!priority && !control_enabled) || (pending_valid && !priority)) {
        err = ESP_ERR_INVALID_STATE;
    } else {
        pending_valid = true;
        pending_command = command;
        pending_params[0] = p1;
        pending_params[1] = p2;
        pending_params[2] = p3;
    }
    xSemaphoreGive(lock);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Command 0x%02X queued for the next valid EBC frame", command);
    }
    return err;
}

esp_err_t ebc_link_connect(void)
{
    if (lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    if (expected_model == 0) {
        xSemaphoreGive(lock);
        return ESP_ERR_INVALID_STATE;
    }
    const bool already = connected;
    if (!already) {
        model_mismatch = false;
        accepting_frames = true;
        active_version_known = false;
        active_version = 0;
        control_enabled = false;
        active_model_valid = false;
    }
    last_connect_try_us = esp_timer_get_time();
    xSemaphoreGive(lock);
    if (!already) {
        send_frame(EBC_CMD_CONNECT, 0, 0, 0);
    }
    return ESP_OK;
}

esp_err_t ebc_link_disconnect(void)
{
    if (lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    auto_connect = false;
    const bool is_connected = connected;
    if (!is_connected) {
        accepting_frames = false;
        pending_valid = false;
    }
    xSemaphoreGive(lock);
    if (is_connected) {
        return ebc_link_queue_command(EBC_CMD_DISCONNECT, 0, 0, 0);
    }
    send_frame(EBC_CMD_DISCONNECT, 0, 0, 0);
    return ESP_OK;
}

void ebc_link_set_auto_connect(bool enabled)
{
    if (lock == NULL) {
        return;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    auto_connect = enabled;
    xSemaphoreGive(lock);
}
