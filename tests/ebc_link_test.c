/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 */

#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "ebc_link.h"
#include "ebc_model.h"
#include "ebc_config.h"

#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define portMAX_DELAY 0
#define pdMS_TO_TICKS(value) (value)
#define pdPASS 1
#define UART_NUM_1 1
#define UART_NUM_2 2
#define UART_DATA_8_BITS 8
#define UART_PARITY_ODD 1
#define UART_STOP_BITS_1 1
#define UART_HW_FLOWCTRL_DISABLE 0
#define UART_SCLK_DEFAULT 0
#define UART_PIN_NO_CHANGE -1
static ebc_config_t mock_config;
static bool mock_config_active = true;
const ebc_config_t *ebc_config_get(void) { return &mock_config; }
bool ebc_config_is_active(void) { return mock_config_active; }

typedef int uart_port_t;
typedef int gpio_num_t;
static int gpio_get_level(gpio_num_t gpio) { return gpio == 9 ? 0 : 1; }
typedef void *SemaphoreHandle_t;
typedef void *QueueHandle_t;
typedef enum {
    UART_DATA, UART_BREAK, UART_BUFFER_FULL, UART_FIFO_OVF, UART_FRAME_ERR, UART_PARITY_ERR
} uart_event_type_t;
typedef struct {
    uart_event_type_t type;
    size_t size;
} uart_event_t;
#define pdTRUE 1
static intptr_t parity_error_port;
static int xQueueReceive(QueueHandle_t queue, void *item, int wait)
{
    (void)wait;
    if (parity_error_port == 0 || (intptr_t)queue != parity_error_port) return 0;
    ((uart_event_t *)item)->type = UART_PARITY_ERR;
    parity_error_port = 0;
    return pdTRUE;
}
typedef struct {
    int baud_rate, data_bits, parity, stop_bits, flow_ctrl, source_clk;
} uart_config_t;

static int64_t clock_us;
static unsigned sent_count, frame_count, lost_count, ticks;
static uint8_t sent_command;
static uint8_t last_received_model;
static jmp_buf task_exit;
static int reads_remaining;
static const uint8_t *uart_input;
static size_t uart_input_length, uart_input_offset, uart_chunk_size;
static int64_t uart_read_advance_us;
static void (*created_task)(void *);
static bool testing_bridge;
static const uint8_t bridge_input[2][4] = {{0xFA, 0, 0xF8, 0xFF}, {0, 0xFA, 0xFF, 0xF8}};
static unsigned bridge_writes[2];
static const uint8_t *injected_bytes;
static size_t injected_length;
static void vTaskDelay(int ticks_to_wait) { (void)ticks_to_wait; }

static SemaphoreHandle_t xSemaphoreCreateMutex(void) { return (void *)1; }
static void xSemaphoreTake(SemaphoreHandle_t mutex, int wait) { (void)mutex; (void)wait; }
static void xSemaphoreGive(SemaphoreHandle_t mutex) { (void)mutex; }
static int xTaskCreate(void (*task)(void *), const char *name, int size, void *arg, int priority, void *handle)
{
    created_task = task;
    (void)name; (void)size; (void)arg; (void)priority; (void)handle;
    return pdPASS;
}
static int uart_write_bytes(int port, const void *data, size_t size)
{
    if (testing_bridge) {
        if (injected_bytes != NULL) {
            assert(size == injected_length && memcmp(data, injected_bytes, size) == 0);
            bridge_writes[port - 1]++;
            return (int)size;
        }
        assert(size == 4 && memcmp(data, bridge_input[2 - port], size) == 0);
        bridge_writes[port - 1]++;
        return (int)size;
    }
    assert(size == 10);
    sent_count++;
    sent_command = ((const uint8_t *)data)[1];
    return (int)size;
}
static int uart_read_bytes(int port, void *data, size_t size, int wait)
{
    (void)port; (void)wait;
    if (reads_remaining-- == 0) longjmp(task_exit, 1);
    if (testing_bridge) {
        assert(size >= 4);
        memcpy(data, bridge_input[port - 1], 4);
        return 4;
    }
    clock_us += uart_read_advance_us;
    size_t count = uart_input_length - uart_input_offset;
    if (count > size) count = size;
    if (count > uart_chunk_size) count = uart_chunk_size;
    if (count > 0) {
        memcpy(data, uart_input + uart_input_offset, count);
        uart_input_offset += count;
    }
    return (int)count;
}
static void uart_flush_input(int port) { (void)port; }
static void uart_wait_tx_done(int port, int wait) { (void)port; (void)wait; }
static esp_err_t uart_driver_install(int port, int rx, int tx, int queue, void *handle, int flags)
{
    (void)port; (void)rx; (void)tx; (void)queue; (void)flags;
    if (handle != NULL) *(void **)handle = (void *)(intptr_t)port;
    return ESP_OK;
}
static esp_err_t uart_param_config(int port, const uart_config_t *config)
{
    (void)port; (void)config; return ESP_OK;
}
static esp_err_t uart_set_pin(int port, int tx, int rx, int rts, int cts)
{
    (void)port; (void)tx; (void)rx; (void)rts; (void)cts; return ESP_OK;
}
static esp_err_t esp_register_shutdown_handler(void (*handler)(void)) { (void)handler; return ESP_OK; }
static int64_t esp_timer_get_time(void) { return clock_us; }

#include "../components/ebc_link/ebc_link.c"

static void received_frame(const ebc_frame_t *frame, void *context)
{
    (void)context;
    last_received_model = frame->model;
    frame_count++;
}
static void connection_lost(void *context) { (void)context; lost_count++; }
static void tick(void *context) { (void)context; ticks++; }

static void receive(uint8_t model, uint8_t mode, bool valid_checksum)
{
    uint8_t frame[19] = {0xFA, 0};
    frame[1] = mode;
    frame[16] = model;
    for (int i = 1; i <= 16; ++i) frame[17] ^= frame[i];
    if (!valid_checksum) frame[17] ^= 1;
    frame[18] = 0xF8;
    handle_frame(frame, clock_us);
}

static void receive_version(uint8_t ident, uint16_t version)
{
    uint8_t frame[19] = {0xFA, 0x66};
    frame[10] = (uint8_t)(version / 240);
    frame[11] = (uint8_t)(version % 240);
    frame[16] = ident;
    for (int i = 1; i <= 16; ++i) frame[17] ^= frame[i];
    frame[18] = 0xF8;
    handle_frame(frame, clock_us);
}

static void test_real_status_frames(void)
{
    static const uint8_t a20[] = {
        0xFA, 0x66, 0x00, 0x00, 0x08, 0x88, 0x00, 0x14, 0x00, 0x00,
        0x01, 0x3E, 0x0C, 0x8F, 0x09, 0x05, 0x09, 0x4B, 0xF8};
    static const uint8_t a50l[] = {
        0xFA, 0x66, 0x00, 0x00, 0x08, 0x88, 0x00, 0x14, 0x00, 0x00,
        0x01, 0x47, 0x0C, 0x8F, 0x09, 0x05, 0x0A, 0x31, 0xF8};
    static const uint8_t a40l[] = {
        0xFA, 0x66, 0x00, 0x00, 0x08, 0x88, 0x00, 0x14, 0x00, 0x00,
        0x01, 0x3E, 0x0C, 0x8F, 0x09, 0x05, 0x0A, 0x48, 0xF8};
    static const uint8_t a10h[] = {
        0xFA, 0x66, 0x00, 0x00, 0x08, 0x88, 0x00, 0x14, 0x00, 0x00,
        0x01, 0x3E, 0x0C, 0x8F, 0x09, 0x05, 0x06, 0x44, 0xF8};
    static const uint8_t no_version[] = {
        0xFA, 0x0C, 0x00, 0x00, 0x02, 0x1E, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x0A, 0x01, 0x3C, 0x00, 0x0A, 0x09, 0x24, 0xF8};
    const uint8_t *frames[] = {a20, a50l, a40l, a10h, no_version};
    const uint16_t versions[] = {302, 311, 302, 302, 0};
    const uint8_t idents[] = {9, 10, 10, 6, 9};
    const char *names[] = {"EBC-A20", "EBC-A50L", "EBC-A40L", "EBC-A10H", "EBC-A20"};
    for (size_t index = 0; index < sizeof(frames) / sizeof(frames[0]); ++index) {
        ebc_frame_t frame;
        assert(ebc_frame_parse(frames[index], 19, &frame));
        assert(frame.model == idents[index]);
        assert(frame.version_known == (index != 4));
        if (index != 4) assert(frame.firmware_version == versions[index]);
        ebc_model_detection_t detection;
        ebc_model_detect(frame.model, frame.version_known, frame.firmware_version, &detection);
        assert(strcmp(detection.name, names[index]) == 0);
        if (index == 3) {
            assert(detection.status == EBC_MODEL_UNSUPPORTED && !detection.enabled);
        }
    }

    ebc_model_detection_t detection;
    ebc_model_detect(10, false, 0, &detection);
    assert(detection.status == EBC_MODEL_VERSION_PENDING);
    assert(strcmp(detection.name, "EBC-A40L/A50L (Version unknown)") == 0);
    assert(detection.limits.max_charge_voltage_v == 5 &&
           detection.limits.max_discharge_voltage_v == 5);
    assert(ebc_model_selection_matches(0x10, 10, true, 302));
    assert(!ebc_model_selection_matches(0x10, 10, true, 311));
    assert(ebc_model_selection_matches(10, 10, true, 311));
    assert(!ebc_model_selection_matches(10, 10, true, 302));
    assert(ebc_model_selection_matches(0x10, 10, false, 0));
    static const struct {
        uint8_t ident;
        uint16_t version;
        const char *name;
    } variants[] = {
        {5, 302, "EBC-A05+"}, {5, 301, "EBC-A05"},
        {6, 310, "EBC-A10+"}, {6, 311, "EBC-A10H"},
        {9, 311, "EBC-A20+"}, {20, 310, "EBD-M10"},
        {20, 311, "EBD-A10H"}, {25, 310, "EBD-M03+"},
        {25, 315, "EBD-M05"}, {25, 311, "EBD-M03"},
        {38, 310, "EBD-A100L"}, {38, 311, "EBC-A100L"},
        {38, 312, "EBD-A100"},
    };
    for (size_t index = 0; index < sizeof(variants) / sizeof(variants[0]); ++index) {
        ebc_model_detect(variants[index].ident, true, variants[index].version, &detection);
        assert(strcmp(detection.name, variants[index].name) == 0);
        assert(!detection.enabled);
    }

    uint8_t unknown[19] = {0xFA, 0x0C};
    unknown[16] = 0x63;
    for (int i = 1; i <= 16; ++i) unknown[17] ^= unknown[i];
    unknown[18] = 0xF8;
    ebc_frame_t frame;
    assert(ebc_frame_parse(unknown, sizeof(unknown), &frame));
    ebc_model_detect(frame.model, frame.version_known, frame.firmware_version, &detection);
    assert(frame.model == 99 && detection.status == EBC_MODEL_UNKNOWN);
    assert(ebc_frame_parse(a20, sizeof(a20), &frame));
    unknown[17] ^= 1;
    assert(!ebc_frame_parse(unknown, sizeof(unknown), &frame));
}

static void checksum_frame(uint8_t checksum, uint8_t wire_checksum, uint8_t frame[19])
{
    memset(frame, 0, 19);
    frame[0] = 0xFA;
    frame[1] = 0x0C;
    frame[16] = 0x09;
    uint8_t value = checksum ^ frame[1] ^ frame[16];
    if (value >= 0xF0) {
        frame[2] = 0x80;
        value ^= 0x80;
    }
    frame[3] = value;
    frame[17] = wire_checksum;
    frame[18] = 0xF8;
}

static void test_checksum_variants(void)
{
    for (unsigned checksum = 0; checksum <= 255; ++checksum) {
        for (unsigned wire = 0; wire <= 255; ++wire) {
            uint8_t bytes[19];
            checksum_frame((uint8_t)checksum, (uint8_t)wire, bytes);
            ebc_frame_t frame;
            const bool valid = wire == checksum ||
                               (checksum >= 0xF0 && wire == (checksum & 0x0F));
            assert(ebc_frame_parse(bytes, sizeof(bytes), &frame) == valid);
            if (valid) {
                assert(frame.mode == 0x0C && frame.model == 9 && !frame.auxiliary);
                assert(frame.current_a == (bytes[2] * 240 + bytes[3]) * 0.01f);
            }
        }
    }
}

static ebc_link_status_t status(void)
{
    ebc_link_status_t result;
    ebc_link_get_status(&result);
    return result;
}

static void run_iteration(void)
{
    uart_input = NULL;
    uart_input_length = uart_input_offset = 0;
    uart_read_advance_us = 0;
    reads_remaining = 1;
    if (setjmp(task_exit) == 0) link_task(NULL);
}

static void test_uart_checksum_stream(void)
{
    uint8_t stream[19 * (256 + 16)];
    size_t length = 0;
    for (unsigned checksum = 0; checksum <= 255; ++checksum) {
        checksum_frame((uint8_t)checksum, (uint8_t)checksum, stream + length);
        length += 19;
        if (checksum >= 0xF0) {
            checksum_frame((uint8_t)checksum, (uint8_t)(checksum & 0x0F), stream + length);
            length += 19;
        }
    }
    const size_t chunks[] = {1, 7, 19, 64};
    ebc_link_set_auto_connect(false);
    assert(ebc_link_connect() == ESP_OK);
    for (size_t index = 0; index < sizeof(chunks) / sizeof(chunks[0]); ++index) {
        const unsigned before_frames = frame_count;
        const unsigned before_lost = lost_count;
        const uint32_t before_bad = status().frames_bad;
        uart_input = stream;
        uart_input_length = length;
        uart_input_offset = 0;
        uart_chunk_size = chunks[index];
        uart_read_advance_us = 100000;
        reads_remaining = (int)((length + uart_chunk_size - 1) / uart_chunk_size);
        if (setjmp(task_exit) == 0) link_task(NULL);
        assert(uart_input_offset == length);
        assert(frame_count == before_frames + 272);
        assert(status().connected && status().has_frame && status().frame.mode == 0x0C);
        assert(status().frames_bad == before_bad && lost_count == before_lost);
    }
    uart_read_advance_us = 0;
    clock_us += 6000000;
    const unsigned before_lost = lost_count;
    run_iteration();
    assert(!status().connected && lost_count == before_lost + 1);
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "bridge") == 0) {
        testing_bridge = true;
        assert(ebc_link_init(NULL, true) == ESP_OK);
        ebc_link_set_expected_model(9);
        ebc_link_set_auto_connect(true);
        assert(ebc_link_connect() == ESP_ERR_INVALID_STATE);
        assert(ebc_link_disconnect() == ESP_ERR_INVALID_STATE);
        assert(ebc_link_queue_command(EBC_CMD_STOP, 0, 0, 0) == ESP_ERR_INVALID_STATE);
        reads_remaining = 2;
        parity_error_port = UART_NUM_2;
        if (setjmp(task_exit) == 0) created_task(NULL);
        assert(bridge_writes[0] == 1 && bridge_writes[1] == 1);

        ebc_bridge_log_entry_t entries[4];
        ebc_bridge_stats_t stats;
        assert(ebc_link_bridge_active());
        assert(ebc_link_bridge_read(0, entries, 4, &stats) == 3);
        assert(stats.active && stats.oldest_seq == 0 && stats.next_seq == 3);
        assert(entries[0].direction == EBC_BRIDGE_TESTER_TO_DONGLE && entries[0].flags == 0 &&
               entries[0].length == 4 && memcmp(entries[0].data, bridge_input[0], 4) == 0);
        /* The dongle chunk is split at the frame start and flagged by the parity event. */
        assert(entries[1].direction == EBC_BRIDGE_DONGLE_TO_TESTER && entries[1].length == 1 &&
               entries[1].flags == EBC_BRIDGE_FLAG_RX_ERROR);
        assert(entries[2].seq == 2 && entries[2].length == 3 && entries[2].data[0] == 0xFA &&
               entries[2].flags == EBC_BRIDGE_FLAG_RX_ERROR);
        assert(stats.counters[0].bytes == 4 && stats.counters[1].bytes == 4 &&
               stats.counters[0].parity_errors == 0 && stats.counters[1].parity_errors == 1);

        static const uint8_t start[] = {0xFA, 0x01}, more[] = {0x02}, late[] = {0x03}, marker[] = {0xFA};
        bridge_log(EBC_BRIDGE_TESTER_TO_DONGLE, start, 2, 0, 1000000);
        bridge_log(EBC_BRIDGE_TESTER_TO_DONGLE, more, 1, 0, 1010000);
        bridge_log(EBC_BRIDGE_TESTER_TO_DONGLE, late, 1, 0, 1050000);
        assert(ebc_link_bridge_read(3, entries, 4, &stats) == 2);
        assert(entries[0].length == 3 && entries[0].time_us == 1000000 && entries[1].length == 1);
        for (int i = 0; i < EBC_BRIDGE_LOG_CAPACITY; ++i) {
            bridge_log(EBC_BRIDGE_TESTER_TO_DONGLE, marker, 1, 0, 2000000);
        }
        assert(ebc_link_bridge_read(0, entries, 4, &stats) == 4);
        assert(stats.next_seq == 5 + EBC_BRIDGE_LOG_CAPACITY && stats.oldest_seq == 5 && entries[0].seq == 5);

        /* Diagnostic frames go out directly, are flagged and do not count as received bytes. */
        static const uint8_t connect[] = {0xFA, 0x05, 0, 0, 0, 0, 0, 0, 0x05, 0xF8};
        static const char text[] = "EBCTester UART2 test\r\n";
        const uint32_t before = stats.next_seq;
        injected_bytes = connect;
        injected_length = sizeof(connect);
        assert(ebc_link_bridge_send_test(EBC_BRIDGE_TEST_CONNECT) == ESP_OK && bridge_writes[0] == 2);
        injected_bytes = (const uint8_t *)text;
        injected_length = sizeof(text) - 1;
        assert(ebc_link_bridge_send_test(EBC_BRIDGE_TEST_DONGLE_TEXT) == ESP_OK && bridge_writes[1] == 2);
        assert(ebc_link_bridge_send_test((ebc_bridge_test_t)7) == ESP_ERR_INVALID_ARG);
        assert(ebc_link_bridge_read(before, entries, 4, &stats) == 2);
        assert(entries[0].direction == EBC_BRIDGE_DONGLE_TO_TESTER && entries[0].flags == EBC_BRIDGE_FLAG_INJECTED &&
               entries[0].length == sizeof(connect) && memcmp(entries[0].data, connect, sizeof(connect)) == 0);
        assert(entries[1].direction == EBC_BRIDGE_TESTER_TO_DONGLE && entries[1].flags == EBC_BRIDGE_FLAG_INJECTED &&
               entries[1].length == sizeof(text) - 1);
        assert(stats.counters[0].bytes == 4 + 4 + EBC_BRIDGE_LOG_CAPACITY && stats.counters[1].bytes == 4);
        mock_config.tester.tester_uart.rx_gpio = 11;
        mock_config.tester.dongle_uart.rx_gpio = 9;
        assert(ebc_link_bridge_read(0, entries, 1, &stats) == 1);
        assert(stats.rx_level[0] == 1 && stats.rx_level[1] == 0);
        bridge_active = false;
        assert(ebc_link_bridge_send_test(EBC_BRIDGE_TEST_CONNECT) == ESP_ERR_INVALID_STATE);
        puts("Bidirectional raw bridge, exclusive UART ownership and bridge log passed.");
        return 0;
    }
    test_real_status_frames();
    test_checksum_variants();
    const ebc_link_listener_t callbacks = {received_frame, connection_lost, tick, NULL};
    mock_config.tester.tester_uart = (ebc_uart_config_t){17, 18, 9600};
    mock_config.tester.dongle_uart = (ebc_uart_config_t){8, 9, 9600};
    mock_config_active = false;
    assert(ebc_link_init(&callbacks, false) == ESP_ERR_INVALID_STATE && lock == NULL);
    assert(status().last_frame_age_ms == UINT32_MAX && status().last_invalid_frame_age_ms == UINT32_MAX);
    mock_config_active = true;
    assert(ebc_link_init(&callbacks, false) == ESP_OK);
    assert(ebc_link_connect() == ESP_ERR_INVALID_STATE);
    receive(0x09, 0, true);
    assert(!status().connected && frame_count == 0);

    ebc_model_limits_t limits;
    ebc_model_get_limits(0x09, &limits);
    assert(limits.known && limits.max_charge_current_a == 5 && limits.max_discharge_voltage_v == 30);
    ebc_model_get_limits(0x10, &limits);
    assert(limits.known && limits.enabled && limits.max_charge_current_a == 40 &&
           limits.max_discharge_current_a == 40);
    assert(limits.max_charge_voltage_v == 5 && limits.max_power_w == 200);
    ebc_model_get_limits(10, &limits);
    assert(limits.known && limits.enabled && limits.max_charge_current_a == 50 &&
           limits.max_power_w == 250);
    ebc_model_get_limits(6, &limits);
    assert(limits.known && !limits.enabled && strcmp(limits.name, "EBC-A10H") == 0);
    ebc_model_get_limits(0x17, &limits);
    assert(!limits.known);

    ebc_link_set_expected_model(0x09);
    assert(ebc_link_connect() == ESP_OK && sent_command == EBC_CMD_CONNECT);
    receive(0x10, 0, false);
    assert(!status().connected && !status().model_mismatch && frame_count == 0);
    assert(status().last_message_invalid);
    receive(0x09, 0, true);
    assert(status().connected && status().has_frame && frame_count == 1);
    assert(!status().last_message_invalid);
    assert(ebc_link_queue_command(EBC_CMD_CHARGE_CV, 50, 345, 10) == ESP_OK);
    receive(0x09, 0, true);
    assert(sent_command == EBC_CMD_CHARGE_CV && frame_count == 2);

    assert(ebc_link_queue_command(EBC_CMD_DISCHARGE_CC, 50, 250, 239) == ESP_OK);
    ebc_link_set_auto_connect(true);
    receive_version(10, 302);
    assert(status().model_mismatch && !status().connected && !status().has_frame);
    assert(status().model == 10 && status().expected_model == 0x09);
    assert(!status().command_pending && sent_command == EBC_CMD_DISCONNECT);
    assert(frame_count == 2 && lost_count == 1);
    assert(ebc_link_queue_command(EBC_CMD_CHARGE_CV, 50, 345, 10) == ESP_ERR_INVALID_STATE);
    const unsigned rejected_sent_count = sent_count;
    receive(0x09, 0, true);
    receive(0x10, 0, true);
    clock_us = 10000000;
    run_iteration();
    assert(!status().connected && status().model_mismatch && sent_count == rejected_sent_count);

    assert(ebc_link_connect() == ESP_OK);
    receive(0x09, 0, true);
    assert(status().connected && !status().model_mismatch && frame_count == 3);
    assert(ebc_link_disconnect() == ESP_OK);
    receive(0x09, 0, true);
    assert(!status().connected && !status().has_frame && !status().auto_connect);
    assert(sent_command == EBC_CMD_DISCONNECT && frame_count == 3);
    receive(0x09, 0, true);
    assert(!status().connected && frame_count == 3);

    assert(ebc_link_connect() == ESP_OK);
    receive(0x63, 0, true);
    assert(status().connected && !status().model_mismatch && !status().model_known);
    assert(last_received_model == 99 && !status().control_enabled);
    assert(ebc_link_queue_command(EBC_CMD_CHARGE_CV, 50, 345, 10) == ESP_ERR_INVALID_STATE);
    receive_version(6, 302);
    assert(status().connected && status().model_known && !status().model_enabled);
    assert(last_received_model == 6 && !status().control_enabled);
    assert(ebc_link_queue_command(EBC_CMD_DISCHARGE_CC, 50, 250, 239) == ESP_ERR_INVALID_STATE);
    ebc_link_set_expected_model(0x10);
    assert(!status().model_mismatch && !status().has_model);
    ebc_link_set_auto_connect(true);
    clock_us += 4000000;
    run_iteration();
    receive_version(10, 302);
    assert(!status().connected && sent_command == EBC_CMD_DISCONNECT);
    clock_us += 4000000;
    run_iteration();
    assert(sent_command == EBC_CMD_CONNECT);
    receive_version(10, 302);
    assert(status().connected && !status().has_frame && frame_count == 6);
    assert(status().control_enabled && status().model_enabled);
    receive(10, 0, true);
    assert(status().has_frame && frame_count == 7);

    ebc_link_set_expected_model(0x09);
    assert(status().command_pending && !status().has_frame);
    receive(10, 0, true);
    assert(!status().connected && !status().model_mismatch && sent_command == EBC_CMD_DISCONNECT);
    clock_us += 4000000;
    run_iteration();
    receive(0x09, 0, true);
    assert(status().connected && frame_count == 8);
    clock_us += 6000000;
    run_iteration();
    assert(!status().connected && !status().has_frame);
    assert(sent_command == EBC_CMD_CONNECT);
    test_uart_checksum_stream();
    puts("EBC link tests passed: all 65536 checksum combinations, raw/folded UART streams and markers, connection continuity, selection, model limits, match, mismatch, auxiliary frames, pending command discard, retry lockout, disconnect, model change and timeout.");
    return 0;
}
