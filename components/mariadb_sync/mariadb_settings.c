/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mariadb_settings.h"

#include "eng_core.h"

const eng_setting_def_t mariadb_settings[] = {
    ENG_SETTING_STRING("host", "Server", "Name or IP address of the MariaDB server.", "", 0, 63, 0),
    ENG_SETTING_INT("port", "Port", NULL, 3306, 1, 65535, 0),
    ENG_SETTING_STRING("user", "User name", NULL, "ebc_a20_user", 0, 64, 0),
    ENG_SETTING_STRING("password", "Password", NULL, "", 0, 64, ENG_SETTING_F_SECRET),
    ENG_SETTING_STRING("database", "Database", NULL, "ebc_a20", 0, 64, 0),
    ENG_SETTING_BOOL("auto", "Automatic backup",
                     "Copies new test runs to MariaDB at the interval below. Manual test and transfer are "
                     "available while this is off.",
                     false, 0),
    ENG_SETTING_INT("interval", "Backup interval (min)", "0 disables automatic backups.", 15, 0, 1440, 0),
};

const size_t mariadb_settings_count = ENG_ARRAY_SIZE(mariadb_settings);
