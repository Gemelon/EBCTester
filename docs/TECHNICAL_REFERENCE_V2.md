<!-- SPDX-FileCopyrightText: 2026 Thomas Stoll
     SPDX-License-Identifier: Apache-2.0 -->

# EBCTester technical reference – V2 (archived)

> [!NOTE]
> This document describes **firmware 2.x** (OTA Suite, SD Card Manager,
> Maker Settings). It is kept for V2 devices and is no longer updated.
> The reference for the current firmware is
> [TECHNICAL_REFERENCE.md](TECHNICAL_REFERENCE.md).

Implementation details for firmware 2.0.0. Commands and file paths below
are relative to the project root. For operating instructions, see the
[Factory User Manual](EBCTester_Manual_Factory_EN.pdf) or
[Maker User Manual](EBCTester_Manual_Maker_EN.pdf). For purpose,
setup, safety and licensing, see [README](../README.md) and
[third-party notices](../THIRD_PARTY_NOTICES.md).

## Hardware schematic

The [complete circuit schematic (PDF)](EBCTester_Schematic.pdf) is accompanied by this
functional overview, which is not a pin-level drawing. Component references
match the [bill of materials](EBCTester_BOM.md), which has 26 line items and 57
components (53 SMD, 4 THT). PCB layout and assembled-board renderings are in the
[README hardware overview](../README.md#pcb-views).

```mermaid
flowchart LR
  P19["19 V input"] --> B5["U2 AP63205: 19 V to 5 V"]
  P19 -. "input clamp" .-> TVS["D3 SMBJ20A"]
  TVS --> GND["GND"]
  B5 --> OR["D1/D2 SS34 power OR"]
  USB["USB-C VBUS"] --> OR
  OR --> V5["+5 V rail"]
  V5 --> B33["U3 AP63203: 5 V to 3.3 V"]
  B33 --> MCU["U4 ESP32-S3-WROOM-1U-N16R8"]
  USB --> ESD["D4 USBLC6-2SC6"]
  ESD --> MCU
  MCU --> SD["J1 microSD socket"]
  MCU --> RTC["U1 DS3231 RTC"]
  RTC --> CELL["BT1 CR2032 backup"]
  MCU --> SHIFT["U5 TXS0104E"]
  SHIFT --> UART["J4 6-pin UART header"]
  MCU --> EXP["J3 14-pin expansion header"]
```

The 19 V input is stepped down to 5 V by U2; USB VBUS and the converter
output are diode-ORed onto the 5 V rail. U3 derives 3.3 V for the ESP32-S3
and other logic. D3 protects the 19 V input, while D4 protects USB data lines.
The microSD socket stores measurements, and the DS3231 keeps time using the
CR2032 backup cell. UART signals pass through the TXS0104E level shifter
before reaching J4; J3 is a reserved expansion header whose pins are not yet
assigned.

Firmware pin assignments and the default UART/SD connections are listed in
[Default connections](../README.md#default-connections). Verify that the
configured pins match your hardware. Editable KiCad sources, the PCB layout,
and assembly files are maintained with the separate hardware project and are
not included in this repository; the schematic, BOM, and board-image snapshot
are included here.

## EBC model selection, verification and limits

Each 19-byte status frame carries the raw model identifier at byte index 16
(zero-based); the original software normalizes it with `raw % 100`. The XOR
checksum covers bytes 1 through 16 and is validated before any payload is
used. EBC-A20 status frames may transmit XOR values `0xF0` through `0xFF`
with the high nibble cleared (`0x00` through `0x0F`) to avoid frame markers.
Both the raw XOR and this narrowly defined variant are accepted; all other
checksum mismatches remain invalid. The checksum position is read as data,
even when a raw checksum equals `0xFA` or `0xF8`.
Firmware bytes 10 and 11 encode `B10 * 240 + B11`, but only when the
status byte is at least 100. The latest valid version is cached for the
connection. The configured model is saved as the `model` byte in the `tester`
NVS namespace through
`POST /api/tester/model` (`{"model":9}` or `{"model":16}`), protected by the
same settings authorization and CSRF checks as other settings.
EBC-A50L uses selection value `10`. The A40L value `16` remains as a legacy
selection value; its protocol ident is decimal 10 (`0x0A`), not `0x10`.
It is selected under **Administration > Settings > EBC tester**.
No default model is assumed on first use or upgrade; selection is required
before connecting or saving model-dependent plans and resistance settings.

| Ident (decimal / hex) | Firmware version | Detected model | Enabled |
| --- | --- | --- | --- |
| 5 / `0x05` | 302 | EBC-A05+ | No |
| 5 / `0x05` | Other or unknown | EBC-A05 | No |
| 6 / `0x06` | 310 | EBC-A10+ | No |
| 6 / `0x06` | Other or unknown | EBC-A10H | No |
| 9 / `0x09` | 311 | EBC-A20+ | No |
| 9 / `0x09` | Other or unknown | EBC-A20 | Yes |
| 10 / `0x0A` | 311 | EBC-A50L | Yes |
| 10 / `0x0A` | Other known version | EBC-A40L | Yes |
| 20 / `0x14` | 310 | EBD-M10 | No |
| 20 / `0x14` | Other or unknown | EBD-A10H | No |
| 25 / `0x19` | 310 / 315 / other | EBD-M03+ / EBD-M05 / EBD-M03 | No |
| 38 / `0x26` | 310 / 311 / other | EBD-A100L / EBC-A100L / EBD-A100 | No |

Every model listed above is recognized by the firmware. Only EBC-A20,
EBC-A40L, and EBC-A50L are enabled for selection and control. The remaining
known models stay read-only pending confirmation of their functionality.
Users who can test one of these models with EBCTester are encouraged to share
their results so the model can be considered for enablement.

Ident 10 without a cached firmware version is shown as
**EBC-A40L/A50L (Version unknown)** and uses the conservative A40L limits
until the version is available. The selector can distinguish A40L from A50L
after the firmware version resolves the shared ident. Recognized but disabled
models and unknown identifiers remain visible as telemetry, but cannot issue
control commands. Unknown identifiers include their normalized ident and
firmware version in the status display and warning log.

The enabled A20 profile remains 18 V / 5 A charge, 30 V / 20 A discharge,
85 W. The A40L profile is 5 V / 40 A in each direction, 200 W; A50L is
5 V / 50 A in each direction, 250 W. The protocol's 0.01 A setpoint resolution
has not been verified on physical A50L hardware.

All manual charge/discharge requests and test-plan steps are checked against
the saved model before queueing or starting. Constant-power requests must
also fit the model's maximum current at the configured cutoff voltage.
Internal-resistance parameters are checked against the same charge, discharge,
voltage and power limits, in addition to the existing timing and measurement
checks. The browser receives the active limit profile and updates numeric form
bounds; server-side validation remains authoritative. The saved profile remains
active without a tester connection, allowing offline plan and parameter setup.
Before selection, the UI uses conservative bounds but connections and
model-dependent saves are blocked. No battery-chemistry
field exists in the current data model; users of A40L/A50L must select
lithium-cell settings and remain within the 5 V profile.

The selected model is exposed in the top navigation beside the EBCTester logo
and replaces the fixed model name in the primary section subtitle and manual
control description, including after disconnecting and restarting.
`GET /api/tester/settings` exposes the configured `model`;
`GET /api/tester/status` exposes it as `link.model`, `hasModel`, `modelName`,
`modelKnown`, and `limits`. The actual identifier is reported separately as
`detectedModel` / `hasDetectedModel`, with `modelMismatch` and `error` for a
rejected connection.

The link checks the identifier in every valid frame, including auxiliary
frames, before reporting a connection or delivering data to the recorder,
plan executor or measurement callbacks. A mismatch clears connection and
measurement state, discards pending commands and sends Disconnect immediately
after the rejected frame. Its error remains visible; further frames are
ignored and automatic reconnection is suppressed until an explicit Connect
retry or a changed selection. A mismatch during an existing connection also
uses the normal connection-loss callback to interrupt operations.
Changing the selection is blocked during an operation, pending command, plan
or recording. An idle connection is disconnected at the next valid frame;
auto-connect, if enabled, subsequently verifies the new selection.
Existing plans and parameters are preserved, not silently clamped or rewritten.
The dashboard synchronizes the model subtitle after shared-shell DOM updates,
before the browser paints, so independent status polls cannot display the
shell's static model name between updates. Administration subtitles are left
unchanged, and language changes use the current translated subtitle template.

Run `python tests/ebc_link_test.py` in a host C/C++20 compiler environment to test
the actual link, model and controller implementation with mocked UART, NVS,
clock, recorder and task services.
It covers all 256 XOR checksum values and rejection of every invalid checksum
byte, folded checksums, marker-valued checksums, chunked UART streams,
connection continuity, matching/mismatching and auxiliary frames,
pending-command discard, automatic retry lockout, explicit retries, selection
changes, disconnects, timeouts, offline validation at exact model limits,
selection persistence/reload, storage failures and active-operation locks.
`node --test tests/tester_settings.test.js
tests/dashboard.test.js tests/validation.test.js` checks selection saves,
authorization headers, error reporting, disconnected model labels and form bounds.

Numeric inputs in Manual, Automatic and Internal resistance use persistent
inline validation messages when a field loses focus. Touched fields are
revalidated when dependent setpoints or model limits change. Invalid forms
cannot submit start/save requests. Regular status polling does not rewrite
unchanged numeric bounds or dismiss validation messages; native transient
validation popups are replaced by accessible feedback below each field.

### Branch builds and BIN files

Firmware versions use `major.minor.build`. New versions must always be greater
than the latest published one (for example, `1.99.21` to `2.0.0`). Set
`PROJECT_VER` before the first release build and retain it for retries until
publication succeeds.

Firmware builds default to size optimization (`CONFIG_COMPILER_OPTIMIZATION_SIZE`,
`-Os`). With the installed Xtensa GCC 15.2.0 toolchain, debug optimization
(`-Og`) reproducibly crashes during register allocation in the ESP-IDF RGB LCD
driver. The same source compiles successfully with `-Os`; no SDK source patch
is required.

Git branches contain source changes, not separate firmware files. A build
produces `build/EBCTester.bin` from the checked-out branch, so do not treat a
BIN from `main` as the build for `multi-model-support`. Keep test builds
versioned and publish them as immutable, versioned files; do not overwrite a
published version with different firmware bytes. After merging or rebasing
changes from `main`, rebuild and validate the resulting branch before testing.
Only flash a test BIN deliberately; automated validation does not flash
hardware.

## UI languages and SD template

The header language selector supports built-in **English** and **Deutsch**.
English is the fallback for every missing translation. On the first visit,
a German browser selects German; other browser languages select English.
The selection is saved per browser, not in device NVS. Switching language
asks for confirmation and reloads the page: unsaved form edits are lost, but
the firmware's running test/plan is not stopped.

All authored tabs, forms, chart labels, confirmations and status/error messages
use the same catalog, including lazily loaded tabs. Backend protocol messages
are emitted in English and translated at their UI display points; old German
protocol messages remain recognized. User-entered battery labels, plan names,
manufacturers, notes and filenames are never translated. Raw stored notes and
third-party diagnostic details remain as recorded.

The complete, ready-to-copy template is
[`sd_card/languages/en-custom.json`](../sd_card/languages/en-custom.json).
Copy it to **`/languages/en-custom.json` at the SD card root** (the ESP mount
path is normally `/sdcard/languages/en-custom.json`). Alternatively, create
the `languages` folder and upload the file using **Administration → SD card**.
Then reload the page or use **Settings → Language → Reload languages**.
It appears as **English (SD template) (SD)** in the selector.

To add a language:

1. Copy the template, for example as `fr.json`.
2. Set `"code": "fr"` and `"name": "Français"`.
3. Translate only values in `"strings"`; keep all keys unchanged.
4. Preserve placeholders such as `{p0}`, `{p1}`, `%u` and `%s`.
   Named placeholders may be reordered; printf placeholders must retain order
   and types. They carry measurement values and diagnostic parameters.
5. Save as UTF-8 without BOM, upload to `/languages/fr.json`, then reload.

Partial files are supported: omitted keys fall back to built-in English,
not to the previously selected language. Files named `en.json` or `de.json`
with matching codes replace that built-in language's texts while present on
the card. Additional codes create additional choices. Remove a file and reload
to restore the built-in language. No firmware rebuild is needed for SD edits.
Unknown keys are ignored for forward compatibility.

A Filipino (Tagalog) SD test catalog is provided as
[`sd_card/languages/fil.json`](../sd_card/languages/fil.json). Upload it as
`/languages/fil.json`, reload languages and select **Filipino (Tagalog) (SD)**.
It translates navigation, common forms, measurement labels and SD operations.
This is a partial catalog: untranslated detailed messages remain in English,
also exercising the per-key fallback. For a quick SD-loading check, the
language label becomes **Wika**, the battery tab **Baterya**, and the primary
section **Tagasubok ng baterya**. Filipino is not embedded in the firmware.

Limits: at most **16 JSON files**, **128 KiB per file**, **1024 string entries**,
**4096 UTF-8 bytes per value**, and **80 bytes for the display name**.
Codes use lowercase ASCII letters, digits and hyphens, start with a letter,
do not end with a hyphen and have at most 24 characters. Use normal language
tags (`fr`, `es`, `en-gb`) for appropriate date/number formatting.
Bad JSON, wrong metadata, non-string values, unavailable selected files and
placeholder mismatches are shown as warnings; an unusable selected language
falls back to English. Translations are assigned using `textContent` and
safe attribute setters, never inserted as HTML or executed as scripts.

English/German resources and the browser runtime are bundled in the shared
`ota-suite/components/web_interface` component. This project seeds the
SD-language setting from SDK defaults and passes its NVS value to the shared
web component. `ui_localization` is registered only with active configuration.
SD language reads hold the same storage lock as SQLite;
no card is formatted and the database schema is unchanged.

Validation: `node tests\ui_languages_test.js` checks catalog coverage, English
fallback, German, partial overrides, malformed values, placeholders, safe text,
persistence and the standalone shared UI. The optional local browser fixture
`python tests\ui_language_fixture.py` serves only `127.0.0.1:8766` and never
connects to the tester, SD card or MariaDB.

## Home Assistant MQTT commands

The optional MQTT integration subscribes to `<topic_prefix>/command` only
when an application command callback is registered. It accepts exactly one
JSON object using one of these forms:

```json
{"command":"start_plan"}
{"command":"stop"}
{"command":"abort"}
{"command":"select_plan","name":"Plan name"}
{"command":"select_battery","name":"Battery label"}
```

Plan and battery selection loads an existing entry from the SD database and
applies it through the same test-control functions used by the web interface.
Starting the selected plan is ignored unless **Allow remote start commands**
is enabled in **Settings → Home Assistant MQTT** in the device web interface;
the option defaults to off. Stop and Abort are not
gated by that option. MQTT cannot write free setpoints or create database
entries. Invalid, unknown, fragmented or oversized command messages are
ignored. Commands are dispatched on a separate worker task so database
selection does not block the MQTT event task. If its bounded queue fills,
Stop and Abort take priority over queued commands.

Use a dedicated broker account with permissions restricted to the device's
command and state topics. MQTT uses unencrypted TCP by default.

## Debug log over Wi-Fi

The `debug_log` component mirrors the ESP-IDF log output into a ring buffer
of **500 lines** (159 characters each) and exposes it in a **Debug** tab of
the web interface, so a running device can be observed without a USB cable.

- The hook is installed as the first statement of `app_main()`, forwards every
  message to the console unchanged, and then copies it into the buffer. Because
  the log framework emits a message in several chunks, lines are assembled and
  committed on each newline; ANSI colour codes are removed.
- The buffer lives in PSRAM and is protected by a spinlock. The hook never
  allocates, never waits and never calls back into the logging system, so it
  cannot delay recording, test plans, the web UI or SD access. Capturing holds
  the lowest priority of all buffer users: the hook tries the spinlock once and
  discards the chunk when a reader or a clear request holds it instead of
  spinning. Discarded chunks are counted and published as `dropped` by the
  status and log endpoints, and the Debug tab shows the count. When a line is
  longer than the limit it is truncated, and the oldest line is overwritten
  once the buffer is full.
- Capturing is **disabled by default**. The setting lives in NVS namespace
  `debug_log`, key `enabled`, and is applied right after `device_app_start()`.
  Until then capturing is active, so start-up messages are available when the
  feature is enabled. Disabling releases the buffer (about 80 KB).
- Bootloader output and anything logged before `app_main()` — as well as plain
  `printf()` output — is only visible on the USB console.

| Endpoint | Method | Purpose |
| --- | --- | --- |
| `/api/debug/status` | GET | Buffer cursor and the persisted enable flag |
| `/api/debug/settings` | POST | `{"enabled":true\|false}`, saves and applies |
| `/api/debug/log?after=<seq>&max=<n>` | GET | Up to 120 lines newer than `seq` |
| `/api/debug/clear` | POST | Drops buffered lines, returns the new `nextSeq` |

All endpoints require an authenticated session; the POST routes additionally
require the CSRF token. The browser polls once per second and detects buffer
overruns from the reported `firstSeq`. The Debug tab is hidden while the
feature is disabled: `web_interface_extension_t` gained an optional `visible`
callback that removes an extension from `/api/status`, and `app.js` removes
tabs that are no longer reported.

Log lines can contain network names, file names and settings, but never
passwords. Only logged-in users can read them.

## Setup and migration

Use the ESP-IDF VS Code extension, target **esp32s3**. The starter package's
components are imported through `EXTRA_COMPONENT_DIRS`. Configure the AP
password, SNTP server, manifest URL, HTTP opt-in and LED GPIO directly through
their OTA Suite settings. The legacy `BATTERY_*` Kconfig options and their
fallback mappings have been removed. Station credentials and a generated AP
password remain in the same `network` NVS namespace and are not erased.
New builds use the `ebct-XXXXXX` setup AP name and enable the onboard LED on
GPIO 48.

The local, untracked `sdkconfig` takes priority over `sdkconfig.defaults`.
Each application build depends on ESP-IDF's `save-defconfig` target, which
exports the effective configuration to the tracked defaults file. Commit this
export so clean GitHub builds use the same board settings. CI checks that its
own export does not change the committed defaults and tests FactoryMode startup
using a fresh configuration generated from those defaults.
Use menuconfig to change settings; deleting generated entries does not remove
their Kconfig definitions. Firmware defaults seed a new device configuration,
but do not replace an existing valid `ebc_cfg/config` NVS blob.

In menuconfig:

- **EBCTester → DS3231 real-time clock** seeds the optional RTC settings:
  INT GPIO14, I2C SDA GPIO15, I2C SCL GPIO16. FactoryMode always enables RTC;
  MakerMode defaults to off and can enable it in Maker Settings.
  Changes take effect after restart.
- **EBCTester → Home Assistant MQTT → Enable MQTT component** enables MQTT.
  Broker settings and remote-start permission are configured on the device
  under **Settings → Home Assistant MQTT** after the firmware is installed.
- UART pins and baud rates, measurement averaging, and SD recording-buffer
  settings are grouped under their corresponding **EBCTester** submenus.
- **OTA Suite update checks → Fixed firmware manifest URL**:
  your deployment URL, e.g. `https://updates.example.org/BatteryTester/firmware.json`.
- HTTP requires **OTA Suite firmware updates → Allow unencrypted HTTP OTA**.
  Fresh configurations default to HTTP disabled. HTTPS always retains CA,
  hostname and certificate date validation, including when HTTP is allowed.
- **OTA Suite network**: optional AP/admin password (8–63 characters)
  and SNTP server. An empty password setting uses the stored password or
  generates and persists one in NVS. NVS errors never silently erase settings.

### Optional RTC and device clock

The central `ebc_cfg/config` blob version **2** appends `rtc.enabled`,
`rtc.int_gpio`, `rtc.sda_gpio`, and `rtc.scl_gpio`. Valid version-1 blobs are
CRC-checked and migrated without resetting credentials, mode, activation,
or other settings. FactoryMode forces RTC enabled on initial setup, load
(including existing version-2 configurations), migration and save. FactoryMode
also enforces original-board RTC pins (INT/SDA/SCL = GPIO14/GPIO15/GPIO16);
corrected settings are persisted and validated with RTC active.
MakerMode defaults to off, preserves saved RTC selections and remains off when
migrating from version 1. The obsolete SDK RTC-enable switch is no longer used;
the mode determines activation defaults.
Configuration read/write blobs and save candidates are allocated on the heap,
not the task stack. The read buffer is freed before persisting a migration to
avoid overlapping large buffers during startup. Allocation failures are logged
and returned without resetting NVS; temporary buffers are cleared and released.
Inactive configurations never initialize the RTC or I2C bus.
Enabled RTC pins participate in the existing reserved-pin and uniqueness
validation. SDA/SCL are mandatory output-capable pins; INT is optional and
reserved as an input, without alarms or deep-sleep wakeup.

`main/rtc_clock.c` owns a 100 kHz ESP-IDF master I2C bus and DS3231 device at
7-bit address `0x68`. Transfers time out after 100 ms. Register reads use the
DS3231's buffered time snapshot. Calendar validation covers BCD, 12/24-hour
format, century, month lengths and leap years; valid UTC starts at 2024-01-01.
The oscillator-stop flag (OSF) rejects untrusted time and is cleared only after
writing NTP time. EOSC is cleared to allow battery operation; square-wave and
alarm interrupt outputs are disabled. External pull-ups to 3.3 V are required.

Startup reads RTC time before application recording/network services start.
The network manager supplies a nonblocking NTP callback and an optional
six-hour SNTP interval. The callback only notifies the low-priority RTC task:
SNTP already sets device time, then the task writes UTC to the RTC. After six
hours without a new NTP notification, the task reads RTC time into the device
clock. A pending NTP notification takes priority over an in-flight RTC read.
I2C failures or invalid RTC time are logged, leave the existing clock intact,
and do not prevent network/UI/recording startup.
An enabled but absent RTC therefore falls back to NTP; subsequent scheduled
operations retry the RTC. Without both sources, UTC remains unavailable and
the recorder continues its existing uptime-based behavior.

The optional shared-web `get_clock_utc` callback adds `clockEnabled` and
`clockUtc` (UTC epoch seconds, zero when unavailable) to authenticated
`GET /api/status`. Header time/date are right of EBC RX. The browser uses
device UTC plus monotonic elapsed time and its own time zone/daylight-saving
rules; it never substitutes its own wall clock. After 15 seconds without a
fresh device status, time/date become placeholders.
RTC-disabled devices retain their existing SNTP interval and synchronization.

Host-only verification after an ESP-IDF build, using its Python environment
and a host C/C++ compiler (MSVC developer shell on Windows):

```powershell
python tests\rtc_clock_test.py
python tests\ebc_config_test.py
python tests\ebc_config_web_test.py
node --test tests\rtc_clock.test.js tests\maker_settings.test.js tests\web_interface.test.js
```

After building in the ESP-IDF ESP32-S3 environment, run
`python tests\ebc_config_stack_test.py` to verify that actual compiled
configuration stack frames stay within 256 bytes. This catches large local
buffers that native tests with desktop-sized stacks cannot detect.

Original-board RTC, backup-cell retention and six-hour hardware operation
still require physical validation. The tests never flash or start a battery test.

For initial provisioning, install the partition table and rollback-enabled
bootloader serially. This project requires a **16 MiB flash** module, such as an
ESP32-S3 N16R8. The two OTA app slots each have **0x570000 (5,701,632) bytes**
and the `storage` data partition has **0x500000 (5 MiB)**. It is reserved for
LittleFS but is not mounted or used by the application yet.
Changing the partition table cannot be done through OTA; install the new
partition table and firmware over USB. Back up important device settings before
repartitioning, and verify the exact module marking before flashing.
Existing `sdkconfig` selections take priority over defaults.

Connect to `ebct-XXXXXX` using the configured AP password,
open **http://ebct-XXXXXX.local/** (or **http://192.168.4.1**), log in as **admin** with the initial
web password **ebctester** (or the password saved in Login Settings),
and enter WLAN credentials. The protected AP remains a recovery path; channel
changes can briefly interrupt AP access. The UI also displays the station IP.

The project remains compatible with the existing manifest and immutable release
layout. Firmware **1.3.35** removes machine-specific defaults for new
installations; existing local `sdkconfig` and saved NVS settings are preserved.

When the optional MQTT component is compiled in, configure the broker from
**Settings → Home Assistant MQTT** in the device web interface. Host, port,
username, password, topic prefix, measurement expiry interval and remote-start
permission are stored on the device in NVS, so release builds do not contain
the end user's broker credentials. The password is not returned by the settings
API. Saving applies settings and starts or stops the client; **Test connection**
retries the saved settings and the page reports connection status. Broker
traffic is unencrypted TCP by default; restrict the broker account's topic
permissions.

Device discovery publishes a retained message to
`homeassistant/device/ebctester_<wifi-station-mac>/config` with the required
`dev` (device) and `o` (origin) mappings. Home Assistant rejects messages
missing the origin or containing an unsupported root-level `name`; the
device name is provided inside `dev`. To inspect discovery in Home Assistant,
configure the MQTT broker entry under **Settings → Devices & services → MQTT**,
listen to `homeassistant/#`, then select **Test connection** on the tester.
Check Home Assistant's system logs if discovery arrives but no device appears.

Recorded voltage, current and capacity are handed off without waiting for
network I/O and published by the MQTT task as non-retained QoS 0 messages on
`<topic_prefix>/state`. Disconnects discard pending measurements; no MQTT
outbox is used for live samples. A busy handoff skips a sample instead of
blocking the database writer. Without newly recorded samples, measurement
entities become unavailable after three times the configured recording
interval. Mode, plan status, connection, battery and result entities are
currently discovered but do not yet receive state updates.

### Local hostname and service discovery

`main/local_discovery.c` starts Espressif mDNS after the network and web server
have started. It reuses `network_manager`'s AP SSID as both the hostname and the
`_http._tcp` service instance on port 80. The default name `ebct-XXXXXX` uses
the last three bytes of the SoftAP MAC, preserving leading zeros. It does not
depend on the SD card, assigned IP or database device ID. DNS names are
case-insensitive, so lowercase suffixes work too.

The managed mDNS component handles the default AP and station interfaces and
network address changes. The device remains accessible by IP if discovery
fails; startup failures are logged and do not stop the web UI or recording.
Name resolution requires client mDNS support and local multicast connectivity
(UDP 5353); it is not guaranteed across guest networks, VLANs or VPNs. Direct
AP access still uses `192.168.4.1` as the fallback. Different device APs remain
separate networks; mDNS does not make them simultaneously reachable through
one Wi-Fi connection.

The `ebct` prefix is a build setting, exported to `sdkconfig.defaults`, rather
than a stored NVS setting. Updating from the old `BatteryTester` prefix changes
the AP SSID but preserves its MAC suffix and saved credentials.
Host verification: `python tests\local_discovery_test.py` in a host C compiler
environment. Tests cover two device names and cleanup/error propagation during
mDNS startup; actual multicast resolution on phones and routers requires
hardware validation.

## SD card

The V2 `sdkconfig` selects SPI at 10 MHz: CLK=GPIO6, MOSI=GPIO7, MISO=GPIO5
and CS=GPIO17. The configured card-detect input is GPIO13. The alternative
4-bit SDMMC mapping is CLK=GPIO6, CMD=GPIO7, D0=GPIO5, D1=GPIO4, D2=GPIO18
and D3=GPIO17. Both bus modes support configurable pins and a 10 MHz clock.
Card detection defaults to active low, matching the original board's switch.
`CONFIG_SD_CARD_MANAGER_CARD_DETECT_ACTIVE_HIGH` selects active-high detection;
the same boolean is stored as `sd.card_detect_active_high` and exposed as
**Card detect active high (off: active low)** in Maker Settings. It applies to
both SDMMC and SPI after restart. GPIO `-1` bypasses detection and assumes a
card is present, regardless of polarity. The detect input retains its internal
pull-up; active-high wiring must drive a stable low level when no card is present.
Four consistent samples at 250 ms intervals still debounce insertion/removal.
Configuration structure version 3 uses the former SD padding byte for this
boolean without shifting existing fields. Version 1/2 blobs are CRC-checked
before migration and retain active-high behavior and all other saved settings.
For an existing active-low board, clear the checkbox and configure its actual
detect GPIO instead of the former `-1` workaround. New/reset configurations use
the menuconfig default (active low unless overridden).
Ensure the chosen pins are available on the board and use suitable external
pull-ups on the SD signal lines (3.3 V only).

Format cards as FAT32. The ESP-IDF 6.0.1 bundled FatFs configuration disables
exFAT, which this component therefore does not support. FatFs API UTF-8 encoding
is enabled for international file names. An unavailable or unformatted card is
reported in the SD card tab and is never automatically formatted; it does not
block OTA or normal device startup. The tab supports folder listing, upload,
download, empty-file/folder creation, rename/move and deletion of files or
empty folders.

SDMMC and SPI host transactions are monitored for timeouts, CRC errors, invalid
responses and generic transfer failures. A runtime transfer error immediately
marks the card unavailable and blocks new storage acquisitions. The current
access retains the shared lock until its files are closed; only then can the
background task unmount and reinitialize the card. Retry delays grow from 1 to
30 seconds after unsuccessful attempts. The configured bus, clock and card
contents are preserved; failed reads/writes and database transactions are not
automatically replayed. SQLite can recover its rollback journal on the next
database open, but interrupted writes still require backups and hardware checks.
Initialization probe failures and filesystem-only errors such as a full card
do not independently trigger runtime recovery. A filesystem-unregistration
failure requires a device restart, avoiding reuse of a card freed by ESP-IDF.

## Battery test database

`battery_database` creates `/sdcard/ebc_a20.db` when a card is mounted; if the
device boots without a card, it waits and initializes the database after card
insertion. It never formats the card or deletes an existing database. SQLite
schema follows the current MariaDB base schema after migrations 001–005: the six
tables `ebc_test_plan`, `ebc_test_plan_step`, `ebc_battery`, `ebc_test_run`,
`ebc_run_segment` and `ebc_measurement`, plus `ebc_measurement_view` and the
same column names. A separate `ebc_schema_metadata` table stores SQLite's
application schema version; startup validates it and the expected schema
objects. SQLite and MariaDB require different physical column types, but the
logical fields are kept aligned for the existing synchronizer; DCIR adds schema version 2.

SQLite database and rollback-journal writes now use the SD-backed FATFS VFS.
The database component enables `synchronous=FULL`, real `fsync()` calls, foreign
keys, and SQLite's integrity check. The VFS does not claim SD atomic-write
capabilities, and database operations must continue to hold the shared SD lock.
If the database file has no valid SQLite header, startup preserves it under an
`ebc_a20.db.invalid-XXXXXXXX` name before creating a fresh database; it never
silently truncates or deletes that file.

Database initialization runs in a low-priority background task, so
an unavailable or slow SD/database does not hold up the web interface. The
database task retries while the card is unavailable; a database error on a
mounted card is reported once and stops initialization rather than repeatedly
renaming and recreating the database file.

Measurements from the EBC-A20 are recorded by `test_store` (see "EBC-A20
tester"); MariaDB backup is described below.

## Measurement dashboard (offline)

The `battery_dashboard` component adds the **Measurements** tab to the web UI. All
data comes from the SQLite database on the SD card and Chart.js 4.4.9 is served
from flash (`/ui/dashboard/chart.js`, MIT license in
`components/battery_dashboard/assets/CHARTJS-LICENSE.md`), so the page works
on the setup AP without internet. It shows battery/run selection, cards for
current, voltage, capacity and status, voltage/current and capacity charts per
segment, capacity per segment, and the segment timeline. Running tests refresh
every 15 seconds.

If loading the run list fails (for example while the SD card is missing or the
database is initializing), the visible page retries every 15 seconds. The
error remains visible until a request succeeds, then disappears or is replaced
by the empty-list message. A successful manual refresh also cancels the retry.

| Endpoint | Purpose |
| --- | --- |
| GET `/api/db/runs` | Batteries and up to 300 newest test runs |
| GET `/api/db/run?id=` | Run, battery, segments and last measurement |
| GET `/api/db/measurements?id=&max=` | Chunked series `[segment, uptimeMs, epochMs, I, U, Ah]`, stride-sampled to `max` (200–6000, default 1500) keeping segment boundaries |

The dashboard is read-only. Demo-data generation and run deletion are not
available; their former POST endpoints are no longer registered. Existing
stored runs, including previously generated demo data, remain unchanged.

The tab order and primary tabs come from NVS; SDK configuration is used only
to seed a new configuration. Maker devices can edit them in **Maker Settings**.
The first configured available tab opens on page load. Inactive Maker devices
open Maker Settings first regardless of the stored tab order.

The header and browser title use the firmware project name **EBCTester**.
The top menu splits tabs into **Battery tester** (Measurements, Battery, Manual,
Automatic, Internal resistance) and **Administration** (Device information, SD card, Updates,
Settings); switching sections remembers the last selected tab within each
section. Green headers and bundled SVG icons work without an internet connection.
The RX LED in the header toggles for newly counted valid UART frames.
The browser polls `/api/tester/status` every 500 ms while visible; received
frames since the previous poll are replayed as LED toggles, not generated by
a free-running heartbeat. Disconnection turns the LED grey; request errors
are shown in amber.

All endpoints require web login; POST endpoints also require the CSRF token.
Each request opens the database under the shared SD lock and closes it again;
503 means the card or database is not ready or busy.

## Configurable physical LED groups

**Settings > LED function groups** is available in both MakerMode and
FactoryMode. The WS2812 chain contains two board LEDs followed by optional
extensions, with 1-16 configured LEDs. Defaults: LED1 = Tester mode + OTA;
LED2 = Message frame status. Select a normal group and optional OTA override
independently for each LED; Off + OTA provides a dedicated update indicator.
Inactive chain positions are driven off. Lowering the count preserves the
hidden assignments, so increasing it restores them.

| Group | State | Output |
| --- | --- | --- |
| Tester mode | Disconnected | Off |
| Tester mode | Connected, idle | Green |
| Tester mode | Manual operation active | Blue |
| Tester mode | Automatic plan running, including waits | Orange |
| Message frame status | No valid or invalid message for more than 5 s | Off |
| Message frame status | Receiving | Dark green |
| Message frame status | Each valid message | One bright green flash |
| Message frame status | Latest message invalid, unknown/unsupported tester, or model mismatch | Orange |
| OTA | Downloading | Pulsing blue |
| OTA | Verifying | Pulsing yellow |
| OTA | Verified, restarting | Steady green |
| OTA | Failed | Blinking red |

OTA takes priority only on opted-in LEDs and returns to the normal group when
the OTA state becomes idle. Silence takes priority over a remembered
communication error. A later valid message clears an invalid-frame error;
model mismatch remains until the link is corrected.

`GET /api/leds/settings` returns `count`, `maxCount`, `hardwareEnabled`, the
`groups` catalog, and 16 `leds` assignments. `POST /api/leds/settings` accepts
`count` (integer 1-16) and exactly 16 `{group, ota}` objects, with stable group
IDs `off`, `tester`, and `frames`, and a boolean `ota`. POST requires the
standard settings authorization and CSRF token. The versioned configuration
is stored separately in NVS namespace `leds`, key `config`, preserving
existing hardware configuration without a schema migration. A full NVS reset
also clears LED assignments.

The reusable `ota-suite/status_led` driver accepts a normal-renderer callback
and handles WS2812 output and selective OTA priority, without depending on
tester internals. EBCTester's group catalog and policy provide normal colors;
new groups add stable IDs without changing existing assignments. The LED task
refreshes every 50 ms and replays counted valid frames as 100 ms flashes with
100 ms dark-green gaps. No UART, recording, or OTA callbacks wait for LED output.

## MariaDB backup

The `mariadb_sync` component copies local test runs (plan, steps, battery, run,
segments, measurements) to the existing `ebc_a20` MariaDB schema. Configure it
in **Settings → MariaDB backup** (host, port, database, user, password,
automatic interval in minutes; 0 = manual only). Settings are stored in NVS
namespace `mariadb_sync`; the password is never returned to the browser.
There is no default server address and sync is disabled on fresh installations.
At startup, a background worker checks the selected database for the seven
required tables, field types, primary keys and unique indexes. Missing pieces
are reported only in the MariaDB settings. The operator can decline and disable
MariaDB, or open the one-time schema dialog and provide a separate administrator
account. The elevated password is held only for that migration request and is
not stored in NVS. Creating the complete backup schema requires CREATE, ALTER
and INDEX privileges. Existing data is not deleted; missing
non-key fields and indexes may be added, but incompatible fields are never
rewritten automatically. Back up the database before applying a migration.
Primary and unique indexes protect the identifiers used by synchronization;
the automatic setup does not add foreign keys, avoiding assumptions about
legacy identifier types.
The DCIR table is created as part of this setup; the standalone
[`sql/006_resistance_results_mariadb.sql`](../sql/006_resistance_results_mariadb.sql)
remains available for databases managed manually.

- Progress per run is tracked locally in `ebc_sync_state`; only new segments
  and measurements are sent (batches of 200, `INSERT IGNORE`), so repeated or
  interrupted syncs never duplicate data. "Resend all" resets it.
- Automatic sync runs only with WLAN, a ready SD database and a stored password.
- Runs deleted locally stay in MariaDB.
- The regular firmware account requires `mysql_native_password`, SELECT/INSERT/
  UPDATE on `ebc_test_plan`, `ebc_battery`, and `ebc_test_run`, DELETE on
  `ebc_test_plan_step`, INSERT on `ebc_test_plan_step`, `ebc_run_segment`,
  `ebc_measurement`, and `ebc_resistance_result`, plus UPDATE on
  `ebc_resistance_result`.
- The connection is plain TCP without TLS: use it only in the trusted LAN.
- A schema mismatch or a declined migration prevents MariaDB synchronization
  only. Device startup, test execution, recording and the web interface continue.

API (login required, POST with CSRF token): `GET /api/mariadb/status`,
`POST /api/mariadb/settings`, `/api/mariadb/test`, `/api/mariadb/sync`,
`/api/mariadb/full-sync`, `/api/mariadb/migrate`, and
`/api/mariadb/decline-migration` (409 while a job is running).

## EBC-A20 tester

UART pins and baud rates are set in menuconfig under **EBC battery tester
UARTs** (both 8O1):

| UART | Use | TX | RX | Baud |
| --- | --- | --- | --- | --- |
| UART1 | Tester ("Prozessor") | 17 | 18 | 9600 |
| UART2 | Dongle (PC software) | 9 | 8 | 9600 |

The original board routes dongle data from GPIO9 to J4 pin 6 and from J4 pin 5
to GPIO8, opposite to the PCB net names `UART2_TX`/`UART2_RX`. Releases up to
2.1.16 used TX 8/RX 9; in FactoryMode, a saved configuration with exactly these
values is moved to TX 9/RX 8 on startup. MakerMode configurations are kept.

The EBC-A20 uses 5 V TTL levels: connect it through a level shifter, the
ESP32-S3 GPIOs are not 5 V tolerant. **Settings → EBC tester → Enable PC dongle
bridge** saves the `tester/bridge` NVS flag (default off) for the next boot.
When enabled, a raw bidirectional forwarding task replaces the local protocol
task: no parsing, model selection requirement, local commands or recording.
When disabled, UART2 input is discarded as before. End PC-controlled operations
before restarting; the bridge does not monitor their state.

In bridge mode, both UART drivers are installed with event queues and the
forwarding task keeps a RAM ring log of the last 256 lines (32 bytes each,
allocated only in bridge mode). Bytes start a new line on a direction change,
a `0xFA` frame start, a gap above 30 ms or a full line. Lines carry the
`esp_timer` time of their first byte and flags for receive errors (parity,
framing, FIFO/buffer overflow or break on the receiving UART) and failed
writes. `GET /api/tester/bridge/log?since=<seq>` (read authorization) returns
up to 48 lines with `seq >= since`, `oldestSeq`, `nextSeq`, `more`, the UART
pins and baud rates and per-direction counters. The newest line can still grow,
so clients request again from its `seq`. The **Bridge log** tab is only listed
while the bridge is active; it decodes 19-byte status frames and 10-byte
commands including checksums and keeps up to 2000 lines in the browser.

For diagnostics, the log response also contains `rxLevel` (current GPIO level of
the tester and dongle RX pins: 1 high/idle, 0 low, -1 unknown). `POST
/api/tester/bridge/test` with `{"action":"connect"|"disconnect"|"dongle"}`
(write authorization, CSRF token) sends a connect or disconnect command frame to
the tester or the ASCII line `EBCTester UART2 test\r\n` to the dongle. It returns
409 while the bridge is inactive and 400 for unknown actions. Injected bytes are
logged with flag `0x04` and are not added to the receive counters.

- **Battery**: label, manufacturer, serial, manufacturing date, nominal
  capacity, notes; stored in NVS and optionally in the SQLite database.
  Renaming a saved battery is done by changing its label in the form and
  pressing **Apply and save to database**. The request includes
  `previousLabel`, updates the existing row in `ebc_battery`, and keeps the
  `battery_id`, so linked test runs stay associated with the renamed battery.
  **Delete battery** sits immediately after **New battery** and targets the
  saved battery displayed in the form, not a different saved-list selection.
  Confirmation and settings authorization are required. The action is
  `POST /api/tester/battery` with `{"action":"delete_db","label":"Battery label"}`.
  Active recordings, pending starts, running plans and DCIR tests block deletion
  under the controller state lock. SQLite foreign keys prevent deleting batteries
  referenced by any test run; delete those runs in test-run management first.
  Success clears the current battery in RAM and NVS and refreshes the catalog.
  Persistence failures are reported explicitly even if the SD deletion succeeded.
  Existing MariaDB backups are unchanged; no schema migration is needed.
- **Manual**: live values, connect/disconnect, auto-connect, Stop, charging
  C-CV, discharging D-CC/D-CP.
  Connect/disconnect and all start buttons are blocked while a command is
  pending, a manual test is starting/active, or a plan is running (including
  wait steps). The firmware enforces this too; Stop and Abort remain available.
  A manual start awaits an active mode for up to 10 seconds before logging
  an error and requesting Stop.
- **Automatic**: test plan with up to 10 steps (D-CC, D-CP, C-CV, wait, cycle),
  stored in NVS and the database. The plan runs on the ESP32; after a reboot
  a running plan is marked "Interrupted" and must be reset.

Active tests are recorded as test runs with segments; each measurement is the
average of the NVS `tester.averaging_length` frames (default 20 ≈ 20 s).
The device ID is NVS `tester.device_id`. SDK values seed both on first start.

API (login required, POST with CSRF token): `GET /api/tester/status`,
`/api/tester/settings`, `/api/tester/catalog`; `POST /api/tester/battery`,
`/api/tester/command`, `/api/tester/plan`, `/api/tester/plan/action`.

## DC resistance / last-pulse test

The **Internal resistance** tab uses the separate `resistance_test` component.
Choose **State of charge already prepared** for rest followed by a load pulse,
or **Automatic preparation and measurement** to fully charge in C-CV mode,
then remove `usableCapacityAh * (100 - targetSOC) / 100` Ah before resting.
Capacity removal integrates the **measured current** with monotonic frame
timestamps (trapezoidal integration); target SOC is a calculated estimate, not
an independently measured SOC. A target of 100% skips preparation discharge.
No temperature is assumed: results explicitly report temperature unknown.
Four-wire voltage measurement is assumed at the hardware.

All measurement parameters are editable and persisted in NVS: usable capacity,
target/prepared SOC, charge current/voltage/cutoff, preparation discharge current,
maximum charge/preparation times, rest time, U1 averaging window, permitted idle
current, pulse current/duration, three sampling times, voltage/power limits,
maximum UART gap, timing tolerance and minimum credible voltage drop.
Defaults use separate results at **1, 5, 10 seconds** and a 12-second pulse.
These are examples, not universal battery ratings; verify them before starting.
Changing parameters or preparation method resets the UI safety confirmation.

U1 is averaged from idle raw frames at the end of the rest phase (at least
two samples); U2 and I2 are single **raw frames**, bypassing normal 20-frame
averaging. `R_mOhm = 1000 * (U1 - U2) / measuredI2`.
Time zero is the command-queue timestamp after the final idle frame; the link
sends the command immediately after this callback. The actual load onset lies
between the final idle frame and first loaded frame; the UI displays this
sampling gap. The first raw sample at or after each requested time is used and
its actual time is displayed. Late samples, missing samples, too-small/negative
voltage drops or absent current are invalid, not zero-ohm results. UART sampling
and voltage resolution limit accuracy, particularly at 1 second.

All other starts, connect/disconnect and battery changes are blocked until the
test stops. Stop/Abort remain available. Protection limits, missing frames,
recorder failures and preparation timeouts request Stop. Completion/abort waits
for a confirmed idle frame with acceptable idle current. Unconfirmed start or
Stop times out after 10 seconds; a lost UART cannot guarantee a physical stop,
so check the tester locally. The EBC discharge command also carries a rounded-up
whole-minute runtime limit; UART protection is not a replacement for an
independent battery protection circuit. Tests never resume after reboot.

Raw data is stored as a normal SD test run, visible in **Measurements**.
`DCIR v1;` run notes preserve parameters, results, actual sample times, U1/I1,
onset uncertainty, capacity removal and error information; initial metadata is
stored with the run so interrupted tests remain identifiable after reboot.
The tab lists the newest 20 DCIR runs including their structured results.
MariaDB backup includes raw data, notes and structured results after migration
006 (see below). A finished result remains in RAM while
powered; after reboot use the SD history.

Authenticated API: GET `/api/tester/resistance` (configuration and status),
POST `/api/tester/resistance` (`save`/`start` with complete `config`, or `abort`),
GET `/api/tester/resistance/history`. POST requires CSRF.
This feature is a dedicated test; extracting DCIR from ordinary plan transitions
is not enabled.

### Structured DCIR storage and MariaDB migration

SQLite automatically migrates schema version 1 to **2**, preserving existing
batteries, runs and measurements. `ebc_resistance_result` contains three rows
per completed/aborted DCIR run, keyed by `(run_id, result_number)`. Results and
run completion are committed in the same writer transaction.
Each row stores the requested/actual sampling time, U1/I1, U2/I2, resistance
in mOhm (NULL when invalid), validity, error and onset uncertainty.
`captured_at_utc` is the actual sample timestamp in UTC with millisecond
precision; `device_uptime_ms` remains available without synchronized wall time.
Missing samples have NULL timestamps/loaded values. Without synchronized time,
UTC is NULL, not an invented calendar timestamp. SNTP supplies UTC when WLAN is
available; the optional DS3231 supplies it offline when enabled and valid.
An offline start without either valid clock cannot know calendar time.

The battery is linked through `ebc_test_run.battery_id`; the view
`ebc_resistance_result_view` exposes battery id/label, device, test start and run
status alongside each result. This avoids duplicating local battery ids in the
MariaDB results; the existing synchronizer resolves the remote battery id.

Before syncing structured results, back up MariaDB, select the existing
database (e.g. `ebc_a20`) and execute
[`sql/006_resistance_results_mariadb.sql`](../sql/006_resistance_results_mariadb.sql)
as a schema administrator. It creates the result table and reporting view,
matching the existing parent `run_id` column type/charset/collation for its
foreign key. No existing tables or data are dropped. Grant SELECT/INSERT/UPDATE
on the new table to the firmware user (example in the SQL file), and SELECT on
the view for reporting accounts. The firmware does not run server-side DDL.

Sync upserts all three result rows before saving the completed run signature.
Retries do not duplicate rows; missing MariaDB migration/permissions explicitly
report a DCIR sync failure. Row count is included in the sync signature so
new structured results are not skipped for previously transferred runs.
Old DCIR tests made before this update retain their notes and raw measurements;
they are not automatically converted to structured rows, since their exact
per-result UTC timestamps were not previously stored.

Example MariaDB report:

```sql
SELECT battery_id, battery_label, test_started_at_utc, captured_at_utc,
       requested_seconds, actual_seconds, resistance_mohm, valid, error
FROM ebc_resistance_result_view
ORDER BY test_started_at_utc DESC, run_id, result_number;
```

Run `python tests/resistance_schema_test.py` to validate fresh/existing SQLite
migrations, battery association, millisecond UTC, NULL handling, constraints,
deletion cascade, atomic writes and the actual synchronization SELECT statements.

Standalone host tests in `tests/resistance_host/dcir_host_test.cpp` compile the
actual component against UART/NVS/clock/recorder stubs. From an MSVC developer
prompt, use `/std:c++17 /EHsc` with include paths `tests/resistance_host/stubs`,
`components/resistance_test/include`, `components/ebc_link/include`,
`components/test_store/include`, and compile that test together with
`components/resistance_test/resistance_test.cpp`. Run the resulting executable.
They cover prepared/automatic paths, measured-current resistance and capacity,
1/5/10-second sampling, invalid results, timeouts, frame gaps, voltage limits,
recording loss, command errors and stop acknowledgement. Real hardware accuracy
and battery safety must still be verified.

## Update behavior

### Test run management and schema upgrades

**Administration → Test run management** appears immediately after device
information. The SD database supplies the table; it is not limited to the
dashboard's latest 300 runs. Pages contain 50 runs, newest first. Battery,
status, local-calendar start/end dates and text search can be combined.
The end date includes the entire selected day. Search covers custom names,
battery labels, plan names, stored UTC dates, status codes and run IDs.
SQLite's built-in case folding is ASCII-only; non-ASCII search text is matched
literally.

Select one row to rename or delete it. Running runs and the recorder's active
run are protected in the UI and on the server. Changes use the existing
settings authorization (including a password confirmation when configured)
and CSRF protection. Names are trimmed, limited to 100 Unicode characters
(400 UTF-8 bytes), and must not contain control characters. Empty names restore
the existing date/battery/plan/status default. Custom names appear in the
dashboard as well; run UUIDs, plans, batteries and measurements do not change.

Deletion needs explicit confirmation and atomically removes the run, its
measurements, segments, DCIR results and local sync progress. Batteries and
plans remain. Both names and deletions are local SD metadata operations:
existing MariaDB backups are unchanged, and custom names are not synchronized
to MariaDB. There is no undo; back up the SD database before deleting important
runs. Complete any desired MariaDB backup before deleting a run and avoid
deletion during synchronization: a queued run removed locally can stop that
sync with a not-found error, while an in-progress run may leave only the
already transferred data remotely. The next sync cleans stale local progress
and processes the remaining runs; deletion never guarantees a complete backup.

Firmware 1.4.67 introduces SQLite schema 3 with nullable `display_name`.
On the first successful SD mount after installation, the background database
initializer applies missing migrations in transactions before publishing
database readiness. Older runs retain null names and their previous display.
Subsequent starts skip completed migrations. Migration failures roll back and
are logged explicitly; the database is not exposed as ready.
An installation without a mounted SD card migrates when the card becomes
available. Back up the database before upgrading: older firmware supporting
only schema 2 refuses schema 3, so downgrading requires a compatible database
backup rather than modifying the live schema.

Validation: `python tests/run_management_test.py` in a host C/C++ environment
uses the configured firmware SQLite source. It exercises name constraints,
active-run protection, filtering beyond 300 runs, cascading deletion and
transaction rollback. `node --test tests/run_management.test.js
tests/dashboard.test.js` covers table selection, confirmation, filters,
pagination and dashboard compatibility.

### Availability checks and installation

- After WLAN becomes usable and every **six hours**, only `firmware.json` is
  checked. HTTPS waits for synchronized time. Reconnect checks are rate-limited
  to at most once per minute; overdue checks run on reconnection.
  **No automatic binary download, installation or OTA retry occurs.**
- Opening the web UI triggers one CSRF-protected **POST `/api/updates/check`**
  with an empty body when WLAN and the required HTTPS clock are ready.
  It works without login when UI authentication is disabled and does not
  request the settings password. An already running check is reused.
  Subsequent status polling is read-only; failed requests are shown and are
  not retried automatically. **Check updates** remains available for manual
  retries. No firmware installation is triggered by opening the UI.
- Status exposes check progress/errors, available version, notes, and last
  successful check (Unix seconds, or uptime seconds without a synchronized clock).
  These values reset on reboot. Failed checks invalidate the candidate but
  preserve the last successful check details.
- **Start update**, followed by confirmation of the displayed version, sends
  authenticated, CSRF-protected **POST `/api/ota`** with empty body and
  `X-Update-Version`. It must match the validated candidate. Boot confirmation,
  connected WLAN, idle network configuration, and a candidate younger than six
  hours are required. HTTPS additionally requires synchronized time.
- Concurrent checks/installations, changed versions, stale candidates and
  missing candidates are rejected. After a failed installation, check again
  before retrying. WLAN changes are refused during OTA.
- Only strictly numeric `major.minor.patch` versions are accepted: no leading
  zeros, suffixes or integer overflow. Comparison is numeric (`1.10.0 > 1.9.0`);
  equal/older versions are not installable.
- Both manifest and image must return **HTTP 200 directly**, without redirects.
  HTTPS validates the certificate chain, hostname and dates using the ESP CA
  bundle. Extend the bundle for private CAs; never disable validation.
- OTA streams into the inactive partition. **Exact downloaded binary size and
  SHA256**, not the descriptor's ELF digest, are checked **before**
  `esp_ota_end()` and `esp_ota_set_boot_partition()`. Project/version must match
  the manifest. IDF additionally validates image integrity and chip target.
  Previously rolled-back images and identical ELF images are rejected.
- Chunked images are supported; progress uses the manifest size. Download socket
  timeout is 15 seconds, overall budget five minutes (a blocking operation may
  add its timeout). Incomplete/oversized/corrupt images never select a new boot
  partition. Errors are shown in the UI and logged.
- On success, restart after three seconds. The pending firmware is confirmed
  only after local services initialize and survive a 10-second window.
  Earlier reset/crash triggers bootloader rollback. Internet connectivity is
  not a boot-health requirement. Add battery-critical self-tests when available;
  this startup window is not a complete hardware self-test.

## Manifest and firmware publication

Publication is **disabled in a fresh checkout**. To retain automatic
publication on your own machine, create the Git-ignored
`CMakeUserConfig.cmake` in the project root and reconfigure the project:

```cmake
set(EBCTESTER_PUBLISH_FIRMWARE ON)
set(EBCTESTER_PUBLISH_DIR "")
set(EBCTESTER_PUBLISH_ORIGIN "https://updates.example.org")
set(EBCTESTER_PUBLISH_URL_PATH "/BatteryTester")
set(EBCTESTER_SFTP_UPLOAD ON)
set(EBCTESTER_SFTP_HOST "sftp.example.org")
set(EBCTESTER_SFTP_USER "firmware")
set(EBCTESTER_SFTP_REMOTE_DIR "/public/firmware")
```

With SFTP enabled, an empty `EBCTESTER_PUBLISH_DIR` automatically uses
`build/firmware-publication` as a local staging directory. No NAS or mapped
network drive is required. For local-only publication, disable SFTP and set
`EBCTESTER_PUBLISH_DIR` to an existing writable directory. Use your own server origin. The same
values can be set as CMake cache variables. To disable a local setting, change
the local file to `OFF` and reconfigure. Configure the matching device manifest
URL in menuconfig; that URL is independent of the publisher settings.

SFTP is optional and requires the OpenSSH `sftp` client. The remote directory
must already exist and map to the configured public origin and URL path. Verify
the server host key and add it to `known_hosts`; make the private key available
through `ssh-agent` or the default SSH key. The build uses batch mode and strict
host-key checking. It does not store or transmit a password. SFTP runs only
after local preparation succeeds and uploads the immutable versioned BIN,
compatibility BIN, license bundle, and manifest last. Before uploading a
versioned BIN, the build downloads any existing remote copy and verifies its
size and SHA256; a different copy fails rather than being overwritten.

When enabled, each successful ESP-IDF build:

1. Copies/verifies the actual generated image to immutable **`EBCTester-1.3.36.bin`**.
   A same-version release with different bytes fails: bump the version, never
   overwrite a published release.
2. Atomically replaces **`EBCTester.bin`** for older firmware.
3. Publishes **`firmware.json` last**, by same-directory `.uploading` + rename.

Size and SHA256 come from `build\EBCTester.bin` and are checked after copying.
Older immutable releases remain for in-progress downloads.
Publication failure explicitly fails the build step. Serve the directory at
your configured origin and URL path. The local copy directory
does not determine the web URL. Existing devices must also have the new
manifest URL configured in menuconfig and installed in their firmware.
For a different origin, change publication and device manifest configuration.
Filesystem/server rename semantics determine atomicity; use one publisher at a time.
**A build never installs firmware.**

Manifest schema (all seven fields mandatory; no extra or duplicate fields):

```json
{
  "project": "EBCTester",
  "target": "esp32s3",
  "version": "1.3.36",
  "url": "https://updates.example.org/BatteryTester/EBCTester-1.3.36.bin",
  "size": 123456,
  "sha256": "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
  "notes": "Release notes"
}
```

Example size/hash are illustrative; publication inserts real values. The
manifest is limited to **less than 2048 bytes**, notes to **512 UTF-8 bytes**,
positive integer size to OTA partition capacity, and SHA256 to 64 lowercase hex
digits. Project/target must match the device. Image URL must exactly match the
configured manifest origin/directory and `<project>-<version>.bin`, with no
credentials, queries, fragments, traversal or redirects. Manifest socket timeout
is five seconds; overall budget 20 seconds (blocking operations may add timeout).
Availability checks never contact the image URL.

## Security and persistence

### Browser authentication

The shared web interface uses `/login` instead of the browser's Basic-auth
dialog. `POST /api/auth/login` accepts JSON `username`/`password` (`admin` and the
configured web password) with `X-Web-Login: 1`. The initial password is
`ebctester`, seeded from SDK defaults into the central `ebc_cfg/config` blob.
It is independent of the Wi-Fi/AP password. The central blob also stores login
enabled/disabled and the session duration; the shared authentication component
persists changes through an application callback, not a second password store.
No CORS permission is granted. Invalid
credentials do not create sessions; failed password checks impose a one-second
retry interval without blocking a server task.

**Administration → Settings → Login Settings** selects 1 or 7 days (default:
1 day), changes the login password, and enables/disables browser login (default:
enabled). `POST /api/auth/settings` accepts `sessionDays` (1 or 7), optional
boolean `loginEnabled`, and optional string `password`. Missing/empty passwords
keep the current password; a new password must be 8-63 printable ASCII
characters without leading or trailing spaces, compatible with the
settings-confirmation HTTP header.
The form also requires matching password repetition and confirmation with the
current password. The new password is never returned by `/api/status`.

The versioned settings blob in NVS namespace `web_auth`, key `settings`,
stores password, duration and login policy together. It takes precedence over
the configured initial password and survives restarts and firmware updates.
Legacy `session_days` is read if no blob exists, preserving the previous
duration. Writes and commits must succeed before runtime settings change;
storage errors are reported without applying changes. Duration changes apply
to subsequent logins, not already issued sessions. Password or login-policy
changes invalidate all existing sessions and the UI reloads.
`GET /api/status` exposes `sessionDays`, `loginEnabled` and
`settingsPasswordRequired`, never the password.

With browser login disabled, status, extension assets and controls are
accessible without a session cookie. `/login` redirects to `/` and the logout
button is hidden. Anyone on the network can operate the device in this mode.
CSRF tokens remain required for mutations, and settings-password confirmation
is independent of the browser-login switch.

Each browser login gets a random 256-bit opaque `ota_session` cookie with
`Path=/`, `HttpOnly`, `SameSite=Lax` and `Max-Age` of exactly 86400 or 604800
seconds. Lax permits top-level links from external dashboards without losing
the login; mutation requests remain protected by CSRF tokens.
At most eight sessions are active at once; additional logins receive
HTTP 429 instead of evicting another browser. The server independently enforces
the fixed expiry with monotonic uptime, without SNTP, Internet or SD access.
Requests and polling never extend expiry. Sessions live in RAM: device restart,
expiry, or `POST /api/auth/logout` invalidates them. Closing/reopening a browser
does not invalidate a persistent cookie, unless the browser clears it.

With browser login enabled, protected APIs require the cookie and respond
with HTTP 401 after expiry.
The UI returns to `/login` without replaying a failed action. All existing
mutation routes still require `X-CSRF-Token` from `/api/status`.
Only the login document/script, bundled CSS and language assets are public;
device status, extension assets, SD language files and all controls remain protected.
The login page uses built-in English/German, not protected SD catalogs.
Existing Basic-auth API clients must switch to cookie login and CSRF tokens.

The NVS `ota.settings_require_password` setting defaults to enabled from SDK
configuration and is editable in Maker Settings. When enabled, every device
settings save requires `X-Admin-Password` in addition to CSRF and a session
when browser login is enabled. Disabling browser login does not remove this
password check. The header must contain the currently configured login password,
including when changing the password itself.
The UI opens a masked password dialog when Save is pressed; the password
is neither stored in browser storage nor reused for another save. A canceled
dialog sends no mutation; a wrong/missing password returns HTTP 403 and cannot
write or apply settings. The password is not the AP, Wi-Fi station, MQTT broker
or MariaDB password.

Protected saves are `/api/network`, `/api/auth/settings`, `/api/debug/settings`,
`/api/mariadb/settings`, `/api/mqtt/settings`, `/api/maker/config`, and `/api/config/reset`.
They use `web_interface_authorize_settings_request()`. Extension settings UIs
use `await WebAuth.settingsHeaders()` and cancel the save if it returns `null`.
Extensions must use this helper and the server-side settings guard for future
settings routes. Start/stop/abort, OTA, connection tests, database sync, SD file
operations, and browser-only language selection retain their existing behavior.
Turning the build option off removes only the extra password check, not CSRF
or the independently configured browser-login policy.
Authentication has no effect on running tests or SD recording.

Host validation: `node --test tests\web_interface.test.js tests\web_auth_ui.test.js tests\ui_languages_test.js`
and `python tests\web_auth_test.py`. The latter requires a host C compiler
(`CC`, `cl` from a Visual Studio developer shell, or `cc`) and restored managed
cJSON dependencies. It executes the real C authentication/session code with
mocked HTTP, NVS, clock and random services, with the build option both on and
off, testing expiry boundaries, optional browser login, password changes and
session revocation, password/CSRF checks, legacy NVS migration, failed saves, logout,
restart, malformed inputs and session capacity. No hardware is accessed.

### Transport and firmware security

Local administration uses cookie authentication over **HTTP**: trusted LAN or
protected AP only, never expose port 80 to the Internet. HTTP does not encrypt
WLAN credentials/admin passwords or session cookies. The cookie deliberately
cannot use `Secure` on the current HTTP-only server. Persistent cookies do not
make HTTP secure; use a trusted isolated network. Change the shared initial
web password `ebctester` on first use. The AP password is printed on serial;
protect physical access. Disabling browser login grants network users access
to data and controls but keeps settings-password confirmation enabled by default.
NVS is not encrypted by default.
Consider HTTPS administration, flash/NVS encryption, Secure Boot and signed
images for production. SHA256 protects against accidental corruption, **not**
replacement of both manifest and image over HTTP. HTTP test mode explicitly
warns in the UI/confirmation and must only be used on a trusted test LAN.
No HTTPS-to-HTTP fallback exists. HTTPS transport/image integrity is not a
substitute for firmware signatures.

Bootstrap **5.3.3** CSS is embedded locally by `ota-suite`; its MIT license is
in `ota-suite\components\web_interface\assets\BOOTSTRAP-LICENSE`.

## RGB LED

ESP32-S3-DevKitC-1 uses a single WS2812 (GRB). Default GPIO **48**; select **38**
for board revisions using that pin in **OTA Suite status LED** menuconfig.
The separate power LED is unaffected. Brightness is limited to 24/255.

| State | RGB LED |
| --- | --- |
| Normal/startup | Smooth 30-second color cycle |
| Firmware download | Blue pulse (2 seconds) |
| Validation | Yellow pulse (may be brief) |
| Waiting for reboot | Solid green |
| Failed OTA | Red blink (0.5 seconds on/off) until manual attempt or reboot |

The low-priority LED task updates every 50 ms and never starts OTA.
Initialization errors prevent boot confirmation; runtime LED errors stop LED
output without interrupting OTA. LED behavior does not prove hardware health.

## Verification

Build with **ESP-IDF: Build your project** in VS Code; never flash during the
publication-only workflow. Host UI/publication tests require Node and CMake (no Node packages):

```text
node --test tests\web_interface.test.js tests\publication.test.js
```

Set `CMAKE_EXE` for publication tests if CMake is not on PATH. VS Code's
`Code.exe` can run the tests with `ELECTRON_RUN_AS_NODE=1` when Node is absent.
If using a non-default package checkout for host tests, set the `OTA_SUITE_DIR`
environment variable to its path.
`SD_CARD_MANAGER_DIR` similarly overrides the SD checkout for language tests
and the local browser fixture.
`tests\update_manifest.test.c` tests the actual C parser/policy. Compile with
`update_manifest.c`, `update_policy.c`, managed `cJSON.c` and their include
directories using a host C compiler. Tests cover strict types, numeric versions,
URL confinement, duplicates/missing fields, bounded depth/size, notes/hash limits.

On hardware, verify manifest-only automatic checks, six-hour schedule, reconnect
rate limiting, manual confirmation, stale candidates, unauthorized/CSRF requests,
TLS expiry/untrusted CA/date, redirects, 404, wrong project/target, truncated,
oversized and hash-mismatched downloads. Confirm no boot selection on failures.
Test power loss and pending-image rollback only on a development device, never
during a real battery test. Host tests/build/NAS hash checks cannot verify flash
behavior, WLAN event timing, TLS handshakes or hardware rollback.
