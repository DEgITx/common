# Runs degitx test executables of an Android build on a connected device or emulator.
#
# Usage:
#   tools/android-test.ps1 [-Preset android-arm64-debug] [-Filter '<gtest filter>'] [-Serial <id>]
#
# Pushes every degitx_test_* and degitx_fuzz_replay_* binary of build/<Preset> plus the fuzz
# corpus to /data/local/tmp/degitx, runs them and exits non-zero if any of them fails.
# Binaries are linked with the static C++ runtime, so nothing else has to be pushed.

param(
    [string]$Preset = 'android-arm64-debug',
    [string]$Filter = '*',
    [string]$Serial = ''
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$buildDir = Join-Path $root "build/$Preset"
$remote = '/data/local/tmp/degitx'

if (-not (Test-Path $buildDir)) { throw "Build directory not found: $buildDir (build the preset first)" }

$adbArgs = @()
if ($Serial) { $adbArgs += @('-s', $Serial) }

function Invoke-Adb {
    & adb @adbArgs @args
    if ($LASTEXITCODE -ne 0) { throw "adb $($args -join ' ') failed with exit code $LASTEXITCODE" }
}

$tests = @(Get-ChildItem $buildDir -Recurse -File -Include 'degitx_test_*', 'degitx_fuzz_replay_*' |
    Where-Object { -not $_.Extension })
if ($tests.Count -eq 0) { throw "No test executables found in $buildDir" }

Invoke-Adb shell "rm -rf $remote && mkdir -p $remote"
Invoke-Adb push (Join-Path $root 'fuzz/corpus') "$remote/corpus" | Out-Null

$failed = @()
foreach ($test in $tests) {
    Invoke-Adb push $test.FullName "$remote/$($test.Name)" | Out-Null
    Invoke-Adb shell "chmod 755 $remote/$($test.Name)"

    if ($test.Name -like 'degitx_fuzz_replay_*') {
        $corpus = $test.Name.Substring('degitx_fuzz_replay_'.Length)
        $command = "cd $remote && ./$($test.Name) corpus/$corpus"
    } else {
        $command = "cd $remote && ./$($test.Name) --gtest_filter='$Filter'"
    }

    Write-Host "==> $($test.Name)" -ForegroundColor Cyan
    & adb @adbArgs shell $command
    if ($LASTEXITCODE -ne 0) { $failed += $test.Name }
}

Write-Host ''
if ($failed.Count -gt 0) {
    Write-Host "FAILED: $($failed -join ', ')" -ForegroundColor Red
    exit 1
}
Write-Host "All $($tests.Count) test executable(s) passed on the device." -ForegroundColor Green
