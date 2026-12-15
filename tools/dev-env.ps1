# Prepares the current PowerShell session for building degitx common on Windows.
#
# Usage (dot-source it, so the environment stays in your session):
#   . tools/dev-env.ps1             # x64 target: windows-msvc-*, windows-clangcl-* presets
#   . tools/dev-env.ps1 -Arch x86   # x86 target: windows-*-x86-* presets (use a separate shell)
#
# - Enters the Visual Studio 2022 developer environment (x64 host, x64 or x86 target) for
#   MSVC/clang-cl. A shell holds one target environment: switching needs a new shell.
# - Sets VCPKG_ROOT (default C:\vcpkg) if it is not set.
# - Sets ANDROID_NDK_HOME to the newest installed NDK if it is not set (for android-* presets).
# Safe to run more than once.

param(
    [ValidateSet('x64', 'x86')]
    [string]$Arch = 'x64'
)

$ErrorActionPreference = 'Stop'

# The VS developer shell points VCPKG_ROOT at the vcpkg bundled with Visual Studio; we need the
# standalone checkout that matches the builtin-baseline in vcpkg.json, so remember the user's value.
$userVcpkgRoot = $env:VCPKG_ROOT

if (-not $env:VSCMD_VER) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path $vswhere)) { throw 'vswhere.exe not found: install Visual Studio 2022 Build Tools' }
    # vsdevcmd.bat calls vswhere by name.
    $env:PATH = "$(Split-Path $vswhere);$env:PATH"
    $vsPath = & $vswhere -latest -products * -version '[17.14,18.0)' `
        -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vsPath) { throw 'Visual Studio 2022 17.14+ with the C++ x64 tools was not found' }
    $devShell = Join-Path $vsPath 'Common7\Tools\Launch-VsDevShell.ps1'
    $targetArch = if ($Arch -eq 'x86') { 'x86' } else { 'amd64' }
    & $devShell -Arch $targetArch -HostArch amd64 -SkipAutomaticLocation | Out-Null
    Write-Host "MSVC environment: VS $env:VSCMD_VER, target $env:VSCMD_ARG_TGT_ARCH ($vsPath)"
} else {
    Write-Host "MSVC environment already active: VS $env:VSCMD_VER, target $env:VSCMD_ARG_TGT_ARCH"
    if ($env:VSCMD_ARG_TGT_ARCH -and $env:VSCMD_ARG_TGT_ARCH -ne $Arch) {
        Write-Warning "This shell targets $env:VSCMD_ARG_TGT_ARCH, not ${Arch}: open a new shell for -Arch ${Arch}"
    }
}

if ($userVcpkgRoot -and $userVcpkgRoot -notlike '*\Microsoft Visual Studio\*') {
    $env:VCPKG_ROOT = $userVcpkgRoot
} else {
    $env:VCPKG_ROOT = 'C:\vcpkg'
}
if (-not (Test-Path (Join-Path $env:VCPKG_ROOT 'scripts\buildsystems\vcpkg.cmake'))) {
    Write-Warning "VCPKG_ROOT=$env:VCPKG_ROOT does not look like a vcpkg checkout"
}
Write-Host "VCPKG_ROOT: $env:VCPKG_ROOT"

if (-not $env:ANDROID_NDK_HOME) {
    $sdk = if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { Join-Path $env:LOCALAPPDATA 'Android\Sdk' }
    $ndkDir = Join-Path $sdk 'ndk'
    if (Test-Path $ndkDir) {
        $latest = Get-ChildItem $ndkDir -Directory |
            Sort-Object { [version]($_.Name -replace '[^0-9.].*$', '') } -Descending |
            Select-Object -First 1
        if ($latest) { $env:ANDROID_NDK_HOME = $latest.FullName }
    }
}
if ($env:ANDROID_NDK_HOME) {
    Write-Host "ANDROID_NDK_HOME: $env:ANDROID_NDK_HOME"
}

# The MSVC 17.14 ASan runtime cannot hook one ntdll function on Windows Insider builds
# (10.0.28000+: "interception_win: unhandled instruction") and aborts at startup. It is a runtime
# limitation, not a defect in tested code; let ASan continue there. Released Windows (CI) is unaffected.
if ([System.Environment]::OSVersion.Version.Build -ge 28000 -and -not $env:ASAN_WIN_CONTINUE_ON_INTERCEPTION_FAILURE) {
    $env:ASAN_WIN_CONTINUE_ON_INTERCEPTION_FAILURE = '1'
    Write-Host 'ASAN_WIN_CONTINUE_ON_INTERCEPTION_FAILURE=1 (Windows Insider build workaround)'
}
