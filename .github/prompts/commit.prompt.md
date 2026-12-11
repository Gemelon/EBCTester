---
description: Check, commit and push the current changes of EBCTester
agent: agent
---

<!-- SPDX-FileCopyrightText: 2026 Thomas Stoll
     SPDX-License-Identifier: Apache-2.0 -->

Commit and push the current changes of this repository. Follow
[AGENTS.md](../../AGENTS.md) and work through these steps in order. Stop and
report when a step fails; never skip one silently. Talk to me in German;
everything written to the repository (commit messages, changelog) stays in
English.

## 1. Look at the changes

- Run `git status` and `git diff --stat` (including untracked files).
- If there is nothing to commit, say so and stop.
- Make sure the current branch is `main` (or the branch the user named).
- Only commit what belongs to the task. If unrelated files are changed, list
  them and ask me whether they go in.

## 2. ESP32 Engine submodule

- Never commit changes inside `external/esp32-engine` from here. Engine
  changes are committed and pushed in the engine repository
  (`D:\Projekte\Projekte_2026\ESP32-Engine\ESP32-Engine`, its own `/commit`).
- A changed `external/esp32-engine` pointer is only committed when I updated
  the engine on purpose. Before that, check that the submodule commit exists
  on the engine's remote (`git -C external/esp32-engine branch -r --contains HEAD`).
  If it does not, stop: GitHub Actions could not build it.
- Local builds may use an engine working copy (`ESP32_ENGINE_DIR`). If the
  project now needs engine changes (new components in `main/CMakeLists.txt`,
  new engine API), the submodule must point to an engine commit that has
  them. Otherwise stop and tell me to commit, push and pull the engine first.

## 3. Keep private and generated files out

None of these may be staged or committed, even if `.gitignore` misses them:
`ota_publish.cmake`, `CMakeUserConfig.cmake`, `sdkconfig`, `sdkconfig.old`,
`build/`, `dist/`, `managed_components/`, `dependencies.lock`,
`.eng_build_state`, `*.bin`, `*.elf`, `*.map`, `*.pem`, `*.key`, `*.db`,
`*.sqlite*`, `.env*`, `.vscode/`, `Claude outputs/`. Also scan the diff for
passwords, private keys, tokens, Wi-Fi credentials, MQTT or MariaDB access
data, server user names and host names. If you find any, stop and tell me
which file and line.

## 4. Run the checks

Run the commands in the ESP-IDF environment: in PowerShell first
`C:\esp\v6.0.1\esp-idf\export.ps1` (or the ESP-IDF terminal of VS Code).

Run the checks that the changes touch:

- Visible texts, `web/`, `i18n/` or C/C++ files with UI texts →
  `python external/esp32-engine/tools/check_i18n.py --project . --catalog main/i18n/ebct_de.json --catalog components/ha_mqtt/i18n/mqtt_de.json --catalog components/mariadb_sync/i18n/mariadb_de.json --catalog components/test_control/i18n/tester_de.json`
  (no missing German texts).
- Any C/C++, Kconfig, CMake, `sdkconfig.defaults`, web asset or submodule
  change → `idf.py build`; it must finish without warnings.
- Documentation only → no build needed.

A check that runs and fails (compiler error, warning, missing text) stops
the commit: show the error. A check that cannot run because a tool is
missing stops nothing: list it and ask me whether to commit anyway. Never
flash hardware and never start a battery test.

## 5. Version and release (important)

A push to `main` publishes a **public release and OTA update** when
`PROJECT_VER` in `CMakeLists.txt` is newer than the latest release
(`gh release view --json tagName` or
`git tag --list "v*" --sort=-v:refname | Select-Object -First 1`).
`PROJECT_VER` is raised automatically by every successful local build with
changes (`auto_version.cmake`); do not change it by hand.

- Compare both versions and tell me the result in one line.
- If the push would publish a release, say so clearly and ask me:
  "Release X.Y.Z veröffentlichen – ja oder nein?" Push only after a clear
  "ja". On "nein", commit locally and do not push.
- For a release, add the entry `## X.Y.Z - YYYY-MM-DD` with the most
  important user-visible changes, fixes and known limitations to
  `CHANGELOG.md` in the same commit (AGENTS.md, "Release builds"); move the
  items from `## Unreleased` there if they exist.
- Without a release, add one line per user-visible change under
  `## Unreleased` (create it at the top if missing). Pure refactoring, tests
  or typo fixes need no entry.

## 6. Write the commit

- Split into several commits only if the changes are clearly unrelated;
  otherwise one commit.
- Message in English: first line `<area>: <what>` in imperative mood, at
  most 72 characters. Areas: the component name (`test_control`,
  `battery_dashboard`, `battery_database`, `ebc_link`, `ebct_state`,
  `ha_mqtt`, `mariadb_sync`, `resistance_test`, `test_store`, `sqlite3`),
  `main`, `engine` (submodule update), `docs`, `ci`, `webflasher`, `tools`,
  `sd_card`, `tests`. After a blank line, a short body that explains why.
- Show me the file list, the message(s) and the release decision from step 5
  and wait for my OK before committing.

## 7. Push

- `git commit`, then `git push` (only if step 5 allows it).
- If the push is rejected because the remote is ahead: `git pull --rebase`,
  run the checks of step 4 again if files changed, then push. On a merge
  conflict, stop and show the conflicting files.
- Do not create tags; the "Firmware" workflow does that.

Finish with one line: commit hash, message, branch, and whether a release
was published (then: watch the "Firmware" workflow on GitHub).
