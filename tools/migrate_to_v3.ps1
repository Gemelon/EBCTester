# SPDX-FileCopyrightText: 2026 Thomas Stoll
# SPDX-License-Identifier: Apache-2.0
#
# One-time migration of the branch ESP32-Engine-Version from EBCTester 2 to
# EBCTester 3. Run it once in the repository root (PowerShell):
#
#   powershell -ExecutionPolicy Bypass -File tools\migrate_to_v3.ps1
#
# It removes the files of version 2 that version 3 no longer uses, replaces
# the submodules ota-suite and sd-card-manager with esp32-engine and deletes
# local build files. It does not commit; check the result with git status.

param(
    [string]$EngineUrl = 'https://github.com/Gemelon/ESP32-Engine.git'
)

$ErrorActionPreference = 'Stop'
Set-Location (Split-Path -Parent $PSScriptRoot)

function Invoke-Git {
    & git.exe @args
    if ($LASTEXITCODE -ne 0) { throw "git $args failed" }
}

$branch = (& git.exe rev-parse --abbrev-ref HEAD).Trim()
if ($branch -ne 'ESP32-Engine-Version') {
    throw "Current branch is '$branch'. Switch to ESP32-Engine-Version first."
}

# Files of version 2 that version 3 replaces or no longer needs.
$obsolete = @(
    'components/debug_log',
    'components/ebc_config',
    'components/ui_localization',
    'components/test_control/assets',
    'main/assets',
    'components/battery_dashboard/assets/brand_icon.png',
    'components/battery_dashboard/assets/brand_logo.png',
    'components/battery_dashboard/assets/dashboard.html',
    'components/battery_dashboard/assets/dashboard.js',
    'components/battery_dashboard/assets/favicon.ico',
    'components/battery_dashboard/assets/test_runs.html',
    'components/battery_dashboard/assets/test_runs.js',
    'components/ha_mqtt/assets/mqtt.html',
    'components/ha_mqtt/assets/mqtt.js',
    'components/mariadb_sync/assets/mariadb.html',
    'components/mariadb_sync/assets/mariadb.js',
    'main/Kconfig.projbuild',
    'main/ds3231_time.c',
    'main/ds3231_time.h',
    'main/ebc_config_web.cpp',
    'main/ebc_config_web.h',
    'main/led_policy.c',
    'main/led_policy.h',
    'main/led_settings.cpp',
    'main/led_settings.h',
    'main/local_discovery.c',
    'main/local_discovery.h',
    'main/rtc_clock.c',
    'main/rtc_clock.h',
    'partitions.csv',
    'dependencies.lock',
    'cmake/copy_license_bundle.cmake',
    'cmake/upload_firmware_sftp.cmake'
)
foreach ($path in $obsolete) {
    Invoke-Git rm -r -q --ignore-unmatch -- $path
}

# Submodules of version 2.
foreach ($sub in @('external/ota-suite', 'external/sd-card-manager')) {
    if (& git.exe config -f .gitmodules --get "submodule.$sub.path") {
        Invoke-Git submodule deinit -f -- $sub
        Invoke-Git rm -q -f -- $sub
    }
    $moduleDir = Join-Path '.git/modules' $sub
    if (Test-Path $moduleDir) { Remove-Item -Recurse -Force $moduleDir }
    if (Test-Path $sub) { Remove-Item -Recurse -Force $sub }
}

# ESP32 Engine as submodule.
if (-not (Test-Path 'external/esp32-engine/components/eng_core')) {
    if (Test-Path 'external/esp32-engine') { Remove-Item -Recurse -Force 'external/esp32-engine' }
    Invoke-Git submodule add $EngineUrl external/esp32-engine
}
Invoke-Git submodule update --init --recursive
if (-not (Test-Path 'external/esp32-engine/boards/ebctester/sdkconfig.defaults')) {
    Write-Warning ('external/esp32-engine has no boards/ebctester. Push the engine ' +
                   'with that board first, then run: git -C external/esp32-engine pull')
}

# GitHub Actions workflow from the engine template.
New-Item -ItemType Directory -Force '.github/workflows' | Out-Null
Copy-Item -Force 'external/esp32-engine/tools/github/firmware.yml' '.github/workflows/firmware.yml'

# Local build files of version 2 (not tracked).
foreach ($path in @('build', 'managed_components', 'sdkconfig', 'sdkconfig.old')) {
    if (Test-Path $path) { Remove-Item -Recurse -Force $path }
}

Write-Host ''
Write-Host 'Done. Next steps:'
Write-Host '  git status                      (check, then commit when ready)'
Write-Host '  idf.py build'
Write-Host '  idf.py -p COMx erase-flash      (once: new partition table)'
Write-Host '  idf.py -p COMx flash monitor'
