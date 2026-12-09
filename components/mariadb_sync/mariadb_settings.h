/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 *
 * Settings of the module "mariadb" (defined in C, see mariadb_settings.c).
 */

#pragma once

#include <stddef.h>

#include "eng_setting_types.h"

#ifdef __cplusplus
extern "C" {
#endif

extern const eng_setting_def_t mariadb_settings[];
extern const size_t mariadb_settings_count;

#ifdef __cplusplus
}
#endif
