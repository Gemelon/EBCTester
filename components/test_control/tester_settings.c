/* SPDX-FileCopyrightText: 2026 Thomas Stoll
 * SPDX-License-Identifier: Apache-2.0
 */

#include "tester_settings.h"

#include "eng_core.h"
#include "sdkconfig.h"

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
    /* Hardware (maker mode): sdkconfig values are the defaults. */
    ENG_SETTING_GPIO("tester_tx", "Tester UART1 TX GPIO", "5 V TTL: use a level shifter.",
                     CONFIG_EBC_TESTER_UART_TX_GPIO),
    ENG_SETTING_GPIO("tester_rx", "Tester UART1 RX GPIO", NULL, CONFIG_EBC_TESTER_UART_RX_GPIO),
    ENG_SETTING_INT("tester_baud", "Tester UART1 baud rate", "8 data bits, odd parity, 1 stop bit.",
                    CONFIG_EBC_TESTER_UART_BAUD, 1200, 115200, ENG_SETTING_F_HARDWARE),
    ENG_SETTING_GPIO("dongle_tx", "Dongle UART2 TX GPIO", "-1: no PC dongle connected.",
                     CONFIG_EBC_DONGLE_UART_TX_GPIO),
    ENG_SETTING_GPIO("dongle_rx", "Dongle UART2 RX GPIO", NULL, CONFIG_EBC_DONGLE_UART_RX_GPIO),
    ENG_SETTING_INT("dongle_baud", "Dongle UART2 baud rate", NULL, CONFIG_EBC_DONGLE_UART_BAUD, 1200, 115200,
                    ENG_SETTING_F_HARDWARE),
};

void ebct_tester_uarts(ebc_link_uart_t *tester, ebc_link_uart_t *dongle)
{
    tester->tx_gpio = eng_settings_get_int("tester", "tester_tx");
    tester->rx_gpio = eng_settings_get_int("tester", "tester_rx");
    tester->baud = eng_settings_get_int("tester", "tester_baud");
    dongle->tx_gpio = eng_settings_get_int("tester", "dongle_tx");
    dongle->rx_gpio = eng_settings_get_int("tester", "dongle_rx");
    dongle->baud = eng_settings_get_int("tester", "dongle_baud");
}

/* The tester UART is required; the dongle UART only when the bridge is on. */
void ebct_tester_pins(eng_pins_t *pins)
{
    const bool bridge = eng_settings_get_bool("tester", "bridge");
    eng_pins_add(pins, eng_settings_get_int("tester", "tester_tx"), "Tester UART1 TX GPIO", true);
    eng_pins_add(pins, eng_settings_get_int("tester", "tester_rx"), "Tester UART1 RX GPIO", true);
    eng_pins_add(pins, eng_settings_get_int("tester", "dongle_tx"), "Dongle UART2 TX GPIO", bridge);
    eng_pins_add(pins, eng_settings_get_int("tester", "dongle_rx"), "Dongle UART2 RX GPIO", bridge);
}

const size_t ebct_tester_settings_count = ENG_ARRAY_SIZE(ebct_tester_settings);
