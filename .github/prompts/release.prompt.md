---
description: Release a new EBCTester firmware version (version, changelog, push)
agent: agent
---

<!-- SPDX-FileCopyrightText: 2026 Thomas Stoll
     SPDX-License-Identifier: Apache-2.0 -->

Prepare a new firmware release. When `main` has a `PROJECT_VER` without a
release, GitHub Actions (workflow "Firmware") builds it, creates the GitHub
release `v<version>`, publishes the update to the update server (all devices
are offered it) and puts the complete installation on the web flasher
(GitHub Pages). Follow [AGENTS.md](../../AGENTS.md). Stop and report when a
step fails. Talk to me in German; everything written to the repository stays
in English.

## 1. Clean starting point

- Run `/commit` first if there are open changes (without pushing a release
  there). The working tree must be clean and `main` up to date:
  `git fetch`, `git status -sb`.
- The submodule `external/esp32-engine` must point to an engine commit that
  exists on the engine's remote
  (`git -C external/esp32-engine branch -r --contains HEAD`). Otherwise stop
  and tell me to commit and push the engine first.

## 2. Collect the facts

- Current `PROJECT_VER` in `CMakeLists.txt`.
- Latest release: `gh release view --json tagName --jq .tagName`, or
  `git tag --list "v*" --sort=-v:refname | Select-Object -First 1`.
- `## Unreleased` in `CHANGELOG.md` and `git log <latest tag>..HEAD --oneline`
  (also the engine: `git -C external/esp32-engine log --oneline <old>..<new>`
  for the submodule change since the latest release).
- Did the partition table (`partitions_16mb.csv`, board file in the engine),
  the flash size or the bootloader settings change since the latest release?

## 3. Propose the version

- MAJOR: needs a new USB installation, resets settings or changes the data
  on the SD card incompatibly.
- MINOR: new functions.
- PATCH: fixes only.
- It must be higher than the latest release. Local builds raise PATCH
  automatically (`auto_version.cmake`); if `PROJECT_VER` is already higher
  than the latest release and PATCH fits, keep it. Set MAJOR or MINOR by hand
  (PATCH back to 0).
- If the partition table, flash size or bootloader changed: raise
  `ENG_OTA_GENERATION` in `CMakeLists.txt` by one. Devices are then only
  offered a USB installation through the web flasher; say this clearly.
- Show me the version, the generation decision and the changelog entries
  (written from `## Unreleased` and the commit log, user-visible changes,
  fixes and known limitations) and wait for my OK.

## 4. Checks

Run the commands in the ESP-IDF environment: in PowerShell first
`C:\esp\v6.0.1\esp-idf\export.ps1` (or the ESP-IDF terminal of VS Code).

- `python external/esp32-engine/tools/check_i18n.py --project . --catalog main/i18n/ebct_de.json --catalog components/ha_mqtt/i18n/mqtt_de.json --catalog components/mariadb_sync/i18n/mariadb_de.json --catalog components/test_control/i18n/tester_de.json`: no
  missing German texts.
- `idf.py build` with the submodule engine, not an engine working copy:
  run it in a shell without `ESP32_ENGINE_DIR` (PowerShell:
  `Remove-Item Env:ESP32_ENGINE_DIR -ErrorAction SilentlyContinue`), so it is
  the same engine GitHub Actions uses. It must finish without warnings.
- The build may raise PATCH again. Afterwards set `PROJECT_VER` back to the
  agreed version.
- Never flash hardware and never start a battery test.

## 5. Write the release

- Set `PROJECT_VER` (and `ENG_OTA_GENERATION` if decided).
- `CHANGELOG.md`: rename `## Unreleased` to `## X.Y.Z - YYYY-MM-DD` (today)
  with the agreed entries and add a new empty `## Unreleased` above it.
- Show me the diff and ask: "Release X.Y.Z jetzt veröffentlichen – ja oder
  nein?" Continue only after a clear "ja".
- Commit `Release X.Y.Z` and `git push`. Do not create the tag yourself;
  the workflow does it. Never overwrite an existing release.

Finish with the version and a hint to watch the "Firmware" workflow on
GitHub; the update appears on the devices and in the web flasher after it has
finished. If it fails, show me the failed step.
