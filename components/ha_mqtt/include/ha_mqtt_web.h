/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * Engine module "mqtt" (ha_mqtt_web.cpp): Home Assistant integration, off by
 * default. Measurements are passed in with ha_mqtt_publish_measurement().
 */

#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** True when the module is enabled and running. */
bool ha_mqtt_web_running(void);

#ifdef __cplusplus
}
#endif
