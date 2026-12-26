#requires -Version 7.4
param(
    [Parameter(Mandatory)]
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true

$vswhere = "${env:ProgramFiles(x86)}/Microsoft Visual Studio/Installer/vswhere.exe"
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'MSVC x64 is required' }
Import-Module "$vs/Common7/Tools/Microsoft.VisualStudio.DevShell.dll"
# The developer shell selects Visual Studio's bundled vcpkg. Keep our pinned checkout.
$pinnedRoot = $env:VCPKG_ROOT
Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null
$env:VCPKG_ROOT = $pinnedRoot

$preset = "windows-$($Configuration.ToLowerInvariant())"
$tools = "$env:ATK_VCPKG_INSTALLED_DIR/x64-windows/tools/ffmpeg"
$env:PATH = "$env:QT_ROOT/bin;$env:PATH"
# windows-release defaults to RelWithDebInfo. Exercise the actual Release configuration.
cmake --preset $preset "-DCMAKE_BUILD_TYPE=$Configuration" "-DATK_VERSION_SUFFIX=jp.ci" `
    "-DVCPKG_MANIFEST_INSTALL=OFF" "-DVCPKG_APPLOCAL_DEPS=OFF" `
    "-DATK_FFMPEG_EXECUTABLE=$tools/ffmpeg.exe" "-DATK_FFPROBE_EXECUTABLE=$tools/ffprobe.exe"
cmake --build --preset $preset --parallel 4

$env:ATK_NO_OPEN_EXPORTS = '1'
$env:QT_QPA_PLATFORM = 'offscreen:configfile=../../screen.json'
$env:QT_PLUGIN_PATH = "$env:QT_ROOT/plugins"
$env:QT_LOGGING_RULES = 'atk.*.debug=false'
try {
    ctest --preset $preset --no-tests=error --timeout 300 --output-on-failure
} catch {
    # GUI suites write their assertions beside the executable on Windows.
    Get-ChildItem -LiteralPath "build/$preset/bin" -Filter '*-results.txt' |
        Select-String -Pattern '^(FAIL!|QFATAL)' -Context 0,3 | ForEach-Object {
            Write-Host $_.Line
            $_.Context.PostContext | ForEach-Object { Write-Host $_ }
        }
    throw
}
