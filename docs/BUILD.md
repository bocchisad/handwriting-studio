# Build and dependencies

## Toolchain selected for M0

| Tool | Project policy / pinned selection | Observed host |
|---|---|---|
| C++ compiler | C++23; Apple Clang on macOS, GCC/Clang on Linux, MSVC 2022 on Windows when verified | Apple Clang 21.0.0.21000101, arm64 |
| CMake | minimum 3.28; C++23 required, extensions disabled | 4.5.1 |
| Generator | Ninja single-configuration presets | 1.13.2 |
| vcpkg | manifest mode; baseline `259647f0608545963fa235c5829cfd4db3d28acf` | tool version `2026-11-30-43a535d19973ad34883828ded8ccac274e6905ed` |
| Host package helper | macOS vcpkg ports may require pkg-config metadata | pkgconf 3.0.11 |
| Qt SDK | Qt 6.12.0 LTS from the official Qt SDK for GUI targets | M3: installed under `$HOME/.cache/handwriting-studio/qt/6.12.0/macos`, universal x86_64/arm64 |

The host inspected for M0 is arm64 macOS 27.0.1 with Xcode 26.6 and macOS SDK 26.5. Apple Clang successfully compiled a C++23 `<expected>` probe. Qt 6.12 documents Xcode 16/macOS 15 SDK or newer and macOS 14.4 or newer, including macOS 26; it also describes Apple's forward-compatibility expectation for later macOS versions. The current application registers a Cocoa window on macOS 27, but its rendered contents and interaction were not accessible for inspection, so end-to-end compatibility on this host is not established. Qt 6.12 requires CMake 3.25 or newer, so the project minimum of 3.28 is sufficient. See [Qt for macOS](https://doc.qt.io/qt-6/macos.html).

Qt 6.12.0 was retrieved in M3 from the official Qt online repository using `aqtinstall` 3.3.0 in a Python 3.14 virtual environment. The package metadata selected the `clang_64` universal macOS archive; default SHA-256 verification remained enabled. The Qt repository redirected the archive request to `ftp.fau.de`. Installed `qmake` reports 6.12.0, `lipo` reports x86_64 and arm64, and CMake found exact Qt 6.12.0 Core/Gui/Widgets/Test packages. Keep this SDK isolated from vcpkg and system paths. The project selects Qt's LGPL-3.0-only route for its dynamically linked QtCore, QtGui, QtWidgets, QtDBus, and bundled QtBase plug-ins; rationale and package obligations are recorded in [ADR 0012](adr/0012-qt-lgpl-source-complete-package.md).

## Dependencies by phase

| Dependency | Package/version and license | Use |
|---|---|---|
| GoogleTest | `gtest` 1.18.0, BSD-3-Clause | M0+ tests only |
| nlohmann/json | 3.12.0, port revision 2, MIT | M1 JSON parsing/serialization |
| utf8proc | 2.12.0, MIT plus upstream Unicode data license terms | M1/M2 UTF-8, NFC, grapheme mapping, and Unicode properties through `hw_unicode` |
| pugixml | 1.16, MIT | M1 XML parsing for the constrained SVG adapter; not a sanitizer |
| libzip | 1.11.4, BSD-3-Clause | M1/M4 bounded ZIP I/O |
| OpenSSL | `openssl` 3.5.10, Apache-2.0 | M1 SHA-256 profile and entry integrity (`OpenSSL::Crypto`) |
| OpenCV | `opencv4` 4.14.0, Apache-2.0 upstream | Optional M7 scan import only; `calib3d` (required by `objdetect`), `jpeg`, `png`, `tiff`, and `quirc` features, no Qt dependency |
| Qt 6.12.0 LTS | LGPL-3.0-only selected route for dynamically linked runtime modules; exact SDK SBOM copied into package notices | Core, Gui, Widgets, and DBus runtime frameworks; Cocoa, offscreen, macOS style, GIF, ICO, and JPEG plug-ins; Test for Qt tests. Svg and PrintSupport are not required. |

The vcpkg manifest pins the M0 test dependency and production dependencies at the selected baseline. OpenCV is an opt-in `scan-import` feature and an exact 4.14.0 override; ordinary core builds do not install or discover it. Upstream OpenCV 4.5.0 and newer use Apache-2.0; the SBOM/package inventory includes its license notice. Installed package metadata reports GoogleTest BSD-3-Clause, nlohmann/json MIT, utf8proc MIT, pugixml MIT, libzip BSD-3-Clause, OpenSSL Apache-2.0, and zlib Zlib. `hw_unicode` privately links `utf8proc::utf8proc`; `hw_io` privately links Unicode, `pugixml::pugixml`, `nlohmann_json::nlohmann_json`, `libzip::zip`, and `OpenSSL::Crypto`; the core-only `hw_application` links engine/I/O and owns the strict shared `hwscene` and `.hwproject` JSON handling. `hw_cli` calls that codec and no longer keeps a second scene encoder. `libzip` default features are disabled, retaining zlib without optional bzip2/AES features. Preserve notices and generate a third-party notice/SBOM before release. Handwriting Studio source is licensed `GPL-3.0-or-later`; the Qt 6.12 LGPL route and corresponding-source package are documented in ADR 0012 and `RELEASING.md`.

M3 GUI discovery uses `find_package(Qt6 6.12.0 EXACT COMPONENTS Core Gui Widgets)` and the `Test` component for GUI tests. PDF output uses `QPdfWriter` from QtGui. SVG is emitted by a constrained project serializer over validated paths, so the separate QtSvg add-on is not required. Qt is not a vcpkg dependency.

M8's `hw_cli_export_qt` target is added only under `HW_BUILD_GUI=ON` and links the existing `hw_render_qt` page pipeline. In that build, `hwcli export` creates a headless `QGuiApplication` and defaults to Qt's `offscreen` platform only when `QT_QPA_PLATFORM` is unset. Core-only `hwcli` remains free of Qt headers and libraries and still supports `validate-profile` and `generate`; its `export` verb reports that a GUI-enabled build is required.

For SVG, pugixml parses XML structure only. The M1 adapter applies an allow-list, rejects DTD/entity declarations and external resources, bounds input and nesting, validates attributes and path data, rejects unsupported features, and emits explicit diagnostics. Do not use Qt SVG rendering as editable path access or as a safety validator. For ZIP, stream entries under the cumulative limits in `docs/FORMATS.md`; reject traversal, absolute/drive/UNC paths, symlinks, duplicate names, and oversized expansion. Never extract untrusted entries to arbitrary paths.

## Local setup

The local M0 tools were installed in the current user's Homebrew prefix; no `sudo` was used. On macOS, install CMake/Ninja and `pkgconf` with Homebrew. On Linux use the distribution CMake (at least 3.28), Ninja, pkg-config, and a C++23 compiler. On Windows use Visual Studio 2022 C++ tools and Ninja; Windows is not yet part of the M0 CI matrix.

Bootstrap vcpkg from the exact baseline commit into a user-owned location, then export `VCPKG_ROOT` for the build:

```sh
export VCPKG_ROOT="$HOME/.cache/handwriting-studio/vcpkg"
if [ ! -d "$VCPKG_ROOT/.git" ]; then
  mkdir -p "$VCPKG_ROOT"
  git -C "$VCPKG_ROOT" init
fi
if ! git -C "$VCPKG_ROOT" remote get-url origin >/dev/null 2>&1; then
  git -C "$VCPKG_ROOT" remote add origin https://github.com/microsoft/vcpkg.git
fi
git -C "$VCPKG_ROOT" fetch --depth=1 origin 259647f0608545963fa235c5829cfd4db3d28acf
git -C "$VCPKG_ROOT" checkout --detach FETCH_HEAD
test "$(git -C "$VCPKG_ROOT" rev-parse HEAD)" = 259647f0608545963fa235c5829cfd4db3d28acf
"$VCPKG_ROOT/bootstrap-vcpkg.sh" -disableMetrics
```

The manifest configures vcpkg automatically through the CMake presets. Shared preset files use only `VCPKG_ROOT` from the environment; they contain no developer-specific absolute path. Dependency downloads are build-time setup, not application runtime network access.

## CMake and CTest workflow

```sh
cmake --list-presets
cmake --preset dev
cmake --build --preset dev
ctest --preset dev --output-on-failure

cmake --preset release
cmake --build --preset release
ctest --preset release --output-on-failure

cmake --preset sanitize
cmake --build --preset sanitize
ctest --preset sanitize --output-on-failure
```

Presets write to `out/build/<preset>`. `dev`, `release`, and `sanitize` use Ninja. Defaults are `HW_BUILD_GUI=OFF`, `HW_BUILD_TESTS=ON`, `HW_BUILD_BENCHMARKS=OFF`, and `HW_ENABLE_SCAN_IMPORT=OFF`. The sanitizer preset enables ASan/UBSan with Clang or GCC; it is run only on supported toolchains. Domain, geometry, profile, Unicode, and engine targets are Qt-free. `hw_engine` depends on typed profile/geometry/Unicode APIs and does not link `hw_io`. Warnings include `/W4` on MSVC and `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion` on Clang/GCC; warnings are not globally promoted to errors.

GUI presets require `HW_QT_ROOT` to point at the exact Qt prefix. On the M3 macOS host:

```sh
export HW_QT_ROOT="$HOME/.cache/handwriting-studio/qt/6.12.0/macos"
cmake --fresh --preset gui-dev
cmake --build --preset gui-dev
ctest --preset gui-dev --output-on-failure
out/build/gui-dev/handwriting-studio
```

The GUI CTest preset sets `QT_QPA_PLATFORM=offscreen`; launch the desktop executable without that override to use Cocoa. `gui-release` is the corresponding Release configuration. Qt 6.12 documents macOS 14.4 or newer (including macOS 26) and Apple's forward-compatibility expectation. The app creates a Cocoa window on this macOS 27 host, but local build/offscreen/window registration alone do not establish end-to-end app compatibility.

Scan-enabled presets (`scan-dev`, `scan-release`, `scan-gui-dev`, and `scan-gui-release`) set `HW_ENABLE_SCAN_IMPORT=ON` and the CMake cache variable `VCPKG_MANIFEST_FEATURES=scan-import` before `project()` so vcpkg selects the optional feature. Core-only scan presets need no Qt SDK; scan GUI presets also require `HW_QT_ROOT`. They resolve OpenCV 4.14.0 from the pinned baseline and build it without the optional default features. Keep `HW_ENABLE_SCAN_IMPORT=OFF` for dependency-free core builds.

For template PDF generation and scan review, use a scan GUI preset:

```sh
export HW_QT_ROOT="$HOME/.cache/handwriting-studio/qt/6.12.0/macos"
cmake --fresh --preset scan-gui-dev
cmake --build --preset scan-gui-dev --parallel 4
ctest --preset scan-gui-dev --output-on-failure
out/build/scan-gui-dev/handwriting-studio
```

The scan-enabled GUI adds the `Tools` actions for creating a PDF/`.hwtemplate` pair and importing PNG/JPEG/single-page TIFF scans. File reads and registration run on one cancellable worker; the review screen and profile save remain on the GUI thread. The OpenCV dependency stays out of the normal core/GUI presets.

## CI

`.github/workflows/ci.yml` runs on pushes, pull requests, and manual dispatch. Its core matrix covers Ubuntu 24.04, macOS 15, and Windows 2025 with Debug and Release configure/build/CTest. Linux and macOS install or check `pkg-config`; the Windows job bootstraps the same pinned vcpkg baseline and configures MSVC through Visual Studio's `VsDevCmd.bat`, using Ninja without requiring `pkg-config`. Ubuntu also runs ASan/UBSan and the scan-enabled core preset. `actions/checkout` v7.0.1 is pinned to commit `3d3c42e5aac5ba805825da76410c181273ba90b1`. The historical hosted run ([run 47187938542](https://github.com/bocchisad/handwriting-studio/actions/runs/47187938542)) predates this M9 matrix; current Windows/macOS/Linux workflow changes have not been run by hosted CI because this work remains local and unpushed.

Formatting configurations are provided in `.clang-format` and `.clang-tidy`. The corresponding executables were not installed in the M0 host, so no clang-format or clang-tidy run is claimed.

## M0 verification record

The first M0 vcpkg attempt failed because the host lacked `pkg-config`; installing user-level `pkgconf` 3.0.11 resolved the dependency. The dev configure then built and installed the pinned GoogleTest 1.18.0 and M1 libraries. See root `STATUS.md` for the final configure/build/CTest commands and results for each preset, plus remaining platform and CI limitations.

M1 CLI validation can be run directly after a dev build:

```sh
out/build/dev/hwcli validate-profile examples/profile
out/build/dev/hwcli validate-profile examples/synthetic.hwprofile
```

The command is read-only; it returns 0 for a valid profile, 1 for invalid input, and 2 for command syntax errors.

M2 generation emits versioned scene JSON to stdout from the synthetic phrase profile:

```sh
out/build/dev/hwcli generate examples/synthetic-generation-profile --text "hello, world!" --seed 42
```

The unsigned decimal seed is required. Scene JSON includes page-space paths in millimeters, original UTF-8 source ranges, structured diagnostics, profile identity/hash, export eligibility, and a digital-artwork disclosure. Generation does not modify profile sources. The opt-in `HW_BUILD_BENCHMARKS=ON` target measures a synthetic 2,000-glyph workload; its local Release baseline is recorded in `docs/benchmarks/M2-engine-baseline.md`.

## M9 dependency inventory

`tools/generate_release_metadata.py` uses only the Python standard library. It reads the selected triplet's sibling `vcpkg/status` and each installed package's `share/<port>/vcpkg.spdx.json`, and writes SPDX 2.3 JSON plus a Markdown notice file. It fails when an installed status record has no matching SPDX fragment or the fragment's package name/version does not match. License fields are copied from vcpkg metadata; `NOASSERTION` remains unresolved. Handwriting Studio is declared `GPL-3.0-or-later` with copyright `2026 bocchisad`; Qt's selected LGPL-3.0-only conclusion is validated against the SDK's SPDX 2.3 SBOM, which is retained alongside the combined inventory. This package-tree inventory is not a linker-derived runtime dependency list.

Generate into a fresh output directory from the install tree you intend to package:

```sh
export VCPKG_ROOT="$HOME/.cache/handwriting-studio/vcpkg"
export HW_QT_ROOT="$HOME/.cache/handwriting-studio/qt/6.12.0/macos"
cmake --fresh --preset macos-package
cmake --build --preset macos-package --parallel 4
SOURCE_DATE_EPOCH=1796385600 cmake --install out/build/macos-package \
  --prefix out/packages/macos-arm64/stage
cpack --config out/build/macos-package/CPackConfig.cmake \
  -G DragNDrop -B out/packages/macos-arm64
python3 tools/generate_release_metadata.py \
  --installed-root out/build/macos-package/vcpkg_installed/arm64-osx-macos14 \
  --qt-version 6.12.0 \
  --qt-sbom "$HW_QT_ROOT/sbom/qtbase-6.12.0.spdx.json" \
  --output-dir out/packages/macos-arm64/metadata
```

The package preset uses an arm64 triplet pinned to macOS 14.4, matching the app's deployment target. Qt's macOS deployment helper stages the app's Qt runtime; the install step also adds Qt's `offscreen` platform plugin because Qt 6.12 does not honor `INCLUDE_PLUGINS` on macOS. Qt's helper rewrites signed Qt binaries, so the package install rule restores the exact vendor-signed SDK frameworks/plugins and the app executable linked with its bundle-relative `@executable_path/../Frameworks` runpath. Inspect all Qt dependencies with `otool` and run the app from a fresh temporary home before relying on the bundle. Set `SOURCE_DATE_EPOCH` to a nonnegative Unix timestamp to make the document creation time reproducible. Without it, the generator records the UTC invocation time. The SPDX namespace and package identifiers are content-derived; both output files sort package data deterministically. Upstream `share/<port>/copyright` files are copied into the output `licenses/` directory. Run `python3 tests/tools/test_generate_release_metadata.py` for the standard-library unit suite. The repository does not currently include a full SPDX JSON schema validator, so the generator and tests check required SPDX 2.3 fields, identifiers, and relationship references instead of claiming full external schema validation.

The checked-in [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) is regenerated from the installed `arm64-osx-macos14` tree and the selected Qt SDK's SPDX SBOM. A local validation DMG contains the app's `LICENSE`, selected LGPL text, combined `sbom.spdx.json`, Qt vendor SBOM, notices, and copied vcpkg copyright files. It omits the corresponding source and complete Qt third-party license-text set, and is explicitly not for distribution.

## M9 local macOS package

The `macos-package` preset builds a Release arm64 `.app` for macOS 14.4 or newer, deploys the Qt 6.12 runtime and offscreen platform plugin, installs synthetic example profiles under `Contents/Resources/profiles`, and generates SPDX/notices into the staging root. The normal developer executable continues to find profiles adjacent to itself. Build and stage the package as follows:

```sh
export VCPKG_ROOT="$HOME/.cache/handwriting-studio/vcpkg"
export HW_QT_ROOT="$HOME/.cache/handwriting-studio/qt/6.12.0/macos"
cmake --fresh --preset macos-package
cmake --build --preset macos-package --parallel 4
cmake -E rm -rf out/packages/macos-arm64/stage
SOURCE_DATE_EPOCH=1796385600 cmake --install out/build/macos-package \
  --prefix out/packages/macos-arm64/stage
cpack --config out/build/macos-package/CPackConfig.cmake \
  -G DragNDrop -B out/packages/macos-arm64
hdiutil verify out/packages/macos-arm64/HandwritingStudio-0.1.0-macOS-arm64.dmg
```

The package restore script preserves the app executable's `@executable_path/../Frameworks` runpath and restores the exact Qt SDK frameworks/plugins after `macdeployqt`; it does not add a Developer ID signature or notarization. Xcode's linker does place an ad-hoc signature on the executable. The outer bundle has no resource seal, so `codesign --verify --deep --strict` reports `code has no resources but signature indicates they must be present`; all 10 nested Qt framework/plugin signatures verify separately. The `otool -L` audit covered all 15 bundled Mach-O files and found no source-tree or Qt SDK dependency paths. The local arm64 app was started through LaunchServices from a copied bundle outside the checkout with a temporary home, and both packaged profiles passed `hwcli validate-profile`. The app stayed in its event loop; the available desktop accessibility control timed out before it could confirm a clean quit or inspect the isolated home. Do not describe that shutdown check as passed. The package and DMG are local validation artifacts only and are not approved for distribution.

## Source-complete macOS package

The `macos-distribution` preset additionally requires `HW_QT_SOURCE_ARCHIVE` to point to the official QtBase 6.12.0 source archive with SHA-256 `a951bd163c7b80fc6b8c88d7668fb56abf91c152373e13c10666763238131307`. It fails if the Git tree is dirty or if the source archive does not match the pinned name and digest. On install, it stages a `git archive` of the exact app commit, the verified Qt source archive, the complete Qt `LICENSES/` directory, the Qt SDK SBOM, `SHA256SUMS`, and [`RELINKING.md`](RELINKING.md) in the DMG. The selected LGPL text, third-party notices, and SBOM are also placed inside the app's Resources for access from the About dialog. The package remains unsigned and is not ready for distribution until Developer ID signing and notarization are completed. See [`RELEASING.md`](RELEASING.md) for the command sequence.

## M9 Release performance profile

After building `release` and `gui-release`, run five independent engine processes and five 100-page PDF exports with a fresh artifact directory:

```sh
export VCPKG_ROOT="$HOME/.cache/handwriting-studio/vcpkg"
python3 tools/run_release_bench.py \
  --engine-bench out/build/release/hw_engine_bench \
  --cli out/build/gui-release/hwcli \
  --profile examples/synthetic-generation-profile \
  --installed-root out/build/gui-release/vcpkg_installed/arm64-osx \
  --qt-version 6.12.0 \
  --output-dir out/benchmarks/m9 \
  --report docs/benchmarks/M9-release-profile.md
```

The helper creates a unique subdirectory under `out/benchmarks/m9`, records per-process wall time and PDF byte size, checks each PDF's page count/A4 MediaBoxes/progress, and records compiler, flags, CMake, Ninja, vcpkg, Qt, installed dependency versions, OS, CPU, and RAM. On macOS it measures peak RSS using `/usr/bin/time -l`; otherwise it uses GNU `time -v` when available or records RSS as unavailable. Run `python3 tests/tools/test_run_release_bench.py` to check report parsing and rejection of incomplete measurements. Performance targets in [`QA.md`](QA.md) remain hypotheses, not acceptance thresholds.

## Later release work

Signing, notarization, and release publication remain outside the local M9 package smoke. The M3 offscreen suite is separate from native GUI interaction, which has not been fully verified in the current environment. A release must state untested platforms; do not claim a platform based only on shared source code.
