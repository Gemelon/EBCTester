/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "esp_err.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*test_control_persisted_sample_callback_t)(float voltage_v, float current_a,
                                                          float capacity_ah);

/* The engine module "tester" (test_control.cpp) starts the EBC link, the
 * database and the test recorder; "tester_web" (test_control_web.cpp) adds
 * the web pages. Other modules use the functions below. */
bool test_control_configuration_busy(void);
bool test_control_automatic_operation_running(void);
void test_control_set_persisted_sample_callback(
    test_control_persisted_sample_callback_t callback);
void test_control_handle_mqtt_command(const char *command, const char *value);

#ifdef __cplusplus
}
#endif
