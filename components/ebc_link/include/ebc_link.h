/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* EBC command codes (10-byte frames: FA cmd p1 p2 p3 xor F8, values base 240). */
#define EBC_CMD_DISCHARGE_CC 0x01
#define EBC_CMD_STOP 0x02
#define EBC_CMD_CONNECT 0x05
#define EBC_CMD_DISCONNECT 0x06
#define EBC_CMD_DISCHARGE_CP 0x11
#define EBC_CMD_CHARGE_CV 0x21

/* Largest parameter value representable with two base-240 digits. */
#define EBC_PARAM_MAX (240 * 240 - 1)

/* One decoded 19-byte status frame. */
typedef struct {
    uint8_t mode;
    uint8_t model; /* normalized device ident (raw frame byte modulo 100) */
    bool auxiliary; /* auxiliary frames carry no measurement values */
    bool version_known;
    uint16_t firmware_version;
    float current_a;
    float voltage_v;
    float capacity_ah;
    float setpoint_1;
    float setpoint_2;
    float setpoint_3;
} ebc_frame_t;

typedef struct {
    bool connected;
    bool has_frame;
    bool has_model;
    bool auto_connect;
    bool command_pending;
    bool model_mismatch;
    bool model_known;
    bool model_enabled;
    bool model_version_known;
    bool model_version_pending;
    bool control_enabled;
    uint8_t model;
    uint8_t expected_model;
    uint16_t firmware_version;
    const char *model_name;
    ebc_frame_t frame; /* last measurement frame */
    uint32_t frames_ok;
    uint32_t frames_bad;
    uint32_t last_frame_age_ms;
    uint32_t last_invalid_frame_age_ms;
    bool last_message_invalid;
} ebc_link_status_t;

/* Callbacks run in the link task; they must not block for long. */
typedef struct {
    void (*on_frame)(const ebc_frame_t *frame, void *context);
    void (*on_connection_lost)(void *context);
    void (*on_tick)(void *context); /* about every 500 ms */
    void *context;
} ebc_link_listener_t;

#define EBC_BRIDGE_LOG_DATA_MAX 32
#define EBC_BRIDGE_LOG_CAPACITY 256

typedef enum {
    EBC_BRIDGE_TESTER_TO_DONGLE = 0,
    EBC_BRIDGE_DONGLE_TO_TESTER = 1,
} ebc_bridge_direction_t;

/* The receiving UART reported a parity, framing, overflow or break event before these bytes. */
#define EBC_BRIDGE_FLAG_RX_ERROR 0x01
/* The bytes could not be written to the other UART. */
#define EBC_BRIDGE_FLAG_WRITE_FAILED 0x02
/* Diagnostic bytes sent by EBCTester itself, not forwarded from the other side. */
#define EBC_BRIDGE_FLAG_INJECTED 0x04

typedef enum {
    EBC_BRIDGE_TEST_CONNECT = 0,    /* connect command to the tester */
    EBC_BRIDGE_TEST_DISCONNECT = 1, /* disconnect command to the tester */
    EBC_BRIDGE_TEST_DONGLE_TEXT = 2, /* ASCII test line to the dongle/PC */
} ebc_bridge_test_t;

typedef struct {
    uint32_t seq;
    int64_t time_us; /* esp_timer time of the first byte */
    uint8_t direction;
    uint8_t flags;
    uint8_t length;
    uint8_t data[EBC_BRIDGE_LOG_DATA_MAX];
} ebc_bridge_log_entry_t;

/* Counters of the receiving UART for one direction. */
typedef struct {
    uint32_t bytes;
    uint32_t write_errors;
    uint32_t parity_errors;
    uint32_t frame_errors;
    uint32_t overflows;
    uint32_t breaks;
} ebc_bridge_counters_t;

typedef struct {
    bool active;
    uint32_t oldest_seq;
    uint32_t next_seq;
    int64_t now_us;
    ebc_bridge_counters_t counters[2]; /* indexed by ebc_bridge_direction_t */
    /* Current level of the receiving pin per direction: 1 high (idle), 0 low, -1 unknown. */
    int8_t rx_level[2];
} ebc_bridge_stats_t;

/* Pins and baud rate of one UART (8O1). tx_gpio/rx_gpio -1: not connected. */
typedef struct {
    int tx_gpio;
    int rx_gpio;
    int baud;
} ebc_link_uart_t;

/* Configures UART1 (tester) and UART2 (dongle, optional: pins -1) and starts
 * the receive task. With bridge=true, bytes are forwarded unchanged in both
 * directions and logged; the bridge needs the dongle UART. */
esp_err_t ebc_link_init(const ebc_link_listener_t *listener, bool bridge, const ebc_link_uart_t *tester,
                        const ebc_link_uart_t *dongle);
bool ebc_link_bridge_active(void);
/* Copies up to max log entries with seq >= since, oldest first. The newest entry may
 * still grow, so clients should request again from its seq. */
size_t ebc_link_bridge_read(uint32_t since, ebc_bridge_log_entry_t *entries, size_t max,
                            ebc_bridge_stats_t *stats);
/* Diagnostics in bridge mode: sends a test frame and logs it with EBC_BRIDGE_FLAG_INJECTED. */
esp_err_t ebc_link_bridge_send_test(ebc_bridge_test_t test);
void ebc_link_get_status(ebc_link_status_t *status);
/* Parses and validates a complete status frame without UART or UI dependencies. */
bool ebc_frame_parse(const uint8_t *buffer, size_t length, ebc_frame_t *frame);
/* Zero requires a model selection before connecting. Changing it disconnects an idle link. */
void ebc_link_set_expected_model(uint8_t model);
/* Sends the command right after the next valid status frame (half-duplex link).
 * Returns ESP_ERR_INVALID_STATE if not connected or another command is pending. */
esp_err_t ebc_link_queue_command(uint8_t command, uint16_t p1, uint16_t p2, uint16_t p3);
/* Sends connect immediately when not connected. */
esp_err_t ebc_link_connect(void);
/* Releases the EBC keypad lock and turns auto-connect off. */
esp_err_t ebc_link_disconnect(void);
void ebc_link_set_auto_connect(bool enabled);
const char *ebc_link_mode_name(uint8_t mode);
bool ebc_link_mode_is_active(uint8_t mode);
bool ebc_link_mode_is_idle(uint8_t mode);

#ifdef __cplusplus
}
#endif
