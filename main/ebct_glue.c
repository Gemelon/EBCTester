/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * Project module "ebct": connects application modules with engine modules
 * that do not know each other.
 *
 * - Firmware updates are refused while a test runs or the SD database is
 *   checked (eng_ota guard); the database check is refused while a test,
 *   a recording or an update runs (battery_database check guard).
 * - Stored measurements are published to Home Assistant (mqtt module).
 * - LED function "Tester" (Settings -> Status LED, LED 2 by default): tester
 *   state; every valid frame flashes it briefly.
 */

#include <stdint.h>
#include <string.h>

#include "battery_database.h"
#include "ebc_link.h"
#include "eng_core.h"
#include "eng_ota.h"
#include "eng_status_led.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "ha_mqtt.h"
#include "ha_mqtt_web.h"
#include "test_control.h"

static const char *TAG = "ebct";

/* LED function "Tester"; by default the second LED of the board (the first
 * shows the engine states). The user assigns it in the LED list. */
#define LED_FUNCTION "tester"
#define LED_DEFAULT_PIXELS (1u << 1)
#define LED_PERIOD_US (200 * 1000)

static esp_timer_handle_t led_timer;
static uint32_t last_frames_ok;
static uint32_t last_frames_bad;
static int last_led_state = -1;
static uint32_t last_pixels;

static const char *update_guard(void)
{
    if (battery_database_check_running()) {
        return ENG_TEXT("The SD database is being checked. Update after the check has finished.");
    }
    return test_control_configuration_busy()
               ? ENG_TEXT("A test or recording is running. Update after it has finished.")
               : NULL;
}

static const char *database_check_guard(void)
{
    if (test_control_configuration_busy()) {
        return ENG_TEXT("A test or recording is running. Check the database after it has finished.");
    }
    eng_ota_status_t ota;
    eng_ota_get_status(&ota);
    if (ota.phase == ENG_OTA_DOWNLOADING || ota.phase == ENG_OTA_RECEIVING || ota.phase == ENG_OTA_RESTARTING) {
        return ENG_TEXT("A firmware update is running.");
    }
    return NULL;
}

static void publish_sample(float voltage_v, float current_a, float capacity_ah)
{
    if (!ha_mqtt_web_running()) {
        return;
    }
    const ha_mqtt_measurement_t measurement = {
        .voltage_v = voltage_v,
        .current_a = current_a,
        .capacity_ah = capacity_ah,
    };
    const esp_err_t err = ha_mqtt_publish_measurement(&measurement);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGD(TAG, "Live MQTT measurement skipped: %s", esp_err_to_name(err));
    }
}

typedef enum { LED_OFF, LED_IDLE, LED_MANUAL, LED_AUTO } led_state_t;

static void led_tick(void *arg)
{
    (void)arg;
    const uint32_t pixels = eng_status_led_pixels(LED_FUNCTION);
    if (pixels != last_pixels) {
        last_pixels = pixels;
        last_led_state = -1; /* roles changed: set the layer again */
    }
    ebc_link_status_t link;
    ebc_link_get_status(&link);
    led_state_t state = LED_OFF;
    if (link.connected) {
        if (test_control_automatic_operation_running()) {
            state = LED_AUTO;
        } else if (link.has_frame && ebc_link_mode_is_active(link.frame.mode)) {
            state = LED_MANUAL;
        } else {
            state = LED_IDLE;
        }
    }
    if ((int)state != last_led_state) {
        last_led_state = (int)state;
        switch (state) {
        case LED_AUTO:
            eng_status_led_set("tester", ENG_LED_PRIO_PROJECT, ENG_LED_ON, ENG_LED_YELLOW, pixels, 0);
            break;
        case LED_MANUAL:
            eng_status_led_set("tester", ENG_LED_PRIO_PROJECT, ENG_LED_ON, ENG_LED_BLUE, pixels, 0);
            break;
        case LED_IDLE:
            eng_status_led_set("tester", ENG_LED_PRIO_PROJECT, ENG_LED_ON, ENG_LED_RGB(0, 40, 0), pixels, 0);
            break;
        default:
            eng_status_led_clear("tester");
            break;
        }
    }
    if (link.frames_bad != last_frames_bad) {
        last_frames_bad = link.frames_bad;
        eng_status_led_set("ebc_error", ENG_LED_PRIO_PROJECT + 5, ENG_LED_BLINK_FAST, ENG_LED_YELLOW, pixels,
                           1000);
    }
    if (link.frames_ok != last_frames_ok) {
        last_frames_ok = link.frames_ok;
        eng_status_led_blip(pixels, ENG_LED_GREEN);
    }
}

static esp_err_t ebct_start(void)
{
    /* Both functions only store a pointer; they work whatever the module order. */
    eng_ota_set_guard(update_guard);
    battery_database_set_check_guard(database_check_guard);
    test_control_set_persisted_sample_callback(publish_sample);
    {
        const esp_timer_create_args_t args = {.callback = led_tick, .name = "ebct_led"};
        esp_err_t err = esp_timer_create(&args, &led_timer);
        if (err == ESP_OK) {
            err = esp_timer_start_periodic(led_timer, LED_PERIOD_US);
        }
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Tester LED unavailable: %s", esp_err_to_name(err));
        }
    }
    return ESP_OK;
}

static esp_err_t ebct_init(void)
{
    /* Offered in the LED list of every LED; without the LED module the
     * function is simply never shown. */
    const esp_err_t err = eng_status_led_add_function(LED_FUNCTION, "Tester", LED_DEFAULT_PIXELS);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "LED function unavailable: %s", esp_err_to_name(err));
    }
    return ESP_OK;
}

static const char *const deps[] = {"tester", NULL};

static eng_module_t ebct_module = {
    .name = "ebct",
    .title = "EBCTester",
    .depends = deps,
    .init = ebct_init,
    .start = ebct_start,
};
ENG_MODULE_REGISTER(ebct_module);
