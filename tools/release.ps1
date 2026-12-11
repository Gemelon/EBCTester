# SPDX-FileCopyrightText: 2026 Thomas Stoll
# SPDX-License-Identifier: Apache-2.0
#
# One-button release of EBCTester.
#
#   powershell -ExecutionPolicy Bypass -File tools/release.ps1
#
# 1. Commits and pushes open changes of the ESP32 Engine working copy.
# 2. Points the submodule external/esp32-engine to that engine commit.
# 3. Builds the firmware (idf.py build) and checks the German texts.
# 4. Makes sure PROJECT_VER is newer than the latest release on GitHub.
# 5. Moves "## Unreleased" in CHANGELOG.md to the new version.
# 6. Shows everything and asks ONE question; then commits and pushes.
#    GitHub Actions builds the release, publishes the update and the
#    web flasher. The script waits for it (if the GitHub CLI "gh" is
#    installed) and opens the web flasher.
#
# Nothing is pushed before the question is answered with "y".
# The script never flashes a device.

param(
    [string]$Message = ""
)

# Native commands are checked by their exit code (Windows PowerShell 5.1
# turns stderr output into errors when ErrorActionPreference is Stop).
$ErrorActionPreference = "Continue"
$Project = Split-Path -Parent $PSScriptRoot
$Engine = $env:ESP32_ENGINE_DIR
if (-not $Engine) { $Engine = "D:\Projekte\Projekte_2026\ESP32-Engine\ESP32-Engine" }
$IdfExport = "C:\esp\v6.0.1\esp-idf\export.ps1"
$WebFlasher = "https://gemelon.github.io/EBCTester/"
$Actions = "https://github.com/Gemelon/EBCTester/actions"

function Step($text) { Write-Host ""; Write-Host "==> $text" -ForegroundColor Cyan }
function Fail($text) { Write-Host ""; Write-Host "STOP: $text" -ForegroundColor Red; exit 1 }

# Stops the script when the last native command failed.
function Check($what) { if ($LASTEXITCODE -ne 0) { Fail "$what failed (exit code $LASTEXITCODE)." } }
function Yes($answer) { return @("y", "j", "yes", "ja") -contains $answer.Trim().ToLower() }

# Output of a native command as text (empty on error).
function Text {
    $cmd = $args[0]
    $rest = @()
    if ($args.Count -gt 1) { $rest = $args[1..($args.Count - 1)] }
    $out = & $cmd @rest 2>$null
    if ($LASTEXITCODE -ne 0) { return "" }
    return (($out | Out-String).Trim())
}

function Get-ProjectVersion {
    $m = Select-String -Path (Join-Path $Project "CMakeLists.txt") -Pattern 'set\(PROJECT_VER "(\d+\.\d+\.\d+)"\)'
    if (-not $m) { Fail "No set(PROJECT_VER ...) in CMakeLists.txt." }
    return [version]$m.Matches[0].Groups[1].Value
}

function Set-ProjectVersion([version]$v) {
    $path = Join-Path $Project "CMakeLists.txt"
    $content = [IO.File]::ReadAllText($path)
    $content = [regex]::Replace($content, 'set\(PROJECT_VER "\d+\.\d+\.\d+"\)', "set(PROJECT_VER `"$v`")")
    [IO.File]::WriteAllText($path, $content)
}

Set-Location $Project
# Python tools print UTF-8 text (arrows, umlauts); the Windows console would
# otherwise use cp1252 and the tool would crash.
$env:PYTHONIOENCODING = "utf-8"
$env:PYTHONUTF8 = "1"
try { [Console]::OutputEncoding = [Text.Encoding]::UTF8 } catch { }

# ---- ESP-IDF environment ----------------------------------------------------
if (-not (Get-Command idf.py -ErrorAction SilentlyContinue)) {
    Step "Loading the ESP-IDF environment"
    if (-not (Test-Path $IdfExport)) { Fail "ESP-IDF not found at $IdfExport." }
    . $IdfExport | Out-Null
    if (-not (Get-Command idf.py -ErrorAction SilentlyContinue)) { Fail "idf.py still not available." }
}

# ---- latest release on GitHub ---------------------------------------------------
Step "Asking GitHub for the latest release"
git fetch --quiet origin
Check "git fetch"
$latest = [version]"0.0.0"
foreach ($line in (git ls-remote --tags --refs origin)) {
    if ($line -match 'refs/tags/v(\d+\.\d+\.\d+)$') {
        $v = [version]$Matches[1]
        if ($v -gt $latest) { $latest = $v }
    }
}
Write-Host "Latest release: v$latest"
$behind = Text git rev-list --count 'HEAD..@{u}'
if ($behind -and [int]$behind -gt 0) { Fail "GitHub has $behind newer commit(s). Run 'git pull' first." }

# ---- message ------------------------------------------------------------------
if (-not $Message) {
    Write-Host ""
    $Message = Read-Host "What changed? One short line in English (Enter = no text)"
}
$Message = $Message.Trim()

# ---- 1. ESP32 Engine ------------------------------------------------------------
Step "ESP32 Engine: $Engine"
if (-not (Test-Path (Join-Path $Engine ".git"))) { Fail "No engine working copy at $Engine." }
$engineChanges = Text git -C $Engine status --porcelain
if ($engineChanges) {
    Write-Host $engineChanges
    $answer = Read-Host "Commit and push these engine changes? (y/n)"
    if (-not (Yes $answer)) { Fail "Engine not committed. Nothing was changed." }
    $engineMessage = $Message
    if (-not $engineMessage) { $engineMessage = "engine: changes for EBCTester" }
    git -C $Engine add -A
    Check "git add (engine)"
    git -C $Engine commit --quiet -m $engineMessage
    Check "git commit (engine)"
}
$engineAhead = Text git -C $Engine rev-list --count '@{u}..HEAD'
if ($engineChanges -or ($engineAhead -and [int]$engineAhead -gt 0)) {
    git -C $Engine push --quiet
    Check "git push (engine)"
    Write-Host "Engine pushed."
} else {
    Write-Host "Engine: nothing to commit."
}
$engineSha = Text git -C $Engine rev-parse HEAD

# ---- 2. submodule ----------------------------------------------------------------
Step "Submodule external/esp32-engine"
$subSha = Text git -C external/esp32-engine rev-parse HEAD
if ($subSha -ne $engineSha) {
    git -C external/esp32-engine fetch --quiet origin
    Check "git fetch (submodule)"
    git -C external/esp32-engine checkout --quiet $engineSha
    Check "git checkout (submodule)"
    Write-Host "Submodule now at $($engineSha.Substring(0, 8))."
} else {
    Write-Host "Submodule is up to date."
}

# ---- 3. build and checks ---------------------------------------------------------------
Step "Building the firmware (idf.py build)"
if ($env:IDF_PATH -and (Test-Path (Join-Path $env:IDF_PATH "tools\idf.py"))) {
    python (Join-Path $env:IDF_PATH "tools\idf.py") build
} else {
    idf.py build
}
Check "idf.py build"
if (-not (Test-Path (Join-Path $Project "build\EBCTester.bin"))) { Fail "The build produced no build\EBCTester.bin." }
Write-Host "Build OK."

Step "Checking the German texts"
$catalogs = Get-ChildItem -Path main, components -Recurse -Filter "*_de.json" |
    Where-Object { $_.FullName -notmatch '\\(build|managed_components)\\' }
$i18nArgs = @("external/esp32-engine/tools/check_i18n.py", "--project", "main", "--project", "components")
foreach ($c in $catalogs) { $i18nArgs += @("--catalog", $c.FullName) }
$i18n = & python @i18nArgs 2>&1
$i18n | Where-Object { $_ -notmatch '^note:' } | ForEach-Object { Write-Host $_ }
if ($LASTEXITCODE -ne 0) { Fail "German texts are missing (see above)." }

# ---- 4. version --------------------------------------------------------------------
$version = Get-ProjectVersion
if ($version -le $latest) {
    $version = [version]"$($latest.Major).$($latest.Minor).$($latest.Build + 1)"
    Set-ProjectVersion $version
    Write-Host "PROJECT_VER raised to $version (must be newer than v$latest)."
}

# ---- 5. changelog ------------------------------------------------------------------
$changelog = Join-Path $Project "CHANGELOG.md"
$text = [IO.File]::ReadAllText($changelog)
$originalChangelog = $text
$nl = "`n"
if ($text.Contains("`r`n")) { $nl = "`r`n" }
$date = Get-Date -Format "yyyy-MM-dd"
$heading = "## [$version] - $date"
if (-not $text.Contains("## [$version]")) {
    $entry = ""
    if ($Message) { $entry = "- $Message$nl" }
    $entry = $entry.Replace('$', '$$')
    if ($text -match "(?m)^## Unreleased\r?$") {
        $re = [regex]"(?m)^## Unreleased\r?\n(\r?\n)?"
        $new = $re.Replace($text, "## Unreleased$nl$nl$heading$nl$nl$entry", 1)
    } else {
        $re = [regex]"(?m)^## "
        $new = $re.Replace($text, "## Unreleased$nl$nl$heading$nl$nl$entry$nl## ", 1)
    }
    [IO.File]::WriteAllText($changelog, $new)
}

# ---- 6. the one question ---------------------------------------------------------------
Step "Ready"
git status --short
Write-Host ""
Write-Host "Version:  $version   (latest release: v$latest)"
if ($Message) { Write-Host "Message:  $Message" }
Write-Host "A push publishes v$version on GitHub, as an update for all devices and in the web flasher."
$answer = Read-Host "Publish release $version now? (y/n)"
if (-not (Yes $answer)) {
    [IO.File]::WriteAllText($changelog, $originalChangelog)
    Write-Host "Not published. The changes stay in your folder, nothing was committed in EBCTester." -ForegroundColor Yellow
    exit 0
}

$subject = "Release $version"
if ($Message) { $subject = "Release ${version}: $Message" }
git add -A
Check "git add"
git commit --quiet -m $subject
Check "git commit"
git push --quiet
Check "git push"
Write-Host "Pushed: $subject" -ForegroundColor Green

# ---- 7. wait for GitHub Actions ---------------------------------------------------------
if (Get-Command gh -ErrorAction SilentlyContinue) {
    Step "Waiting for the 'Firmware' workflow on GitHub (a few minutes)"
    Start-Sleep -Seconds 10
    $sha = Text git rev-parse HEAD
    $runId = Text gh run list --workflow firmware.yml --commit $sha --limit 1 --json databaseId --jq ".[0].databaseId"
    if ($runId) {
        gh run watch $runId --exit-status
        if ($LASTEXITCODE -ne 0) {
            Start-Process "$Actions/runs/$runId"
            Fail "The workflow failed. The page with the error is open in the browser."
        }
        Write-Host "Release v$version is published." -ForegroundColor Green
        Start-Process $WebFlasher
        exit 0
    }
}
Write-Host ""
Write-Host "GitHub now builds v$version. Progress: $Actions"
Write-Host "When it is green, the web flasher has the new version: $WebFlasher"
Start-Process $Actions
