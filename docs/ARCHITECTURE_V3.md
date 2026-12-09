<!-- SPDX-FileCopyrightText: 2026 Thomas Stoll
     SPDX-License-Identifier: Apache-2.0 -->

# EBCTester 3 architecture

EBCTester 3 is a set of application modules on top of
[ESP32 Engine](https://github.com/Gemelon/ESP32-Engine), included as a Git
submodule in `external/esp32-engine`. The engine provides Wi-Fi, web server,
login, settings, storage (internal LittleFS and SD card), OTA updates,
languages, skins, status LED, RTC and the log page. EBCTester only adds what is
specific to battery testing.

Read `external/esp32-engine/docs/ARCHITECTURE.md` first; the module rules
there apply to every module listed here.

## Board

`BOARD` in `CMakeLists.txt` is `ebctester`
(`external/esp32-engine/boards/ebctester`): ESP32-S3, 16 MB flash, PSRAM,
SD card, status LED and DS3231 pins. The project `sdkconfig.defaults` comes
second and sets the EBCTester-specific values (device name, web defaults,
UART pins, update URL, skin).

The partition table is `partitions_16mb.csv` (two 4 MB app slots and a
LittleFS partition `storage`). It differs from version 2, so the first
installation of version 3 needs a USB flash with `idf.py erase-flash`.

## Modules

| Module | Component | Depends on | Purpose |
| --- | --- | --- | --- |
| `tester` | `test_control` | storage | Tester state machine, test plans, recording, battery database, UART link |
| `tester_web` | `test_control` | web, i18n, tester | Pages Battery, Manual, Automatic, Resistance, Tester settings, Bridge log |
| `dashboard` | `battery_dashboard` | web, tester_web | Pages Dashboard and Test runs, chart and run APIs |
| `mqtt` | `ha_mqtt` | network, web, i18n, tester | Optional Home Assistant MQTT (off by default) |
| `mariadb` | `mariadb_sync` | network, web, i18n, tester | Optional MariaDB synchronization (off by default) |
| `ebct` | `main` | tester | Glue: update guard, MQTT measurement publishing, LED 2 |
| `mdns` | `main` | network | `<device name>.local` and `_http._tcp` |
| `brand` | `main` | web, skins, i18n | Skin `ebctester`, logo, icon, shared page stylesheet `/ui/ebct/ebct.css`, German texts of `main` |

Libraries without a module: `ebc_link` (UART protocol, tester and PC dongle
tasks), `ebc_model`, `battery_database` (SQLite on the SD card),
`test_store` (recording queue), `resistance_test`, `sqlite3`, `ebct_state`.

## Settings and state

- User settings use `eng_settings_*` and appear on the engine settings page:
  `tester` (averaging, device ID, PC dongle bridge), `mqtt`, `mariadb`.
- Run state that changes during a test (manual and automatic mode, selected
  model and battery, current plan, running plan) is not a setting. It is
  stored by `ebct_state` as files under `/flash/state/<group>/<key>`, written
  atomically through a temporary file and `rename`.
- The resistance test stores its configuration with `ebct_state` as well.
- UART pins and baud rates are hardware settings of the module `tester`
  (`tester_tx`, `tester_rx`, `tester_baud`, `dongle_tx`, `dongle_rx`,
  `dongle_baud`); the Kconfig options (`EBCTester: UARTs`) are their defaults.

## Maker mode

The engine's maker mode replaces the Maker Settings of version 2. It is off
until `CONFIG_ENG_MAKER_MODE=y` is added to `sdkconfig.defaults`. Then
GPIO 47 decides on the first start: driven high = original board (factory,
board values), otherwise maker mode. In the maker mode nothing uses a GPIO
(no UARTs, SD card, LEDs, RTC, Wi-Fi station, time server or update check)
until the pins are entered on **Administration → Hardware** and
"Configuration active" is saved. The module `tester` is a `hardware` module;
its UART pins appear on that page together with the engine's SD, LED and I2C
pins.

## SD card

`battery_database` opens `/ebc_a20.db` on the SD card through
`eng_storage_acquire`/`release`. A storage event closes the database when the
card is removed and the worker task opens it again after the next mount.

## Web interface

Pages are registered with `eng_web` in the section `tester` after all
settings are loaded (in `start`), because the bridge setting decides which
pages exist. All pages use `Engine.onPage`, `Engine.api` and the shared
classes in `main/brand/ebct.css`. Errors from the APIs are JSON
`{"error": "..."}`.

Texts are English in the code. German comes from the catalogs
`main/i18n/ebct_de.json`, `components/test_control/i18n/tester_de.json`,
`components/ha_mqtt/i18n/mqtt_de.json` and
`components/mariadb_sync/i18n/mariadb_de.json`. Check them with

    python external/esp32-engine/tools/check_i18n.py --project .

## Updates

The update file is `https://ebctester.gemelon.de/EBCTester.json`
(`CONFIG_ENG_OTA_URL`). Version 2 devices read `firmware.json` and therefore
never see version 3 as an update. An update is refused while a test or a
recording runs (`eng_ota_set_guard` in `main/ebct_glue.c`).

Publication follows the engine: GitHub Actions
(`.github/workflows/firmware.yml`) creates the release and uploads it.
Locally, `external/esp32-engine/tools/publish_firmware.cmake` with
`-DDESTINATION_DIR=<folder>` writes the update files into a folder.
