# Build and dependencies

## Toolchain selected for M0

| Tool | Project policy / pinned selection | Observed host |
|---|---|---|
| C++ compiler | C++23; Apple Clang on macOS, GCC/Clang on Linux, MSVC 2022 on Windows when verified | Apple Clang 21.0.0.21000101, arm64 |
| CMake | minimum 3.28; C++23 required, extensions disabled | 4.5.1 |
| Generator | Ninja single-configuration presets | 1.13.2 |
| vcpkg | manifest mode; baseline `259647f0608545963fa235c5829cfd4db3d28acf` | tool version `2026-11-30-43a535d19973ad34883828ded8ccac274e6905ed` |
| Host package helper | macOS vcpkg ports may require pkg-config metadata | pkgconf 3.0.11 |
| Qt SDK | Qt 6.12.0 LTS from the official Qt SDK when a Qt target is added | not installed or tested |

The host inspected for M0 is arm64 macOS 27.0.1 with Xcode 26.6 and macOS SDK 26.5. Apple Clang successfully compiled a C++23 `<expected>` probe. Qt 6.12 documents Xcode 16/macOS 15 SDK or newer and macOS 14.4 or newer, including macOS 26. The host Xcode exceeds the documented floor, but macOS 27 is newer than the OS version named in that support table; do not claim Qt GUI compatibility on this host until exercised. Qt 6.12 requires CMake 3.25 or newer, so the project minimum of 3.28 is sufficient.

The official Qt SDK is intentionally deferred until the first Qt-consuming target. Do not install Qt from both the official SDK and vcpkg in one build. When Qt is added, use `CMAKE_PREFIX_PATH` or `Qt6_DIR` from the official installation and the exact version above. The Qt licensing page lists commercial and open-source terms; LGPLv3/GPLv3 availability varies by component. The product owner must resolve distribution obligations before packaging.

## Dependencies by phase

| Dependency | Package/version and license | Use |
|---|---|---|
| GoogleTest | `gtest` 1.18.0, BSD-3-Clause | M0+ tests only |
| nlohmann/json | 3.12.0, port revision 2, MIT | M1 JSON parsing/serialization |
| utf8proc | 2.12.0, MIT plus upstream Unicode data license terms | M1 UTF-8 NFC and Unicode processing |
| pugixml | 1.16, MIT | M1 XML parsing for the constrained SVG adapter; not a sanitizer |
| libzip | 1.11.4, BSD-3-Clause | M1/M4 bounded ZIP I/O |
| Qt 6.12.0 LTS | official SDK; component-specific Qt terms | Widgets, Core, Gui, Svg, PrintSupport when GUI/export targets exist |

The M0 vcpkg manifest contains only the test dependency. All versions above were checked against the pinned vcpkg baseline; add each production library to the manifest only when its milestone consumes it. Before then, verify the selected vcpkg feature set, target names, license texts, and transitive obligations. Preserve notices and generate a third-party notice/SBOM before release. The application license is not set by this project plan.

For SVG, pugixml parses XML structure only. M1 must implement an allow-list, reject DTD/entity declarations and external resources, bound input and nesting, validate attributes and path data, reject unsupported features, and emit explicit diagnostics. Do not use Qt SVG rendering as editable path access or as a safety validator. For ZIP, stream entries under the cumulative limits in `docs/FORMATS.md`; reject traversal, absolute/drive/UNC paths, symlinks, duplicate names, and oversized expansion. Never extract untrusted entries to arbitrary paths.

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

Presets write to `out/build/<preset>`. `dev`, `release`, and `sanitize` use Ninja. Defaults are `HW_BUILD_GUI=OFF`, `HW_BUILD_TESTS=ON`, `HW_BUILD_BENCHMARKS=OFF`, and `HW_ENABLE_SCAN_IMPORT=OFF`. The sanitizer preset enables ASan/UBSan with Clang or GCC; it is run only on supported toolchains. The first `hw_domain` target is Qt-free and links no third-party library. Warnings include `/W4` on MSVC and `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion` on Clang/GCC; warnings are not globally promoted to errors.

## CI

`.github/workflows/ci.yml` runs on pushes, pull requests, and manual dispatch. It covers Ubuntu 24.04 and macOS 15, checks out using `actions/checkout` v7.0.1 pinned to commit `3d3c42e5aac5ba805825da76410c181273ba90b1`, bootstraps the pinned vcpkg baseline, and runs Debug and Release configure/build/CTest. The Ubuntu job also runs the sanitizer preset. The workflow passed `actionlint` 1.7.12, a local YAML parse, and its first hosted run on both runners ([run 47187938542](https://github.com/bocchisad/handwriting-studio/actions/runs/47187938542)); all configured builds and tests passed.

Formatting configurations are provided in `.clang-format` and `.clang-tidy`. The corresponding executables were not installed in the M0 host, so no clang-format or clang-tidy run is claimed.

## M0 verification record

The first vcpkg attempt failed because the host lacked `pkg-config`; installing user-level `pkgconf` 3.0.11 resolved the dependency. The fresh dev configure then built and installed GoogleTest 1.18.0. See root `STATUS.md` for the final configure/build/CTest commands and results for each preset, plus remaining platform and CI limitations.

## Later release work

Packaging, GUI offscreen/native smoke tests, Qt deployment tools, dependency notices/SBOM, signing, and release hashes belong to later milestones. A release must state untested platforms; do not claim a platform based only on shared source code.
