#requires -Version 7.2
# The Qt 6.12 MSVC repository uses a new package layout. Fetch the verified
# developer kit without installing system packages or changing the global PATH.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string]$Destination,
    [string]$CacheDirectory = "$PSScriptRoot/../../build/qt-archives",
    [string]$SevenZip = '7z.exe'
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$version = '6.12.1'
$base = 'https://download.qt.io/online/qtsdkrepository/windows_x86/desktop/qt6_6121/qt6_6121_msvc2022_64'
$revision = '6.12.1-0-202611180427'
$suffix = '-Windows-Windows_11_24H2-MSVC2022-Windows-Windows_11_24H2-X86_64.7z'
$modules = [ordered]@{
    qtbase         = '7e96dac9569f350c4e328be9f4a53ed18175ebfeec3e997cdd16832582ceb71e'
    qtdeclarative  = '00e0c3b59893fdb19379a50d695a795ba0264c5038c99b6f291f5b42752ebbe1'
    qtsvg          = 'a45551f4e5876ad1b2cd8d969967f78f5040f3c31cf9991892a3da130b8ee739'
    qttools        = '38870d9905d612d6801d2b2e0d2a1e48dc84a641f0674ee7106df3a80f820215'
    qttranslations = '716a4c98a0a9db9f1ef043be44eac7a711e165f19e7b882625ba311617298a3e'
    qtmultimedia   = 'f70caa38a0d3eb7203e361965eb52dba287710f653c18bb71e7f767cf9705b05'
}
if (Test-Path -LiteralPath $Destination) { throw "Choose a new Qt destination: $Destination" }
$tool = (Get-Command $SevenZip -CommandType Application).Source
$cache = (New-Item -Path "$CacheDirectory/$version" -ItemType Directory -Force).FullName
foreach ($name in $modules.Keys) {
    $package = if ($name -eq 'qtmultimedia') { 'qt.qt6.6121.addons.qtmultimedia.win64_msvc2022_64' }
               else { 'qt.qt6.6121.win64_msvc2022_64' }
    $archive = "$cache/$name.7z"
    if (!(Test-Path -LiteralPath $archive)) {
        $uri = "$base/$package/$revision$name$suffix"
        Write-Host "Downloading Qt $version $name"
        Invoke-WebRequest -Uri $uri -OutFile $archive -MaximumRetryCount 2
    }
    if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $modules[$name]) {
        throw "Qt archive checksum mismatch: $archive"
    }
}
$kit = (New-Item -ItemType Directory -Path $Destination).FullName
foreach ($name in $modules.Keys) {
    & $tool x -y -bso0 -bsp0 "-o$kit" "$cache/$name.7z"
    if ($LASTEXITCODE) { throw "Could not extract $name" }
}
Set-Content -LiteralPath "$kit/bin/qt.conf" -Encoding ascii -Value @('[Paths]', 'Prefix=..')
foreach ($file in 'Qt6Core.dll','Qt6Multimedia.dll','windeployqt.exe','lrelease.exe','qmake.exe') {
    $sig = Get-AuthenticodeSignature -LiteralPath "$kit/bin/$file"
    if ($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Subject -notlike 'CN=The Qt Company Oy,*') {
        throw "Check Qt signatures for $file"
    }
}
if ((& "$kit/bin/qmake.exe" -query QT_VERSION) -ne $version) { throw 'Unexpected Qt version' }
Write-Host "Qt $version ready at $kit"
