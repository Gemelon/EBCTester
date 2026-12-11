<!-- SPDX-FileCopyrightText: 2026 Thomas Stoll
     SPDX-License-Identifier: Apache-2.0 -->

# EBCTester

[![Latest release](https://img.shields.io/github/v/release/Gemelon/EBCTester?display_name=tag)](https://github.com/Gemelon/EBCTester/releases/latest)
[![Firmware build](https://github.com/Gemelon/EBCTester/actions/workflows/firmware.yml/badge.svg)](https://github.com/Gemelon/EBCTester/actions/workflows/firmware.yml)
[![Top language](https://img.shields.io/github/languages/top/Gemelon/EBCTester)](https://github.com/Gemelon/EBCTester)
[![Languages](https://img.shields.io/github/languages/count/Gemelon/EBCTester)](https://github.com/Gemelon/EBCTester)
[![License](https://img.shields.io/github/license/Gemelon/EBCTester)](LICENSE)

> [!IMPORTANT]
> **EBCTester V3 is the current firmware line.** It is built on
> [ESP32 Engine](https://github.com/Gemelon/ESP32-Engine) and uses a new
> memory layout.
>
> **Coming from V2 (firmware 2.x)?** V3 cannot be installed by a firmware
> update. Install it once over USB, either with the
> [web flasher](https://gemelon.github.io/EBCTester/) (tick **Erase device**)
> or with `idf.py erase-flash` and a USB flash (see
> [Installing the firmware](#installing-the-firmware)). V2 devices are not
> offered V3 on their update page. Settings of V2 (Wi-Fi, passwords, tester
> settings) are not taken over and must be entered again; the SD card and
> its database are not changed. Later V3 versions are installed by update.

<p align="center">
  <img src="docs/images/readme-logo.png" alt="EBCTester logo" width="720">
</p>

**Test batteries and keep their measurements without running a PC for weeks.**

EBCTester connects supported ZKE EBC battery testers to a small ESP32-S3. The
microcontroller operates the tester, executes test plans, and records
measurements on an SD card. Its local web interface lets you manage batteries,
follow measurements, and view charts from a phone, even outside your home
Wi-Fi network.

Install EBCTester firmware directly from your browser with the
[web flasher](https://gemelon.github.io/EBCTester/).

## User manuals

- [User Manual – Factory Edition (PDF)](docs/EBCTester_Manual_Factory_EN.pdf):
  original EBCTester board, installation and upgrade from V2, daily use and a
  compact technical reference.
- **User Manual – Maker Edition:** self-built devices, maker mode and the
  detailed technical reference. Being rewritten for V3; until then the
  [V2 Maker Edition (PDF)](docs/EBCTester_V2_Manual_Maker_EN.pdf) remains
  available, but its screens and menu paths differ.

Manuals for firmware 2.x:
[V2 Factory Edition](docs/EBCTester_V2_Manual_Factory_EN.pdf),
[V2 Maker Edition](docs/EBCTester_V2_Manual_Maker_EN.pdf).

Manual sources: [docs/manual](docs/manual/README.md). The general functions
of the web interface (Wi-Fi, login, settings, files, updates, languages,
skins, LEDs, clock, debug log) come from ESP32 Engine and are documented there; the
EBCTester documents describe them only as far as needed for daily use.

See [CHANGELOG.md](CHANGELOG.md) for user-visible changes by firmware version.

## A look at the web interface

**Set up a test, close the browser, and come back to the results.** The ESP32
handles test execution and SD recording; the browser is your control panel,
not a requirement for keeping a test running.

The web interface has two sections: **Tester** (Dashboard, Test runs,
Battery, Manual, Automatic, Internal resistance) and **Administration**
(Overview, Settings, Files, Update, System, and Debug when the debug log is on). The top bar shows the
EBCTester logo, the selected tester model and a dot that flashes for every
valid frame received from the tester.

### Measurements at a glance

Follow voltage, current, and accumulated capacity, then revisit saved runs.
The dashboard combines time-series charts, capacity over time and per
segment, and a segment timeline so you can see how a battery behaved
throughout a test.

<p align="center">
  <a href="docs/images/manual/dashboard.png">
    <img src="docs/images/manual/dashboard.png" alt="Dashboard with voltage and current charts, capacity per segment and segment timeline" width="640">
  </a>
</p>

Click any screenshot to open the full-size image. Expand the sections below
for a tour of the other pages. Screenshots show example settings and test
states, not recommended battery parameters.

<details>
<summary><strong>Explore battery management and test controls</strong></summary>

### Keep your batteries organized

Save battery labels, manufacturer details, nominal capacity, and notes on
the SD card. Battery details are stored with each test run, helping you
identify the cell or pack behind a set of measurements. Batteries with
recorded test runs cannot be deleted; remove those runs on **Test runs**
first. Existing MariaDB backups are not changed.

<p align="center">
  <a href="docs/images/manual/battery.png">
    <img src="docs/images/manual/battery.png" alt="Battery page with the battery form and the saved batteries" width="640">
  </a>
</p>

### Take direct control

Start constant-voltage charging or constant-current / constant-power
discharging from the browser. See live measurements, tester connection
status, and recording progress together; active tests are recorded
automatically.

<p align="center">
  <a href="docs/images/manual/manual.png">
    <img src="docs/images/manual/manual.png" alt="Manual page with live measurements, charging and discharging controls" width="640">
  </a>
</p>

### Let a plan do the repetitive work

Build and save test plans with up to ten steps, combining charge, discharge,
and rest periods, with repetitions. The sequence runs on the ESP32 without an
open browser or a continuous Wi-Fi connection, as long as the device remains
powered. The run state is kept in internal memory; an interrupted plan is not
resumed blindly after a restart.

<p align="center">
  <a href="docs/images/manual/auto.png">
    <img src="docs/images/manual/auto.png" alt="Automatic page with the plan steps and the step editor" width="640">
  </a>
</p>

### Look beyond capacity

Configure a load-pulse test to measure DC internal resistance, with separate
results at 1, 5, and 10 seconds by default. Use a battery with a prepared
state of charge or configure automatic preparation, and keep the results
on SD alongside your other tests.

<p align="center">
  <a href="docs/images/manual/resistance.png">
    <img src="docs/images/manual/resistance.png" alt="Internal resistance page with test parameters, sequence status and results" width="640">
  </a>
</p>

</details>

<details>
<summary><strong>Explore administration, updates, and optional integrations</strong></summary>

### Check the device at a glance

The **Overview** shows device name, firmware version, uptime and memory, and
one card per module with its state: Wi-Fi, SD card, clock, tester, MQTT,
MariaDB and more.

<p align="center">
  <a href="docs/images/manual/overview.png">
    <img src="docs/images/manual/overview.png" alt="Administration overview with device facts and module cards" width="640">
  </a>
</p>

### Access your files without removing the card

**Files** browses the SD card and the internal memory: upload, download,
rename and delete files, and check free space. Measurements stay in the local
SQLite database on the SD card, without requiring a cloud service.

<p align="center">
  <a href="docs/images/manual/sd-card.png">
    <img src="docs/images/manual/sd-card.png" alt="File manager showing the SD card with the SQLite database" width="640">
  </a>
</p>

### Update when you choose

**Update** checks for new firmware and shows the release notes.
Installation requires an explicit action and confirmation; updates are never
installed automatically, and an update is refused while a test or recording
runs. A version that needs a new partition table is shown with a link to the
web flasher instead of being installed.

<p align="center">
  <a href="docs/images/manual/updates.png">
    <img src="docs/images/manual/updates.png" alt="Update page with the available version and the install button" width="640">
  </a>
</p>

### Add conveniences without making them dependencies

**Settings** shows one card per module: network, web interface (login and
password), language, skin, status LED, storage, EBC tester, SD database, and
the optional Home Assistant MQTT and MariaDB modules. MQTT and MariaDB are
off by default and are switched on in their settings cards (restart
required).

The **Status LED** card lists every LED of the chain. Each LED shows
**System** (engine states such as Wi-Fi, update, error), **Tester** (manual
or automatic operation) or is **Off**; LEDs can be added or removed. Default
on the original board: LED 1 = System, LED 2 = Tester.

MQTT provides live values and control for Home Assistant, not a copy of the
SD database; remote plan start is disabled by default. English and German are
built in; further languages and skins can be loaded from files.

<p align="center">
  <a href="docs/images/manual/settings.png">
    <img src="docs/images/manual/settings.png" alt="Settings page with one card per module" width="640">
  </a>
</p>

</details>

## EBC model support

Select and save the tester under **Administration → Settings → EBC tester**
before connecting. The saved model appears in the top bar and in the control
headings even while disconnected. Its charge voltage/current, discharge
voltage/current, and constant-power limits apply to manual commands, plans,
and internal resistance settings, so plans and parameters can be prepared
without a connected tester.

The selection persists across restarts. On first installation select the
model once; there is no assumed default. Changing it is blocked during an
operation, plan, or recording and disconnects an idle tester. Existing plans
and parameters are preserved and checked against the selected limits when
saved or started.

Status-frame identifiers are normalized as the raw byte modulo 100. Firmware
version is decoded from bytes 10 and 11 only for status bytes of at least 100,
then cached for that connection. A mismatch between two supported selected
models displays an error, disconnects the tester, discards pending commands,
and blocks automatic reconnection. Recognized disabled models and unknown
identifiers remain available as read-only telemetry; all control commands are
blocked for them.

All ZKE models in the table below are recognized. Only EBC-A20, EBC-A40L, and
EBC-A50L are currently selectable and enabled; the other known models remain
read-only until their functionality has been confirmed. If you have one of
these models and can verify its operation with EBCTester, please share your
results so it can be considered for enablement.

| Model | Ident (decimal / hex) | Firmware version | Enabled |
| --- | --- | --- | --- |
| EBC-A05+ / EBC-A05 | 5 / `0x05` | 302 / other | No |
| EBC-A10+ / EBC-A10H | 6 / `0x06` | 310 / other | No |
| EBC-A20+ / EBC-A20 | 9 / `0x09` | 311 / other | Only EBC-A20 |
| EBC-A50L / EBC-A40L | 10 / `0x0A` | 311 / other | Yes |
| EBD-M10 / EBD-A10H | 20 / `0x14` | 310 / other | No |
| EBD-M03+ / EBD-M05 / EBD-M03 | 25 / `0x19` | 310 / 315 / other | No |
| EBD-A100L / EBC-A100L / EBD-A100 | 38 / `0x26` | 310 / 311 / other | No |

EBC-A40L and EBC-A50L share ident 10 and are separated by firmware version.
If version is not yet known, the UI shows **EBC-A40L/A50L (Version unknown)**
and uses conservative A40L limits until the next version-bearing frame.
Limits: EBC-A20 18 V / 5 A charge, 30 V / 20 A discharge, 85 W; EBC-A40L
5 V / 40 A, 200 W; EBC-A50L 5 V / 50 A, 250 W.

The protocol encodes setpoints in two base-240 bytes, with current and voltage
setpoints sent in 0.01-unit increments. The numeric range is sufficient for
50 A, but the 10 mA current resolution has not yet been verified on real A50L
hardware. The application does not store a battery-chemistry selection; for
the 5 V models, select settings appropriate for a lithium cell and verify them
against the connected battery before starting.

## Why this project?

ZKE devices are useful and affordable for hobbyists, but their hardware and PC
software are getting older. From my perspective, the software no longer
receives substantial development. Because it is proprietary, I cannot add the
features I need myself.

I wanted a more convenient way to store measurements. The biggest drawback,
however, was having to keep a PC connected throughout a test. Battery tests
can take days or weeks, leaving my laptop tied to the tester instead of
available for other work.

With EBCTester, I can implement the features I want without waiting for the
manufacturer. Storing measurements in a database provides a foundation for
future comparisons across batteries and additional export formats.

Optional MariaDB synchronization allows large datasets to be archived outside
the SD card. After verifying a backup, local runs can be deleted deliberately
without losing their external copies. The software **does not delete local
data automatically**.

I started with ESPHome, but some of my batteries are outside the range of my
home Wi-Fi. I needed a standalone solution that keeps recording there and
can still be operated from a phone through its own Wi-Fi access point.

### From V2 to V3: why ESP32 Engine?

Every ESP32 project needs the same foundation: Wi-Fi with a setup access
point, a web interface with login, settings, firmware updates, an SD card,
languages, status LEDs and a clock. In V2 these parts grew inside EBCTester
and two helper packages. For my next projects I did not want to start from
scratch again, so I moved this foundation into
[ESP32 Engine](https://github.com/Gemelon/ESP32-Engine), a separate set of
reusable modules. EBCTester V3 now contains only what is specific to battery
testing; everything else comes from the engine and improves for all my
projects at once.

-- **Thomas Stoll**

## Available features

- **No continuously running PC:** Manual operations and automatic charge/
  discharge plans run on the ESP32-S3. The browser can be closed.
- **Offline recording:** SQLite on a FAT32 SD card. Recording needs a ready
  SD database, not a home Wi-Fi connection.
- **Browser interface:** served by the device, without a CDN. Charts with
  Chart.js, file manager, skins, English and German built in.
- **Internal resistance:** Configurable load-pulse test with separate results
  at 1, 5, and 10 seconds by default, using measured current. Supports an
  already prepared state of charge or automatic preparation.
- **Optional MariaDB backup:** Transfers test runs and structured resistance
  results to an external database.
- **Optional Home Assistant MQTT:** Publishes recorded measurements and
  accepts validated plan/battery selection and control commands. Remote plan
  start requires an explicit opt-in and is disabled by default.
- **PC dongle bridge:** forwards the manufacturer's PC software to the tester
  unchanged, with a bridge log for diagnostics.
- **Real-time clock:** the DS3231 on the board keeps the time without
  network; NTP synchronizes it when Wi-Fi is available.
- **Debug log over Wi-Fi:** the **Debug** page shows the device log in the
  browser. Off by default; switch it on under **Settings → Debug log**.
- **Manual updates:** New firmware is offered, but installation requires a
  button click and confirmation.
- **Maker mode:** self-built devices enter their pins in the web interface
  instead of building their own firmware.

**Current version:** [![Release](https://img.shields.io/github/v/release/Gemelon/EBCTester)](https://github.com/Gemelon/EBCTester/releases/latest), developed with ESP-IDF 6.0.1 for ESP32-S3.
Additional export formats and cross-battery analysis are possible
extensions, not completed features.

## Architecture

V3 is a set of application modules on top of
[ESP32 Engine](https://github.com/Gemelon/ESP32-Engine), included as the Git
submodule `external/esp32-engine`. The engine provides Wi-Fi, web server,
login, settings, storage (internal LittleFS and SD card), file manager, OTA
updates, languages, skins, status LED, RTC and the debug log page. EBCTester only
adds what is specific to battery testing:

| Module | Component | Purpose |
| --- | --- | --- |
| `tester` | `test_control` | Tester state machine, test plans, recording, UART link |
| `tester_web` | `test_control` | Pages Battery, Manual, Automatic, Internal resistance, Bridge log, tester settings |
| `dashboard` | `battery_dashboard` | Pages Dashboard and Test runs |
| `mqtt` | `ha_mqtt` | Optional Home Assistant MQTT (off by default) |
| `mariadb` | `mariadb_sync` | Optional MariaDB backup (off by default) |
| `ebct`, `mdns`, `brand` | `main` | Update guard, LED function "Tester", `<name>.local`, EBCTester look |

Libraries: `ebc_link` (UART protocol), `battery_database` and `sqlite3`
(SQLite on the SD card), `test_store` (recording queue), `resistance_test`,
`ebct_state` (run state in internal memory).

Details: [docs/ARCHITECTURE_V3.md](docs/ARCHITECTURE_V3.md) and the
[technical reference](docs/TECHNICAL_REFERENCE.md). How the engine works and
how modules are written is described in the
[ESP32 Engine documentation](https://github.com/Gemelon/ESP32-Engine/blob/main/docs/ARCHITECTURE.md).

## Installing the firmware

### With the web flasher (no build environment)

1. Connect the board by USB (data cable) to a desktop computer with Chrome
   or Edge.
2. Open the [web flasher](https://gemelon.github.io/EBCTester/) and click
   **Connect & install**.
3. Tick **Erase device** for a new device and when coming from V2. Leave it
   unticked to repair a V3 device and keep its settings.

### With a release file

Download `EBCTester-<version>-full-install.bin` from the
[latest release](https://github.com/Gemelon/EBCTester/releases/latest) and
write it at address `0x0`. When coming from V2, erase the flash first:

```powershell
esptool.py --chip esp32s3 --port COM5 erase_flash
esptool.py --chip esp32s3 --port COM5 write_flash 0x0 EBCTester-<version>-full-install.bin
```

`EBCTester-<version>.bin` is the update file; it is only used by the update
page of a V3 device.

## Building from source

### Requirements

- ESP32-S3 with **16 MiB flash** and octal PSRAM, such as the
  ESP32-S3-WROOM-1U-N16R8 of the original board.
- ESP-IDF **6.0.1** and Git (VS Code with the ESP-IDF extension, or an
  ESP-IDF terminal).
- Internet for the first build (managed components and the hash-verified
  SQLite archive). The installed device works offline.

### Build and flash

```powershell
git clone --recurse-submodules https://github.com/Gemelon/EBCTester.git
cd EBCTester
idf.py build
idf.py -p COM5 erase-flash      # first installation of V3 only
idf.py -p COM5 flash monitor
```

For an existing checkout run `git submodule update --init --recursive`.
`erase-flash` is needed once because the partition table changed; it also
deletes the settings of V2. The SD card is not touched.

The build uses the ESP32 Engine version the submodule `external/esp32-engine`
points to. While developing the engine at the same time, set the
environment variable `ESP32_ENGINE_DIR` to the engine working copy; every
build then uses it directly, including uncommitted changes:

    setx ESP32_ENGINE_DIR "D:\path\to\ESP32-Engine"   # once; new terminals see it

`idf.py build` prints `ESP32 Engine: <path>` so you can see which one is
used. After setting or removing the variable run `idf.py reconfigure` once.
GitHub Actions does not set it and always builds the submodule version.

Configuration comes from two files: the board file
`external/esp32-engine/boards/ebctester/sdkconfig.defaults` (chip, flash,
PSRAM, partition table, SD card, LED and RTC pins) and the project's
`sdkconfig.defaults` (device name, default passwords, UART pins, update URL,
skin, maker mode). `sdkconfig` is generated locally, not tracked, and takes
priority over the defaults; change settings with `idf.py menuconfig`.

A local build with changes counts the PATCH version in `CMakeLists.txt`
automatically after a successful build. **Building does not flash the device
or start a battery test.**

## Hardware

### Board schematic and main components

The diagram is a functional overview, not a pin-level drawing. The
[complete circuit schematic](docs/EBCTester_Schematic.pdf) is included as a PDF; the
[bill of materials](docs/EBCTester_BOM.md) lists all 26 line items and 57 components,
including manufacturer part numbers and LCSC references (53 SMD, 4 THT).

```mermaid
flowchart LR
  P19["19 V input"] --> B5["U2: 19 V to 5 V buck"]
  P19 -. "input clamp" .-> TVS["D3 input TVS"]
  TVS --> GND["GND"]
  B5 --> OR["D1/D2: Schottky power OR"]
  USB["USB-C VBUS"] --> OR
  OR --> V5["+5 V rail"]
  V5 --> B33["U3: 5 V to 3.3 V buck"]
  B33 --> MCU["U4: ESP32-S3"]
  USB --> ESD["D4: USB ESD protection"]
  ESD --> MCU
  MCU --> SD["J1: microSD"]
  MCU --> RTC["U1: RTC"]
  RTC --> CELL["BT1: backup cell"]
  MCU --> SHIFT["U5: UART level shifter"]
  SHIFT --> UART["J4: UART connector"]
  MCU --> EXP["J3: expansion connector"]
```

| Board section | Key components | Purpose |
| --- | --- | --- |
| Power | AP63205 19 V-to-5 V and AP63203 5 V-to-3.3 V converters; SS34 diodes; SMBJ20A TVS | Powers the board from the 19 V input or USB VBUS and protects the input |
| Controller and USB | ESP32-S3-WROOM-1U-N16R8; USB-C receptacle; USBLC6-2SC6 | Runs the firmware and provides the USB connection with ESD protection |
| Storage and clock | microSD socket; DS3231 RTC; CR2032 holder | Stores measurements and keeps time when main power is removed |
| Serial and expansion | TXS0104E level shifter; 6-pin UART and 14-pin expansion headers | Connects serial signals and provides a reserved expansion header |

### PCB views

These KiCad renderings show the board layout and assembled-board previews; they
are design views, not photographs of a manufactured board. Click an image to
open it at full size.

<p align="center">
  <a href="docs/images/pcb-layout.png"><img src="docs/images/pcb-layout.png" alt="PCB layout view showing tracks, pads, and component labels" width="320"></a>
  <a href="docs/images/pcb-3d-top.png"><img src="docs/images/pcb-3d-top.png" alt="Three-dimensional top view of the assembled EBCTester PCB" width="320"></a>
  <a href="docs/images/pcb-3d-angle-1.png"><img src="docs/images/pcb-3d-angle-1.png" alt="Angled three-dimensional view of the EBCTester PCB" width="320"></a>
</p>

The editable KiCad schematic, PCB layout, and design files are maintained
with the separate hardware project and are not included here. The PDF, BOM,
images, and service-specific assembly BOMs in this repository are the
published board-documentation snapshot.

### Pin assignment of the original board

These are the firmware defaults (board file and project `sdkconfig.defaults`).
On a maker device they are only suggestions; the pins in use are those
entered on **Administration → Hardware**.

| Function | GPIO | Notes |
| --- | --- | --- |
| UART1 to tester TX / RX | 10 / 11 | 9600 baud, 8 data bits, odd parity, 1 stop bit; 5 V via level shifter |
| UART2 to PC dongle TX / RX | 9 / 8 | same settings; only used by the PC dongle bridge |
| SD card, 4-bit SDMMC CLK / CMD / D0 / D1 / D2 / D3 | 6 / 7 / 5 / 4 / 18 / 17 | |
| SD card detect | 13 | active low |
| I2C SDA / SCL (DS3231) | 15 / 16 | INT on GPIO 14 is not used |
| WS2812B LED chain | 48 | 2 LEDs on the board, extension on J5 |
| Maker mode detection | 47 | read on the first start only, see below |

Cards are **never formatted automatically**; exFAT is unsupported.

### PC dongle bridge

To use the manufacturer's PC software, enable **PC dongle bridge** in
**Administration → Settings → EBC tester** (advanced setting) and restart.
The bridge forwards bytes unchanged between UART1 and UART2, without local
commands, auto-connect, or recording. The tester pages are then replaced by
the **Bridge log** page: forwarded bytes per direction with timestamps,
decoded status frames and commands, checksum results, and UART error
counters. The log can be paused, cleared and downloaded as a TSV file; it is
kept in RAM only. Its diagnostics show the idle level of both RX pins and can
send a connect command to the tester or a test text to the PC. End the PC
test before disabling the bridge and restarting.

### Maker mode (self-built devices)

On the first start (and after a factory reset) the firmware reads GPIO 47
without driving it:

- **Driven high from outside** (solder jumper JP1 in its default position on
  the original board): **factory**. The pins of the original board are used.
- **Low, open or unstable:** **maker**. No module uses a GPIO (no UARTs, SD
  card, LEDs, RTC, Wi-Fi station, time server or update check) until the
  pins are entered on **Administration → Hardware** and **Configuration
  active** is saved. Until then only the setup access point and the web
  interface run, and a banner on every page points to the Hardware page.

The result is saved; later starts do not read GPIO 47 again. Activating
checks all pins first: required pins, pins that do not exist, reserved pins
(flash, PSRAM, USB, console) and pins used twice.

## First start and daily operation

1. After installation the device opens the access point `EBCTester-XXXX`
   (last four hex digits of the MAC address). Password: `ebctester`.
2. Connect a phone or computer and open `http://192.168.4.1` or
   `http://EBCTester-XXXX.local/`. Log in with the password `ebctester`.
3. Under **Administration → Settings → Network** enter your Wi-Fi network
   (optional; local operation and recording do not need it). Under **Web
   interface** change the login password, under **Network** (advanced) the
   access point password.
4. Insert a FAT32 SD card, select the tester model under **Settings → EBC
   tester**, create a battery, and connect the tester. Only then start a
   measurement or plan.

With a Wi-Fi network configured, the access point switches on again when the
network is not reachable. The `.local` name works through the access point
and on the router network if the phone or computer supports mDNS; otherwise
use the IP address shown on the Overview page.

Plans support D-CC, D-CP, C-CV, waits, and repetitions. After a restart, an
interrupted plan is not resumed blindly. Stop and Abort remain available;
conflicting start actions are blocked. Recorded runs can be renamed or
deleted on **Tester → Test runs**; running tests are protected, and existing
MariaDB backups remain unchanged.

### Data, backup, and languages

The local database is `ebc_a20.db` in the root folder of the SD card. A
missing card does not block the web interface, but recording requires a
ready database. Invalid database files are preserved, not silently
overwritten. **Settings → SD database → Check database** runs the SQLite
integrity check in the background; it starts only when no test, recording,
update or file transfer is running.

MariaDB is optional and off by default. Switch it on under **Settings →
MariaDB**, restart, and enter host and credentials; transfer requires network
access. The settings card checks the required schema and offers a one-time
migration with separate elevated credentials, which are not saved.
[Migration 006 for DCIR results](sql/006_resistance_results_mariadb.sql) is
included here, **not a complete initial MariaDB schema**. Delete local runs
only after verifying their backup.

English and German are built in. Further languages are JSON files in
`/languages/` on the SD card or in internal memory; see the
[ESP32 Engine language module](https://github.com/Gemelon/ESP32-Engine/tree/main/components/eng_i18n).
Language files of V2 cannot be used.

## Updates and publishing firmware

The update page reads `https://ebctester.gemelon.de/EBCTester.json`. V2
devices read `firmware.json` and therefore never see V3. Installation is
manual after confirmation and is refused while a test or recording runs.
Firmware is installed by update only within one update generation; a version
that needs another partition table or bootloader is shown with a link to the
web flasher.

Public releases are made exclusively by GitHub Actions
(`.github/workflows/firmware.yml`): a push to `main` with a version in
`CMakeLists.txt` that is newer than the latest release creates the GitHub
release (update file, full-install image, update manifest), uploads it to the
update server and publishes the web flasher. Existing versions are never
replaced. Update `CHANGELOG.md` before publishing. Never upload firmware from
a local build. For a local package:

```powershell
cmake -DBUILD_DIR=build -DDESTINATION_DIR=<folder> -P external/esp32-engine/tools/publish_firmware.cmake
```

The deploy job needs the repository secrets `OTA_SFTP_HOST`, `OTA_SFTP_USER`,
`OTA_SFTP_REMOTE_DIR`, `OTA_SFTP_PRIVATE_KEY`, `OTA_SFTP_KNOWN_HOSTS`, and
optionally `OTA_SFTP_PORT`.

## Limitations, safety, and contributions

- Independent hobby project, **not an official ZKE product** or a claim of
  manufacturer support.
- Battery settings and protection limits must match chemistry, wiring, and
  equipment ratings. Software does not replace hardware protection.
  Long-running tests are not automatically safe to leave unattended.
- The web interface uses cookie-based sessions over unencrypted HTTP. Use
  only a trusted LAN or protected access point; never expose it to the
  internet.
- MQTT and MariaDB use unencrypted TCP. Passwords are stored in NVS in plain
  text; NVS/flash are not encrypted by default. Protect serial access.
- The update checks size and SHA256, which is not a signature. Secure Boot,
  signed firmware, and flash/NVS encryption are separate deployment
  decisions.
- Check SD cards, power, and backups. No guarantee of measurement accuracy,
  loss-free storage, or fitness for a particular purpose.

Reports and contributions are welcome. Include board, firmware version,
reproduction steps, and sanitized logs. Never publish passwords, tokens, or
private measurements in issues or commits. Test changes to protocol, schema,
and safety limits. See [AGENTS.md](AGENTS.md) for the development rules.

## Tests

Before finishing a change: `idf.py build` without warnings and

```powershell
python external/esp32-engine/tools/check_i18n.py --project .
```

without missing German texts. The host tests in `tests/` were written for V2
and are being ported; many of them do not run against V3 yet. Engine host
tests are in the ESP32 Engine repository.

## License and authorship

**Copyright 2026 Thomas Stoll.** Original code and documentation in EBCTester
and ESP32 Engine are licensed under **[Apache License 2.0](LICENSE)**.
Commercial use, changes, and sale are permitted under its terms. Its warranty
and liability disclaimers apply. It does not grant rights to third-party
trademarks.

[NOTICE](NOTICE) contains project attribution. Source files have SPDX
copyright/license headers; commentless formats are covered by
[.reuse/dep5](.reuse/dep5). This does **not** relicense third-party code.

## Third-party components and licenses

This project builds on others' work. Their copyrights, license texts, and
disclaimers remain intact; dependencies are not presented as original project
code or blanket-relicensed. See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)
for provenance and distribution obligations.

| Component | Author / origin | License |
| --- | --- | --- |
| Chart.js 4.4.9 | Chart.js Contributors | MIT - [original text](components/battery_dashboard/assets/CHARTJS-LICENSE.md) |
| @kurkle/color 0.3.2, included in Chart.js | Jukka Kurkela | MIT - [original text](components/battery_dashboard/assets/KURKLE-COLOR-LICENSE.md) |
| SQLite 3.53.4 | SQLite authors | [Public Domain](https://sqlite.org/copyright.html); separately downloaded amalgamation |
| ESP-IDF 6.0.1 | Espressif Systems and contributors | Apache-2.0 for original Espressif code; [SDK license](third_party/licenses/esp-idf/LICENSE); other SDK parts in [third_party/licenses/](third_party/licenses/) |
| cJSON 1.7.19~2 | Dave Gamble and cJSON contributors | MIT - [original text](third_party/licenses/cjson/LICENSE) |
| espressif/mdns 1.15.1 | Espressif Systems | Apache-2.0 - [original text](third_party/licenses/mdns/LICENSE) |
| espressif/mqtt 1.1.0 | Espressif Systems | Apache-2.0 |
| joltwallet/littlefs 1.23.4 (with littlefs) | Brian Pugh; Arm Limited and littlefs contributors | MIT; littlefs BSD-3-Clause |

[dependencies.lock](dependencies.lock) records the managed versions. The
inventory of SDK and toolchain licenses is in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md); review it for different SDK
versions or new components.
