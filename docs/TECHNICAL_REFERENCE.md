<!-- SPDX-FileCopyrightText: 2026 Thomas Stoll
     SPDX-License-Identifier: Apache-2.0 -->

# EBCTester technical reference

Implementation details of firmware **3.x**. Firmware 2.x is described in
[TECHNICAL_REFERENCE_V2.md](TECHNICAL_REFERENCE_V2.md).

EBCTester 3 consists of application modules on top of
[ESP32 Engine](https://github.com/Gemelon/ESP32-Engine). This document covers
only what EBCTester adds. Everything the engine provides — module lifecycle,
settings service, Wi-Fi and access point, web server, login and sessions,
internal storage and SD card, file manager, updates, languages, skins, status
LED, RTC, debug log and the maker mode — is described in the engine
documentation:

- [Engine architecture](https://github.com/Gemelon/ESP32-Engine/blob/main/docs/ARCHITECTURE.md)
  (module rules, settings, events, maker mode, tasks)
- the README of each engine component in `external/esp32-engine/components/`

Module overview and dependencies: [ARCHITECTURE_V3.md](ARCHITECTURE_V3.md).

## Build configuration

| Source | Contents |
| --- | --- |
| `external/esp32-engine/boards/ebctester/sdkconfig.defaults` | Chip, flash (16 MB QIO), octal PSRAM, partition table, SD card (4-bit SDMMC), status LED, I2C and RTC |
| `sdkconfig.defaults` | Device name, default passwords, web limits, maker mode, update URL, UART pins, skin, FATFS and PSRAM options |
| `sdkconfig` | Generated locally, not tracked; takes priority over both |

`CMakeLists.txt` sets `PROJECT_VER`, the update generation
(`ENG_OTA_GENERATION`, currently 1) and the web flasher address
(`ENG_OTA_INSTALL_URL`). The engine is taken from `-DENG_DIR`, the
environment variable `ESP32_ENGINE_DIR` or the submodule, in this order.

EBCTester Kconfig menus:

| Menu | Option | Default |
| --- | --- | --- |
| EBCTester: UARTs | `EBC_TESTER_UART_TX_GPIO` / `_RX_GPIO` / `_BAUD` | 10 / 11 / 9600 |
| | `EBC_DONGLE_UART_TX_GPIO` / `_RX_GPIO` / `_BAUD` | 9 / 8 / 9600 |
| EBCTester: recording | `TEST_STORE_MAX_PENDING_SAMPLES` | 3000 |
| EBCTester: database | `BATTERY_DB_STARTUP_INTEGRITY_CHECK` | off |

The UART options are the defaults of the hardware settings of the module
`tester` (see [Maker mode](#maker-mode)).

### Partition table

`partitions_16mb.csv`: `nvs` 24 KB, `otadata`, `phy_init`, two 4 MB app
slots and the LittleFS partition `storage` (about 7.9 MB, mounted at
`/flash`). The layout differs from V2; the first installation of V3 needs a
USB flash with erase.

## Settings

Settings are registered with the engine settings service and shown on
**Administration → Settings**, one card per module.

### `tester` (card "EBC tester")

| Key | Type | Default | Notes |
| --- | --- | --- | --- |
| `averaging` | int 1–120 | 20 | Frames per stored measurement (about one frame per second). A mode, step, cycle or setpoint change starts a new average. |
| `device_id` | string 1–64 | `EBC-A20` | Advanced. Stored with plans and test runs. |
| `bridge` | bool | off | Advanced, restart. PC dongle bridge. |
| `tester_tx`, `tester_rx` | GPIO | 10, 11 | Hardware setting |
| `tester_baud` | int 1200–115200 | 9600 | Hardware setting, 8O1 |
| `dongle_tx`, `dongle_rx` | GPIO | 9, 8 | Hardware setting; -1 = no dongle |
| `dongle_baud` | int | 9600 | Hardware setting |

The tester model is selected in the same card (settings extension
`tester-settings`, `POST /api/tester/model`) and kept as run state.

### `mqtt` (card "Home Assistant MQTT")

Module off by default (`mqtt.enabled`, restart).

| Key | Type | Default | Notes |
| --- | --- | --- | --- |
| `host` | string | empty | Broker name or IP, without `mqtt://` |
| `port` | int | 1883 | |
| `user` | string | empty | |
| `password` | secret | empty | Never sent to the browser |
| `prefix` | string | `ebctester` | Advanced; no `+`, `#` or spaces |
| `remote` | bool | off | Allow remote plan start |

### `mariadb` (card "MariaDB")

Module off by default (`mariadb.enabled`, restart).

| Key | Type | Default |
| --- | --- | --- |
| `host` | string | empty |
| `port` | int | 3306 |
| `user` | string | `ebc_a20_user` |
| `password` | secret | empty |
| `database` | string | `ebc_a20` |
| `auto` | bool | off |
| `interval` | int 0–1440 min | 15 |

### Run state

State that changes during a test is not a setting. `ebct_state` stores it
as files under `/flash/state/<group>/<key>` in internal memory, written
atomically through a temporary file and `rename`: manual and automatic mode,
selected model and battery, current plan, running plan, and the internal
resistance configuration. After a restart a running plan is marked
interrupted and is never resumed blindly.

## Maker mode

`CONFIG_ENG_MAKER_MODE=y` is set in `sdkconfig.defaults`. On the first start
the engine reads GPIO 47 (`CONFIG_ENG_MAKER_MODE_GPIO`) with pull-down and
pull-up, never driving it: driven high = **factory** (original board, solder
jumper JP1 in its default position), otherwise **maker**. The result is
saved.

The module `tester` is a hardware module (`hardware = true`). In the maker
mode it stays `WAITING` until **Administration → Hardware** has been saved
with "Configuration active". Its pin callback reports the tester UART as
required and the dongle UART as required only when the bridge is on. The
Hardware page also lists the engine's SD card, status LED and I2C/RTC pins.
Reserved GPIOs (`CONFIG_ENG_MAKER_MODE_RESERVED_GPIOS`):
`19,20,26-37,43,44`.

Factory devices always use the defaults from sdkconfig; hardware settings
are not shown.

## Web interface

Section **Tester** (order 10, before Administration):

| Page id | Title | Order | Component |
| --- | --- | --- | --- |
| `dashboard` | Dashboard | 10 | `battery_dashboard` (start page) |
| `battery` | Battery | 20 | `test_control` |
| `manual` | Manual | 30 | `test_control` |
| `auto` | Automatic | 40 | `test_control` |
| `resistance` | Internal resistance | 50 | `test_control` |
| `test-runs` | Test runs | 60 | `battery_dashboard` |
| `bridge` | Bridge log | 70 | `test_control`, only in bridge mode |

In bridge mode the pages Battery, Manual, Automatic and Internal resistance
are not registered; Bridge log and the tester settings are.

Extensions: top bar `tester-header` (logo, model, activity dot for each
valid frame), settings cards `tester-settings` (in the EBC tester card),
`db-check` ("SD database"), `mqtt-state` and `mariadb-state` (connection
state in the MQTT and MariaDB cards).

All pages use `Engine.onPage`, `Engine.api` and the shared stylesheet
`/ui/ebct/ebct.css`. Texts are English in the code; German comes from
`main/i18n/ebct_de.json`, `components/test_control/i18n/tester_de.json`,
`components/ha_mqtt/i18n/mqtt_de.json` and
`components/mariadb_sync/i18n/mariadb_de.json`.

### API

All routes require login (when enabled). Requests other than GET/HEAD need
the header `X-Requested-With: eng-web`. Errors are JSON `{"error": "..."}`.

| Route | Method | Purpose |
| --- | --- | --- |
| `/api/tester/status` | GET | Live values, connection, mode, plan and recording state |
| `/api/tester/header` | GET | Top bar: model and frame counter |
| `/api/tester/settings` | GET | Model selection and limits |
| `/api/tester/model` | POST | Select the tester model |
| `/api/tester/command` | POST | `action`: `connect`, `disconnect`, `auto_connect`, `stop`, `charge`, `discharge_cc`, `discharge_cp` |
| `/api/tester/battery` | POST | `action`: `load_db`, `save_db` (also renames via the previous label), `delete_db` |
| `/api/tester/catalog` | GET | Saved batteries and plans |
| `/api/tester/plan` | POST | Set the current plan (name up to 64 characters, up to 10 steps) |
| `/api/tester/plan/action` | POST | `action`: `start`, `abort`, `reset`, `load_db`, `save_db` |
| `/api/tester/resistance` | GET, POST | Resistance test configuration and status; `save`, `start`, `abort` |
| `/api/tester/resistance/history` | GET | Newest 20 resistance runs with results |
| `/api/tester/bridge` | POST | Switch the bridge (restart) |
| `/api/tester/bridge/log` | GET | `?since=<seq>`; bridge log lines, counters, RX levels |
| `/api/tester/bridge/test` | POST | `{"action":"connect"\|"disconnect"\|"dongle"}` |
| `/api/tester/db-check` | GET, POST | SQLite integrity check: status; `start`, `cancel` |
| `/api/db/runs` | GET | Batteries and up to 300 newest test runs |
| `/api/db/run` | GET | `?id=`; run, battery, segments, last measurement |
| `/api/db/measurements` | GET | `?id=&max=`; series `[segment, uptimeMs, epochMs, I, U, Ah]`, stride-sampled keeping segment boundaries |
| `/api/test-runs` | GET | Filtered, paged run list |
| `/api/test-runs/rename`, `/api/test-runs/delete` | POST | Rename or delete one finished run |
| `/api/mqtt/status`, `/api/mqtt/test` | GET, POST | MQTT connection state, reconnect |
| `/api/mariadb/status` | GET | Backup and schema state |
| `/api/mariadb/test`, `/sync`, `/full-sync`, `/migrate`, `/decline-migration` | POST | Backup actions; 409 while a job runs |

`/ui/dashboard/chart.js` serves Chart.js 4.4.9 from flash, so the dashboard
works without internet.

## Communication with the tester

`ebc_link` drives UART1 (tester) and UART2 (PC dongle), 9600 baud, 8 data
bits, odd parity, 1 stop bit. The EBC testers use 5 V TTL levels; the
original board has a TXS0104E level shifter. Frames start with `0xFA` and end
with `0xF8`; status frames have 19 bytes, commands 10 bytes, values are two
base-240 bytes. Model identification and limits: see the README section
"EBC model support" and `components/ebc_link/ebc_model.c`.

The original board routes dongle data from GPIO 9 to J4 pin 6 and from J4
pin 5 to GPIO 8, opposite to the PCB net names `UART2_TX`/`UART2_RX`.

### PC dongle bridge

With `tester.bridge` on, a raw forwarding task replaces the protocol task:
no parsing, local commands or recording. Both UARTs use event queues; a RAM
ring log keeps the last 256 lines (allocated only in bridge mode). A line
starts on a direction change, a `0xFA` byte, a gap above 30 ms or when full,
and carries flags for parity, framing, overflow, break and write errors.
Injected diagnostic bytes (`/api/tester/bridge/test`) are flagged and not
counted as received. The browser decodes status frames and commands and
keeps up to 2000 lines.

## Recording and database

`battery_database` opens `ebc_a20.db` in the root of the SD card through
`eng_storage_acquire`/`release`. A storage event closes the database when
the card is removed; the worker task opens it again after the next mount.
It never formats the card or deletes an existing database; a file without a
valid SQLite header is preserved as `ebc_a20.db.invalid-XXXXXXXX`.

SQLite 3.53.4 runs with `synchronous=FULL`, foreign keys and real `fsync()`.
Its heap is in PSRAM. A progress handler and the VFS I/O hook report progress
to the engine's storage lock watchdog, so long operations are not mistaken
for a stuck card. The full `PRAGMA integrity_check` at mount is off by
default (`BATTERY_DB_STARTUP_INTEGRITY_CHECK`); **Settings → SD database →
Check database** runs it in the background with progress and cancel. It
starts only when no test, recording, update, file transfer, format or
MariaDB transfer is running, and the last result survives a restart.

Schema version **3** (`ebc_schema_metadata`):

| Table | Contents |
| --- | --- |
| `ebc_battery` | Label (unique), manufacturer, nominal capacity, serial number, manufacturing date, notes |
| `ebc_test_plan`, `ebc_test_plan_step` | Plans with up to 10 steps: `D-CC`, `D-CP`, `C-CV`, `WAIT`, `CYCLE` |
| `ebc_test_run` | One row per run; status `RUNNING`, `COMPLETED`, `STOPPED`, `INTERRUPTED`, `ERROR`; optional `display_name` |
| `ebc_run_segment` | One segment per step and cycle pass with its setpoints |
| `ebc_measurement` | Averaged measurements: time (UTC and uptime), mode, current, voltage, capacity |
| `ebc_resistance_result` | Three results per resistance run |

Migrations from schema 1 and 2 run automatically in transactions on the
first mount. Firmware that only knows an older schema refuses a newer
database; back up the database before installing older firmware.

`test_store` queues measurements in memory (PSRAM) while the card is busy, up
to `TEST_STORE_MAX_PENDING_SAMPLES`; further measurements are dropped and
counted. The dashboard reads a measurement series into a buffer under the SD
lock and sends it to the browser only after releasing the lock.

### Test runs

**Tester → Test runs** lists runs from the database (pages of 50, newest
first) with filters for battery, status, dates and text. One finished run
can be renamed (1–100 characters, empty restores the default name) or
deleted. Deletion removes the run, its segments, measurements, resistance
results and sync progress; batteries and plans remain. Running runs are
protected. Changes affect only the SD database; MariaDB backups are not
changed.

## Internal resistance test

The component `resistance_test` measures DC internal resistance with a load
pulse. Methods: **State of charge already prepared** (rest, then pulse) or
**Automatic preparation and measurement** (full C-CV charge, then remove
`usableCapacityAh × (100 − targetSOC) / 100` Ah by integrating the measured
current, then rest). Defaults: results at 1, 5 and 10 s of a 12 s pulse.

U1 is averaged from idle raw frames at the end of the rest; U2 and I2 are
single raw frames at or after each requested time:
`R_mOhm = 1000 × (U1 − U2) / I2`. Late or missing samples, too small or
negative voltage drops and missing current give invalid results, never zero.
Protection limits, missing frames, recorder errors and timeouts request Stop.
Raw data is stored as a normal test run; `DCIR v1;` run notes and
`ebc_resistance_result` hold parameters and results. Tests never resume after
a restart. The configuration is kept as run state.

## Home Assistant MQTT

Module `mqtt` (component `ha_mqtt`), off by default. Details:
[components/ha_mqtt/README.md](../components/ha_mqtt/README.md).

- Discovery: one retained document at
  `homeassistant/device/ebctester_<station MAC>/config`, republished when
  `homeassistant/status` becomes `online`.
- Availability: `<prefix>/availability`, retained `online` / Last Will
  `offline`.
- State: `<prefix>/state`, one JSON object, published when the recorder
  stores an averaged measurement (QoS 0, not retained, never buffered).
- Commands on `<prefix>/command`:

```json
{"command":"start_plan"}
{"command":"stop"}
{"command":"abort"}
{"command":"select_plan","name":"Plan name"}
{"command":"select_battery","name":"Battery label"}
```

`start_plan` is ignored unless `mqtt.remote` is on. Stop and Abort are always
accepted. Invalid or unknown commands are ignored. MQTT uses unencrypted TCP;
use a dedicated broker user with restricted topic permissions.

## MariaDB backup

Module `mariadb` (component `mariadb_sync`), off by default. It copies plans,
steps, batteries, runs, segments, measurements and resistance results to the
`ebc_a20` schema. A background check verifies the required tables, field
types and indexes; if setup is needed, the settings card offers a one-time
migration with separate elevated credentials (not stored) or declining it,
which disables only the backup. [`sql/006_resistance_results_mariadb.sql`](../sql/006_resistance_results_mariadb.sql)
is available for manually managed databases.

Progress per run is tracked locally, so only new segments and measurements
are sent (batches of 200, `INSERT IGNORE`); "Resend all" resets it. Runs
deleted locally stay in MariaDB. The connection is plain TCP; use it only in
a trusted network.

## Status LEDs and top bar

The engine LED list (Settings → Status LED) offers the function **Tester**
(LED 2 by default) in addition to System and Off. `main/ebct_glue.c` shows
the tester state on it: off, idle, manual or automatic operation. The top bar
dot flashes for every valid frame (`Engine.activity()`).

## Updates and publishing

- Update file: `https://ebctester.gemelon.de/EBCTester.json`
  (`CONFIG_ENG_OTA_URL`). V2 devices read `firmware.json` and never see V3.
- Update guard: `eng_ota_set_guard` in `main/ebct_glue.c` refuses an update
  while a test or recording runs.
- Update generations: a release with another `ENG_OTA_GENERATION` is shown
  with a link to the web flasher and never installed by update.
- GitHub Actions (`.github/workflows/firmware.yml`): on a push to `main` with
  a new `PROJECT_VER` it builds, creates release `v<version>` with
  `EBCTester-<version>.bin` (update file) and
  `EBCTester-<version>-full-install.bin` (address `0x0`), uploads the update
  files to the server (`EBCTester.json`, `EBCTester-g<generation>.json`) and
  publishes the web flasher on GitHub Pages. The web flasher writes
  bootloader, partition table, otadata and app separately, so a V3 device
  keeps its settings when "Erase device" is not ticked.
- Local builds with changes count the PATCH version automatically
  (`external/esp32-engine/tools/auto_version.cmake`). Local packages:
  `cmake -DBUILD_DIR=build -DDESTINATION_DIR=<folder> -P external/esp32-engine/tools/publish_firmware.cmake`.
  Never upload from a local build.

## Security and limitations

- HTTP with cookie sessions and a CSRF header, no TLS. Use only in a trusted
  network or through the protected access point.
- Passwords (web, Wi-Fi, MQTT, MariaDB) are stored in NVS in plain text;
  NVS and flash are not encrypted by default.
- Updates are checked by size and SHA256, not by a signature.
- Without NTP and a valid RTC, measurements are recorded with uptime only;
  timestamps are never invented.
- The host tests in `tests/` were written for V2 and are being ported.
