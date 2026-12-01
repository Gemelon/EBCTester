/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * Settings of the module "mqtt" (defined in C, see ha_mqtt_settings.c).
 */

#pragma once

#include <stddef.h>

#include "eng_setting_types.h"

#ifdef __cplusplus
extern "C" {
#endif

extern const eng_setting_def_t ha_mqtt_settings[];
extern const size_t ha_mqtt_settings_count;

#ifdef __cplusplus
}
#endif
