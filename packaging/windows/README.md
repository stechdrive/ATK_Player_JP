# ATK Player JP Windows packaging

## JP portable folder and ZIP

See the [JP build and verification notes](../../docs/JP_DISTRIBUTION.md) for the complete procedure.
Use `prepare-qt.ps1` for the pinned MSVC kit and `prepare-dependency-materials.py --runtime-only`
for matching notices and sources. Run `make-portable.ps1` against a Release build configured
with `ATK_DEPENDENCY_MATERIALS_DIR`. It creates a new folder, a ZIP with that folder at the
top level and a SHA-256 file. It requires no WiX installation. Start the player from
`ATKPlayer.exe` at the root. Keep `portable.flag`, `qt.conf`, the runtime DLLs and
subdirectories together. The player stores the portable profile in `data`.
The player embeds [the Japanese user guide](../../docs/USER_GUIDE_JA.html) for offline access
from Help or F1. The package includes the same file as `操作マニュアル.html` for browser viewing.

## Optional installer template

The installer template has a separate JP identity. It still needs installation,
upgrade and uninstall tests before use. Upstream acceptance only covers the original
edition. The original GitHub release templates and workflows are for upstream.

The JP template uses WiX Toolset **4.0.6** for a per-machine Windows x64 MSI.
Keep the JP UpgradeCode `{0F569A11-CC3F-4DC3-9AC8-6030EA39B026}` for future JP updates.
The installer uses a distinct folder, shortcut and program ID. Player preferences
and project format remain shared.

## Requirements and build

- Windows 11 x64 and Visual Studio 2022 C++ tools
- CMake, Ninja, Qt 6.12.1 with `qtmultimedia`
- The vcpkg baseline pinned by `vcpkg.json`
- `QT_ROOT`, `VCPKG_ROOT`, and optionally `ATK_VCPKG_INSTALLED_DIR`
- Internet access on the first packaging run for pinned dependency source archives and, if absent, WiX

From an x64 MSVC developer environment:

```powershell
.\packaging\windows\build-installer.ps1
```

The script pins WiX 4.0.6. If WiX is absent it bootstraps .NET SDK 8.0.419 and
WiX into ignored `build/package/windows/tools`, without changing global tools.
It configures `build/windows-package` with `ATK_VERSION_SUFFIX=rc1`, builds,
tests, prepares dependency notices/corresponding source, installs to `build/package/windows/stage`, smoke-tests with a clean PATH,
builds/verifies the MSI, and writes SHA-256.

RC output is
`build/package/windows/ATK-Player-0.6.1-rc1-Windows-x64.msi`. After acceptance,
the same script supports `-VersionSuffix ""` for final 0.6.1, producing
`ATK-Player-0.6.1-Windows-x64.msi`.

## Installed product

- Per-machine/UAC install at `C:\Program Files\ATK Player JP`
- WixUI_Minimal setup wizard (WixToolset.UI.wixext and WixToolset.Util.wixext,
  pinned to the WiX version and fetched into the user's WiX extension cache on
  first use). The MIT licence page uses `assets/License.rtf`. The Finish page
  shows edition credits and a "Launch ATK Player JP" checkbox that starts the
  app unelevated through `WixShellExec`. The original welcome bitmap with the
  upstream support address is unused. Silent installs (`/qn`) show no UI and
  launch nothing.
- Start Menu `ATK Player JP\ATK Player JP`
- `.atkproj` offers `ATKPlayer.JP.Project` in Open With and leaves the default handler alone
- JP publisher metadata uses `stechdrive`
- MSI and EXE ProductVersion `0.6.1`; RC identity remains in artifact name,
  application display version and Installed Apps comments
- Permanent UpgradeCode shown above; major upgrades remove older products,
  same-version upgrades support RC→final, and numeric downgrades are blocked
- Uninstall removes installer-owned files/registry/shortcut, never user projects,
  media, exports or preferences

Bare `.atkproj` paths were already supported, so association command handling
needs no parallel startup implementation.

## Runtime, licensing, signing

`cmake --install` creates the stage. Qt's generated deploy script selects Qt
DLLs/plugins. CMake installs only avcodec, avformat, avutil, swresample and
swscale FFmpeg runtime DLLs, plus the zlib runtime (`libz.dll`) they import. ffmpeg.exe, ffprobe.exe, tests, symbols and SDK
files are prohibited.

The Microsoft Visual C++ 2015-2022 x64 Redistributable is a separately supported
prerequisite; the MSI does not copy arbitrary Visual Studio files.

Installed `licenses` contains ATK Player MIT, Qt LGPL v3, the pinned FFmpeg
license text and summary. `licenses/dependencies` also contains GPL v3,
Qt/FFmpeg/WiX component notices, WiX MS-RL, source/build records and matching
source archives. These materials are installed inside the MSI and travel in
any portable ZIP made from the same stage; the package is therefore larger.
See [SOURCE_MATERIALS.md](SOURCE_MATERIALS.md) for versions, source-only fixture
exclusions and rebuild/relink instructions. Developer builds do not download
these archives or change runtime compilation/linkage.

RC1 is unsigned unless a trusted certificate is supplied. SmartScreen may warn;
verify SHA-256. The build script accepts `-CertificateThumbprint`, `-PfxPath`
plus `-PfxPassword`, or Azure Trusted Signing via `-TrustedSigningDlib` plus
`-TrustedSigningMetadata`, signing EXE and MSI with SHA-256/RFC3161
timestamping. Never commit certificate material. See
[CODE_SIGNING.md](CODE_SIGNING.md) for how to obtain a certificate and remove
the SmartScreen warning.

## Verification, CI, uninstall and upgrades

`verify-installer.ps1` inspects MSI metadata and validates x64 identity,
UpgradeCode, shortcut, association, runtime/license contents, and prohibited
file absence. `.github/workflows/windows-release.yml` supports manual and `v*`
tag builds and uploads MSI/checksum artifacts. A final `vX.Y.Z` tag also runs
`make-release-zip.ps1` on the tested MSI and publishes the GitHub release with
the ZIP and the text from `github-release-<version>.md`. A manual run on `main`
with an empty version suffix and **publish** ticked does the same and creates the
`vX.Y.Z` tag (the version in `CMakeLists.txt`) on the tested commit; it stops if
that tag already exists. rc tags and other manual runs never publish.

Install interactively with `Start-Process "<absolute-msi-path>"`. Uninstall
through Windows Installed Apps or `msiexec.exe /x "{PRODUCT-CODE}"`; verify
installer-created files are gone and user data remains, then reinstall RC1.
Test JP upgrades over earlier JP builds. Confirm that installing and removing JP
leaves any upstream installation and the existing default file association intact.
