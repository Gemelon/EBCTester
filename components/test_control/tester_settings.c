/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 */

#include "tester_settings.h"

#include "eng_core.h"

const eng_setting_def_t ebct_tester_settings[] = {
    ENG_SETTING_INT("averaging", "Frames per stored measurement",
                    "The tester sends about one frame per second. This many frames are averaged into one "
                    "stored measurement. A mode, step, cycle or setpoint change always starts a new average.",
                    20, 1, 120, 0),
    ENG_SETTING_STRING("device_id", "Device ID", "Stored with plans and test runs in the database.", "EBC-A20", 1,
                       64, ENG_SETTING_F_ADVANCED),
    ENG_SETTING_BOOL("bridge", "PC dongle bridge",
                     "Forwards UART2 (PC dongle) to the tester unchanged, so PC software controls the tester. "
                     "EBCTester then records nothing and only shows the bridge log.",
                     false, ENG_SETTING_F_REBOOT | ENG_SETTING_F_ADVANCED),
};

const size_t ebct_tester_settings_count = ENG_ARRAY_SIZE(ebct_tester_settings);
