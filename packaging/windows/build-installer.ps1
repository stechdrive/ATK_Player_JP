[CmdletBinding()]
param(
    [string]$VersionSuffix = "rc1",
    [string]$WixVersion = "4.0.6",
    [string]$DotNetSdkVersion = "8.0.419",
    [string]$PythonExecutable,
    [switch]$SkipBuild,
    [switch]$SkipTests,
    [switch]$SkipSmokeTest,
    [string]$CertificateThumbprint,
    [string]$PfxPath,
    [string]$PfxPassword,
    # Azure Trusted Signing: path to Azure.CodeSigning.Dlib.dll (from the
    # Microsoft.Trusted.Signing.Client package) and the metadata.json naming the
    # account and certificate profile. See packaging/windows/CODE_SIGNING.md.
    [string]$TrustedSigningDlib,
    [string]$TrustedSigningMetadata,
    [string]$TimestampUrl
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest

# A source snapshot must accompany a build validated against that source.
# Older build trees have no source fingerprint that makes -SkipBuild safe.
if ($SkipBuild) {
    throw "-SkipBuild is not supported for source-bearing packages. Run without it to build the executable from the source being bundled."
}

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repoRoot = (Resolve-Path (Join-Path $scriptDir "../..")).Path
$packageRoot = Join-Path $repoRoot "build/package/windows"
$buildDir = Join-Path $repoRoot "build/windows-package"
$stageDir = Join-Path $packageRoot "stage"
$toolsDir = Join-Path $packageRoot "tools"
$dependencyMaterialsDir = Join-Path $packageRoot "compliance/materials"
# CMake owns the public version; MSI versions cannot carry a prerelease suffix.
$projectCmake = Get-Content -LiteralPath (Join-Path $repoRoot "CMakeLists.txt") -Raw
if ($projectCmake -notmatch '(?s)project\(ATKPlayer\s+VERSION\s+(\d+\.\d+\.\d+)\s') {
    throw "Cannot determine the ATKPlayer project version from CMakeLists.txt."
}
$productVersion = $Matches[1]
$manifestVersion = (Get-Content -LiteralPath (Join-Path $repoRoot "vcpkg.json") -Raw | ConvertFrom-Json).version
if ($manifestVersion -ne $productVersion) { throw "vcpkg project version differs from CMake: $manifestVersion vs $productVersion" }
$displayVersion = if ($VersionSuffix) { "$productVersion-$VersionSuffix" } else { $productVersion }
if ($env:GITHUB_REF_TYPE -eq "tag" -and $env:GITHUB_REF_NAME -ne "v$displayVersion") {
    throw "Release tag $env:GITHUB_REF_NAME differs from v$displayVersion."
}
$msiPath = Join-Path $packageRoot "ATK-Player-$displayVersion-Windows-x64.msi"

function Assert-LastExitCode([string]$Action) {
    if ($LASTEXITCODE -ne 0) { throw "$Action failed with exit code $LASTEXITCODE" }
}

function Get-Sha256([string]$Path) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $stream = [IO.File]::OpenRead($Path)
    try {
        return [BitConverter]::ToString($sha.ComputeHash($stream)).Replace("-", "").ToLowerInvariant()
    } finally {
        $stream.Dispose()
        $sha.Dispose()
    }
}

function Resolve-RequiredCommand([string]$Name) {
    $command = Get-Command $Name -ErrorAction SilentlyContinue
    if (-not $command) { throw "Required command '$Name' was not found." }
    return $command.Source
}

function Resolve-Wix {
    $installed = Get-Command wix -ErrorAction SilentlyContinue
    if ($installed) { return $installed.Source }

    $wixExe = Join-Path $toolsDir "wix/wix.exe"
    if (Test-Path $wixExe) { return $wixExe }

    New-Item -ItemType Directory -Path $toolsDir -Force | Out-Null
    $dotnet = Get-Command dotnet -ErrorAction SilentlyContinue
    $hasSdk = $false
    if ($dotnet) {
        $sdks = & $dotnet.Source --list-sdks 2>$null
        $hasSdk = [bool]$sdks
    }

    if (-not $hasSdk) {
        $dotnetRoot = Join-Path $toolsDir "dotnet"
        $dotnetExe = Join-Path $dotnetRoot "dotnet.exe"
        if (-not (Test-Path $dotnetExe)) {
            $installer = Join-Path $toolsDir "dotnet-install.ps1"
            Invoke-WebRequest https://dot.net/v1/dotnet-install.ps1 -OutFile $installer
            & powershell -NoProfile -ExecutionPolicy Bypass -File $installer `
                -Version $DotNetSdkVersion -InstallDir $dotnetRoot -NoPath
            Assert-LastExitCode "Developer-local .NET SDK bootstrap"
        }
        $dotnet = [pscustomobject]@{ Source = $dotnetExe }
    }

    $wixDir = Split-Path -Parent $wixExe
    New-Item -ItemType Directory -Path $wixDir -Force | Out-Null
    & $dotnet.Source tool install wix --tool-path $wixDir --version $WixVersion | Out-Host
    Assert-LastExitCode "WiX Toolset bootstrap"
    if (-not (Test-Path $wixExe)) { throw "WiX bootstrap did not create $wixExe" }
    return $wixExe
}

function Invoke-Signing([string]$Path) {
    if (-not $CertificateThumbprint -and -not $PfxPath -and -not $TrustedSigningDlib) {
        Write-Warning "UNSIGNED: no trusted signing certificate was supplied for $Path"
        return
    }
    $signtool = Resolve-RequiredCommand "signtool"
    $timestamp = "http://timestamp.digicert.com"
    if ($TrustedSigningDlib) { $timestamp = "http://timestamp.acs.microsoft.com" }
    if ($TimestampUrl) { $timestamp = $TimestampUrl }
    $arguments = @("sign", "/fd", "SHA256", "/td", "SHA256", "/tr", $timestamp)
    if ($TrustedSigningDlib) {
        if (-not $TrustedSigningMetadata) { throw "-TrustedSigningMetadata is required with -TrustedSigningDlib" }
        $arguments += @("/dlib", (Resolve-Path $TrustedSigningDlib).Path,
                        "/dmdf", (Resolve-Path $TrustedSigningMetadata).Path)
    } elseif ($CertificateThumbprint) {
        $arguments += @("/sha1", $CertificateThumbprint)
    } else {
        $arguments += @("/f", (Resolve-Path $PfxPath).Path)
        if ($PfxPassword) { $arguments += @("/p", $PfxPassword) }
    }
    $arguments += $Path
    & $signtool @arguments
    Assert-LastExitCode "Signing $Path"
}

function Get-StableWixId([string]$Prefix, [string]$Value) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        $bytes = [Text.Encoding]::UTF8.GetBytes($Value.ToLowerInvariant())
        $hash = [BitConverter]::ToString($sha.ComputeHash($bytes)).Replace("-", "")
        return "$Prefix$($hash.Substring(0, 24))"
    } finally {
        $sha.Dispose()
    }
}

function Get-RelativePath([string]$BasePath, [string]$TargetPath) {
    $separator = [IO.Path]::DirectorySeparatorChar
    $baseFull = [IO.Path]::GetFullPath($BasePath).TrimEnd($separator) + $separator
    $baseUri = [Uri]::new($baseFull)
    $targetUri = [Uri]::new([IO.Path]::GetFullPath($TargetPath))
    return [Uri]::UnescapeDataString($baseUri.MakeRelativeUri($targetUri).ToString()).Replace('/', $separator)
}

function New-WixFilesFragment([string]$SourceStage, [string]$OutputPath) {
    $namespace = "http://wixtoolset.org/schemas/v4/wxs"
    $settings = [System.Xml.XmlWriterSettings]::new()
    $settings.Indent = $true
    $settings.Encoding = [Text.UTF8Encoding]::new($false)
    $writer = [System.Xml.XmlWriter]::Create($OutputPath, $settings)
    try {
        $writer.WriteStartDocument()
        $writer.WriteStartElement("Wix", $namespace)

        $directories = @{}
        foreach ($file in Get-ChildItem $SourceStage -Recurse -File) {
            $relative = Get-RelativePath $SourceStage $file.FullName
            $directory = [IO.Path]::GetDirectoryName($relative)
            while ($directory) {
                $directories[$directory] = $true
                $directory = [IO.Path]::GetDirectoryName($directory)
            }
        }
        foreach ($directory in $directories.Keys | Sort-Object { ($_ -split '[\\/]').Count }, { $_ }) {
            $parent = [IO.Path]::GetDirectoryName($directory)
            $parentId = if ($parent) { Get-StableWixId "D" $parent } else { "INSTALLFOLDER" }
            $writer.WriteStartElement("Fragment", $namespace)
            $writer.WriteStartElement("DirectoryRef", $namespace)
            $writer.WriteAttributeString("Id", $parentId)
            $writer.WriteStartElement("Directory", $namespace)
            $writer.WriteAttributeString("Id", (Get-StableWixId "D" $directory))
            $writer.WriteAttributeString("Name", [IO.Path]::GetFileName($directory))
            $writer.WriteEndElement()
            $writer.WriteEndElement()
            $writer.WriteEndElement()
        }

        $componentIds = @()
        foreach ($file in Get-ChildItem $SourceStage -Recurse -File | Sort-Object FullName) {
            $relative = Get-RelativePath $SourceStage $file.FullName
            $directory = [IO.Path]::GetDirectoryName($relative)
            $directoryId = if ($directory) { Get-StableWixId "D" $directory } else { "INSTALLFOLDER" }
            $componentId = Get-StableWixId "C" $relative
            $componentIds += $componentId
            $writer.WriteStartElement("Fragment", $namespace)
            $writer.WriteStartElement("DirectoryRef", $namespace)
            $writer.WriteAttributeString("Id", $directoryId)
            $writer.WriteStartElement("Component", $namespace)
            $writer.WriteAttributeString("Id", $componentId)
            $writer.WriteAttributeString("Guid", "*")
            $writer.WriteStartElement("File", $namespace)
            $writer.WriteAttributeString("Id", (Get-StableWixId "F" $relative))
            $writer.WriteAttributeString("Source", $file.FullName)
            $writer.WriteAttributeString("Name", $file.Name)
            $writer.WriteAttributeString("KeyPath", "yes")
            $writer.WriteEndElement()
            $writer.WriteEndElement()
            $writer.WriteEndElement()
            $writer.WriteEndElement()
        }

        $writer.WriteStartElement("Fragment", $namespace)
        $writer.WriteStartElement("ComponentGroup", $namespace)
        $writer.WriteAttributeString("Id", "ApplicationFiles")
        foreach ($componentId in $componentIds) {
            $writer.WriteStartElement("ComponentRef", $namespace)
            $writer.WriteAttributeString("Id", $componentId)
            $writer.WriteEndElement()
        }
        $writer.WriteEndElement()
        $writer.WriteEndElement()
        $writer.WriteEndElement()
        $writer.WriteEndDocument()
    } finally {
        $writer.Dispose()
    }
}

Set-Location $repoRoot
Resolve-RequiredCommand "cmake" | Out-Null
Resolve-RequiredCommand "ninja" | Out-Null
$compilerCommand = Get-Command cl -ErrorAction SilentlyContinue
$compiler = if ($compilerCommand) {
    $compilerCommand.Source
} elseif ($env:VCToolsInstallDir) {
    Join-Path $env:VCToolsInstallDir "bin/Hostx64/x64/cl.exe"
} else {
    $null
}
if (-not $compiler -or -not (Test-Path $compiler)) {
    throw "The x64 MSVC compiler was not found. Run from a VS 2022 x64 developer environment."
}
$compiler = $compiler.Replace('\', '/')
$sdkBin = if ($env:WindowsSdkVerBinPath) { Join-Path $env:WindowsSdkVerBinPath "x64" } else { $null }
$resourceCompiler = if ($sdkBin) { Join-Path $sdkBin "rc.exe" } else { $null }
$manifestTool = if ($sdkBin) { Join-Path $sdkBin "mt.exe" } else { $null }
if (-not (Test-Path $resourceCompiler) -or -not (Test-Path $manifestTool)) {
    throw "Windows SDK x64 rc.exe/mt.exe were not found. Install the VS 2022 Windows SDK component."
}
$resourceCompiler = $resourceCompiler.Replace('\', '/')
$manifestTool = $manifestTool.Replace('\', '/')
$pythonCommand = if ($PythonExecutable) {
    Get-Item (Resolve-Path $PythonExecutable)
} else {
    Get-Command python -ErrorAction SilentlyContinue
}
if (-not $pythonCommand) {
    throw "Python 3 was not found. Put python on PATH or pass -PythonExecutable."
}
$python = if ($pythonCommand.PSObject.Properties.Name -contains "Source") {
    $pythonCommand.Source
} else {
    $pythonCommand.FullName
}
function Resolve-WixExtension([string]$Wix, [string]$Id) {
    # Pinned to the WiX version so a newer extension in the user's global
    # cache is never picked up by the 4.x compiler.
    $cacheDir = Join-Path $env:USERPROFILE ".wix/extensions/$Id/$WixVersion"
    $dll = Get-ChildItem $cacheDir -Recurse -Filter "$Id.dll" -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if (-not $dll) {
        & $Wix extension add -g "$Id/$WixVersion" | Out-Host
        Assert-LastExitCode "WiX extension $Id bootstrap"
        $dll = Get-ChildItem $cacheDir -Recurse -Filter "$Id.dll" -ErrorAction SilentlyContinue |
            Select-Object -First 1
    }
    if (-not $dll) { throw "WiX extension $Id $WixVersion was not found under $cacheDir" }
    return $dll.FullName
}

& $python --version | Out-Host
Assert-LastExitCode "Python 3 prerequisite"
$python = $python.Replace('\', '/')
if ($env:PROCESSOR_ARCHITECTURE -ne "AMD64") { throw "M6 packaging requires a Windows x64 host." }
if (-not $env:QT_ROOT -or -not (Test-Path $env:QT_ROOT)) { throw "QT_ROOT must point to Qt 6.12.1." }
if (-not $env:VCPKG_ROOT -or -not (Test-Path "$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake")) {
    throw "VCPKG_ROOT must point to the pinned vcpkg checkout."
}
$wix = Resolve-Wix
$actualWixVersion = & $wix --version
Assert-LastExitCode "WiX version query"
if ($actualWixVersion -notmatch "^$([regex]::Escape($WixVersion))(\+|\s|$)") {
    throw "WiX version $actualWixVersion differs from requested $WixVersion."
}
Write-Host "WiX: $actualWixVersion"
$wixExtensions = @(
    (Resolve-WixExtension $wix "WixToolset.UI.wixext"),
    (Resolve-WixExtension $wix "WixToolset.Util.wixext")
)

# Supply license notices and matching source inside both installer and portable
# stage. Archives are pinned/checksummed; no application code is changed.
$vcpkgInstalled = if ($env:ATK_VCPKG_INSTALLED_DIR) {
    $env:ATK_VCPKG_INSTALLED_DIR
} else {
    Join-Path $buildDir "vcpkg_installed"
}

# FFmpeg must exist before querying the actual runtime configuration. A fresh
# build below installs it through manifest mode; prepare materials after build.

if (-not $SkipBuild) {
    $configure = @(
        "-S", $repoRoot, "-B", $buildDir, "--fresh", "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=RelWithDebInfo", "-DCMAKE_CXX_COMPILER=$compiler",
        "-DCMAKE_RC_COMPILER=$resourceCompiler", "-DCMAKE_MT=$manifestTool",
        "-DPython3_EXECUTABLE=$python",
        "-DCMAKE_INSTALL_BINDIR=.",
        "-DATK_BUILD_TESTS=ON", "-DATK_VERSION_SUFFIX=$VersionSuffix",
        "-DATK_DEPENDENCY_MATERIALS_DIR=",
        "-DATK_QT_ROOT=$env:QT_ROOT",
        "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake",
        "-DVCPKG_TARGET_TRIPLET=x64-windows"
    )
    if ($env:ATK_VCPKG_INSTALLED_DIR) {
        $configure += "-DVCPKG_INSTALLED_DIR=$env:ATK_VCPKG_INSTALLED_DIR"
    }
    & cmake @configure
    Assert-LastExitCode "Release candidate configure"
    & cmake --build $buildDir
    Assert-LastExitCode "Release candidate build"
}

if (-not $SkipTests) {
    & ctest --test-dir $buildDir --output-on-failure
    Assert-LastExitCode "Release candidate tests"
}

& $python (Join-Path $scriptDir "prepare-dependency-materials.py") `
    --qt-root $env:QT_ROOT --ffmpeg-runtime (Join-Path $vcpkgInstalled "x64-windows/bin") `
    --wix-version $WixVersion --output $dependencyMaterialsDir `
    --cache (Join-Path $packageRoot "compliance/downloads")
Assert-LastExitCode "Dependency notices and corresponding source preparation"
& $python -m unittest discover -s (Join-Path $scriptDir "tests") -v
Assert-LastExitCode "Dependency materials regression tests"
# Reconfigure install rules only, using the existing build configuration.
& cmake -S $repoRoot -B $buildDir "-DATK_DEPENDENCY_MATERIALS_DIR=$dependencyMaterialsDir"
Assert-LastExitCode "Dependency materials install configuration"

$resolvedPackageRoot = [System.IO.Path]::GetFullPath($packageRoot)
$resolvedStage = [System.IO.Path]::GetFullPath($stageDir)
if (-not $resolvedStage.StartsWith($resolvedPackageRoot, [StringComparison]::OrdinalIgnoreCase)) {
    throw "Refusing to clean stage outside $resolvedPackageRoot"
}
if (Test-Path $stageDir) { Remove-Item -LiteralPath $stageDir -Recurse -Force }
New-Item -ItemType Directory -Path $stageDir -Force | Out-Null
& cmake --install $buildDir --prefix $stageDir
Assert-LastExitCode "Release staging install"

$stagedExe = Join-Path $stageDir "ATKPlayer.exe"
if (-not (Test-Path $stagedExe)) { throw "Staged executable is missing: $stagedExe" }
$buildCache = Get-Content -LiteralPath (Join-Path $buildDir "CMakeCache.txt") -Raw
if ($buildCache -notmatch '(?m)^ATK_VERSION_SUFFIX:STRING=(.*)\r?$' -or $Matches[1].TrimEnd("`r") -ne $VersionSuffix) {
    throw "Staged build suffix differs from the requested suffix; rebuild without -SkipBuild."
}
$exeMetadata = (Get-Item -LiteralPath $stagedExe).VersionInfo
if ($exeMetadata.ProductName -ne "ATK Player JP" -or
    $exeMetadata.ProductVersion -ne $productVersion -or
    $exeMetadata.FileVersion -ne "$productVersion.0" -or
    $exeMetadata.CompanyName -ne "stechdrive" -or
    $exeMetadata.OriginalFilename -ne "ATKPlayer.exe") {
    throw "Staged ATKPlayer.exe product, publisher or version metadata differs from the package."
}
Invoke-Signing $stagedExe

$required = @(
    "ATKPlayer.exe", "Qt6Core.dll", "Qt6Gui.dll", "Qt6Widgets.dll",
    "Qt6Multimedia.dll", "Qt6Network.dll", "plugins/platforms/qwindows.dll",
    "plugins/multimedia/windowsmediaplugin.dll", "licenses/ATK-Player-MIT.txt",
    "licenses/GPL-3.0.txt", "licenses/Qt-BSD-3-Clause.txt", "licenses/Lucide-ISC.txt",
    "licenses/Qt-LGPL-3.0.txt", "licenses/FFmpeg-LGPL-2.1.txt", "licenses/zlib.txt",
    "licenses/THIRD_PARTY_NOTICES.txt", "licenses/dependencies/GPL-3.0.txt",
    "licenses/dependencies/WiX-MS-RL.txt", "licenses/dependencies/Qt-qtbase-NOTICES.txt",
    "licenses/dependencies/Qt-qtmultimedia-NOTICES.txt", "licenses/dependencies/Qt-qtsvg-NOTICES.txt",
    "licenses/dependencies/FFmpeg-NOTICES.txt", "licenses/dependencies/SHA256SUMS.txt",
    "licenses/dependencies/sources/FFmpeg-9.1-patched-source.zip",
    "licenses/dependencies/sources/WiX-4.0.6-source.zip", "licenses/dependencies/sources/ATK-Player-source.zip",
    "licenses/dependencies/sources/qtbase-6.12.1-source.zip", "licenses/dependencies/SOURCE-EXCLUSIONS.json"
)
foreach ($relative in $required) {
    if (-not (Test-Path (Join-Path $stageDir $relative))) { throw "Staged file missing: $relative" }
}
$sourceLock = Get-Content -LiteralPath (Join-Path $scriptDir "dependency-sources.json") -Raw | ConvertFrom-Json
foreach ($qtDll in Get-ChildItem $stageDir -Filter "Qt6*.dll" -File) {
    # Qt's Windows resource uses four numeric fields (e.g. 6.12.1.0).
    $qtNumericVersion = "$($qtDll.VersionInfo.ProductMajorPart).$($qtDll.VersionInfo.ProductMinorPart).$($qtDll.VersionInfo.ProductBuildPart)"
    if ($qtDll.BaseName -notin @("Qt6Core", "Qt6Gui", "Qt6Widgets", "Qt6Network", "Qt6Multimedia", "Qt6Svg") -or
        $qtNumericVersion -ne $sourceLock.qt_version -or $qtDll.VersionInfo.ProductPrivatePart -ne 0) {
        throw "Qt deployment differs from the audited module/source version: $($qtDll.Name)"
    }
}
$ffmpegPatterns = @("avcodec-*.dll", "avformat-*.dll", "avutil-*.dll", "swresample-*.dll", "swscale-*.dll", "libz.dll")
foreach ($pattern in $ffmpegPatterns) {
    if (@(Get-ChildItem $stageDir -Filter $pattern -File).Count -ne 1) {
        throw "Expected exactly one staged FFmpeg runtime matching $pattern"
    }
}
$prohibited = Get-ChildItem $stageDir -Recurse -File | Where-Object {
    $_.Name -in @("ffmpeg.exe", "ffprobe.exe") -or
    $_.Extension -in @(".pdb", ".lib", ".obj", ".ilk") -or
    $_.Name -like "tst_*.exe" -or
    $_.Name -match '^(Qt6.*d|qwindowsd|.*plugind|q.*backendd|q.*styled|q(gif|ico|jpeg|svg)d|qsvgicond|qnetworklistmanagerd)\.dll$'
}
if ($prohibited) { throw "Prohibited staged files: $($prohibited.FullName -join ', ')" }

if (-not $SkipSmokeTest) {
    $oldPlatform = $env:QT_QPA_PLATFORM
    $oldPath = $env:PATH
    try {
        $env:QT_QPA_PLATFORM = "offscreen"
        $env:PATH = "$env:SystemRoot/System32;$env:SystemRoot"
        $process = Start-Process -FilePath $stagedExe -WorkingDirectory $stageDir -PassThru -WindowStyle Hidden
        Start-Sleep -Seconds 8
        $process.Refresh()
        if ($process.HasExited) { throw "Staged ATKPlayer.exe exited with code $($process.ExitCode)" }
        Stop-Process -Id $process.Id
        Wait-Process -Id $process.Id -ErrorAction SilentlyContinue
        Write-Host "Staged executable smoke test passed."
    } finally {
        $env:QT_QPA_PLATFORM = $oldPlatform
        $env:PATH = $oldPath
    }
}

New-Item -ItemType Directory -Path $packageRoot -Force | Out-Null
if (Test-Path $msiPath) { Remove-Item -LiteralPath $msiPath -Force }
$filesWxs = Join-Path $packageRoot "Files.wxs"
New-WixFilesFragment $stageDir $filesWxs
& $wix build -arch x64 `
    -ext $wixExtensions[0] -ext $wixExtensions[1] `
    -d "StageDir=$stageDir" -d "SourceDir=$repoRoot" `
    -d "ProductVersion=$productVersion" -d "DisplayVersion=$displayVersion" `
    -o $msiPath (Join-Path $scriptDir "Package.wxs") $filesWxs
Assert-LastExitCode "WiX MSI build"
Invoke-Signing $msiPath

& (Join-Path $scriptDir "verify-installer.ps1") -MsiPath $msiPath -StageDir $stageDir `
    -DisplayVersion $displayVersion -ProductVersion $productVersion
Assert-LastExitCode "MSI verification"

$hash = Get-Sha256 $msiPath
$checksumPath = "$msiPath.sha256"
Set-Content -LiteralPath $checksumPath -Encoding ascii -NoNewline `
    -Value "$hash  $([System.IO.Path]::GetFileName($msiPath))`n"
Write-Host "MSI: $msiPath"
Write-Host "SHA-256: $hash"
Write-Host "Checksum: $checksumPath"
