#requires -Version 7.2
# Build a clean, app-local Windows x64 folder and ZIP from a Release build.
# Never package a previously used player folder or replace an existing copy.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string]$BuildDirectory,
    [Parameter(Mandatory)] [string]$Destination,
    [string]$RuntimeDirectory,
    [string]$SamplePath,
    [switch]$PublicRelease
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$build = (Resolve-Path -LiteralPath $BuildDirectory).Path
$cache = Get-Content -LiteralPath (Join-Path $build 'CMakeCache.txt') -Raw
if ($cache -notmatch '(?m)^CMAKE_BUILD_TYPE:STRING=Release\r?$' -or
    $cache -notmatch '(?m)^ATK_DEPENDENCY_MATERIALS_DIR:PATH=.+[^\r\n]\r?$') {
    throw 'Configure a Windows Release build with ATK_DEPENDENCY_MATERIALS_DIR first.'
}
if ($cache -notmatch '(?m)^CMAKE_COMMAND:INTERNAL=([^\r\n]+)') { throw 'CMake not found in the build tree.' }
$cmake = $Matches[1]
$dest = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Destination).TrimEnd('\','/')
$zip = "$dest.zip"
if ($PublicRelease) {
    if ($SamplePath) { throw 'Public ZIPs cannot include local media.' }
    $version = (Get-Item -LiteralPath "$build/bin/ATKPlayer.exe").VersionInfo.ProductVersion
    if ($version -notmatch '^\d+\.\d+\.\d+-jp\.\d+$' -or
        (Split-Path -Leaf $dest) -cne "ATK-Player-JP-$version-Windows-x64") {
        throw 'Use a versioned ATK-Player-JP-<version>-Windows-x64 destination.'
    }
    $zip = Join-Path (Split-Path -Parent $dest) 'ATK-Player-JP-Windows-x64.zip'
}
foreach ($target in $dest, $zip, "$zip.sha256") {
    if (Test-Path -LiteralPath $target) { throw "Choose an unused destination. Already exists: $target" }
}

if (!$RuntimeDirectory) {
    if (!$env:VCToolsRedistDir) { throw 'Use an x64 Developer PowerShell or provide -RuntimeDirectory.' }
    $candidates = @(Get-ChildItem -LiteralPath "$env:VCToolsRedistDir/x64" -Directory -Filter 'Microsoft.VC*.CRT')
    if ($candidates.Count -ne 1) { throw 'Specify one Microsoft.VC*.CRT directory using -RuntimeDirectory.' }
    $RuntimeDirectory = $candidates[0].FullName
}
$crt = (Resolve-Path -LiteralPath $RuntimeDirectory).Path
if ($crt -notmatch '\\x64\\Microsoft\.VC\d+\.CRT$') { throw 'Expected the VS Redist x64 CRT directory.' }
# The MSVC imports of the app, Qt plugins, media DLLs and these runtimes.
$redist = 'msvcp140.dll','msvcp140_1.dll','msvcp140_2.dll','vcruntime140.dll','vcruntime140_1.dll'
foreach ($name in $redist) {
    $sig = Get-AuthenticodeSignature -LiteralPath (Join-Path $crt $name)
    if ($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Subject -notmatch 'O=Microsoft Corporation,') {
        throw "Unverified Microsoft runtime: $name"
    }
}
if ($SamplePath) {
    $sample = Get-Item -LiteralPath $SamplePath
    if ($sample.PSIsContainer -or $sample.Extension -ne '.mov') { throw 'Specify one test MOV.' }
}

# Use the same install rules and windeployqt plugin selection as other builds.
$null = New-Item -Path $dest -ItemType Directory
& $cmake --install $build --config Release --prefix $dest
if ($LASTEXITCODE) { throw 'cmake --install failed.' }
$bin = Join-Path $dest 'bin'
if (!(Test-Path -LiteralPath "$bin/ATKPlayer.exe" -PathType Leaf)) { throw 'Expected a bin/ install.' }
foreach ($item in Get-ChildItem -LiteralPath $bin -Force) {
    if ($item.PSIsContainer -or $item.Extension -notin '.exe','.dll','.conf') {
        throw "Unexpected item under bin: $item"
    }
    Move-Item -LiteralPath $item.FullName -Destination $dest
}
# Only an empty directory from this fresh install can be removed.
[IO.Directory]::Delete($bin, $false)
foreach ($name in $redist) {
    Copy-Item -LiteralPath (Join-Path $crt $name) -Destination $dest
}
Set-Content -LiteralPath "$dest/qt.conf" -Encoding ascii -Value @('[Paths]', 'Prefix=.', 'Plugins=plugins', 'Binaries=.')
Set-Content -LiteralPath "$dest/portable.flag" -Encoding ascii -Value 'ATK Player JP'
$null = New-Item -ItemType Directory -Path "$dest/data"
Copy-Item -LiteralPath "$PSScriptRoot/portable-ja.txt" -Destination "$dest/はじめに.txt"
Copy-Item -LiteralPath "$PSScriptRoot/../../docs/USER_GUIDE_JA.html" -Destination "$dest/操作マニュアル.html"
if ($SamplePath) {
    $null = New-Item -ItemType Directory -Path "$dest/samples"
    Copy-Item -LiteralPath $sample.FullName -Destination "$dest/samples"
}

$deps = "$dest/licenses/dependencies"
$lock = Get-Content -LiteralPath "$deps/DEPENDENCY-SOURCE-LOCK.json" -Raw | ConvertFrom-Json
if ((Get-Item -LiteralPath "$dest/Qt6Core.dll").VersionInfo.ProductVersion -ne "$($lock.qt_version).0" -or
    (Get-Item -LiteralPath "$dest/libz.dll").VersionInfo.ProductVersion -ne $lock.zlib_version) {
    throw 'Rebuild the dependency materials with the Qt and zlib versions used by this build.'
}
# Compare the whole inventory so that an old, incomplete or reused directory
# cannot silently add other material to the portable ZIP.
$records = @(Get-Content -LiteralPath "$deps/SHA256SUMS.txt")
$files = @(Get-ChildItem -LiteralPath $deps -File -Recurse -Force)
if ($records.Count -ne $files.Count - 1) { throw 'Unexpected dependency inventory.' }
foreach ($file in $files) {
    $relative = [IO.Path]::GetRelativePath($deps, $file.FullName).Replace('\','/')
    if ($relative -eq 'SHA256SUMS.txt') { continue }
    $hash = (Get-FileHash -LiteralPath $file.FullName).Hash
    if ("$hash  $relative" -notin $records) { throw "Dependency checksum mismatch: $relative" }
}
$ffmpeg = Get-Content -LiteralPath "$deps/FFmpeg-BUILD-CONFIGURATION.json" -Raw | ConvertFrom-Json -AsHashtable
if ($ffmpeg.Count -ne 5 -or ($ffmpeg.Keys | Where-Object { $_ -notmatch '^(avcodec|avformat|avutil|swresample|swscale)-\d+\.dll$' })) { throw 'Expected exactly five FFmpeg libraries.' }
foreach ($name in $ffmpeg.Keys) {
    $hash = (Get-FileHash -LiteralPath (Join-Path $dest $name)).Hash
    if ($hash -ne $ffmpeg[$name].sha256) { throw "FFmpeg materials and runtime differ for $name" }
}
foreach ($name in 'plugins/platforms/qwindows.dll','plugins/multimedia/windowsmediaplugin.dll','plugins/imageformats/qjpeg.dll',
                  'licenses/dependencies/SHA256SUMS.txt','libz.dll','Qt6Core.dll','Qt6Multimedia.dll') {
    if (!(Test-Path -LiteralPath (Join-Path $dest $name) -PathType Leaf)) { throw "Missing $name" }
}
$unexpected = @(Get-ChildItem -LiteralPath $dest -File -Recurse | Where-Object {
    ($_.Extension -eq '.exe' -and $_.Name -ne 'ATKPlayer.exe') -or
    $_.Extension -in '.pdb','.lib','.ini','.msi' -or $_.Name -in 'ffmpegmediaplugin.dll','Qt6Test.dll','reviews.json'
})
if ($unexpected) { throw "Unexpected payload: $($unexpected.Name -join ', ')" }

[IO.Compression.ZipFile]::CreateFromDirectory($dest, $zip, [IO.Compression.CompressionLevel]::Optimal, $true)
$hash = (Get-FileHash -LiteralPath $zip).Hash.ToLowerInvariant()
Set-Content -LiteralPath "$zip.sha256" -Encoding utf8 -Value "$hash  $([IO.Path]::GetFileName($zip))"
if ($PublicRelease) {
    & python -B -X utf8 "$PSScriptRoot/publish_portable.py" $version $zip
    if ($LASTEXITCODE) { throw 'Public archive audit failed. Do not upload this ZIP.' }
}
Write-Host "Player: $dest/ATKPlayer.exe"
Write-Host "Archive: $zip"
Write-Host "SHA-256: $hash"
