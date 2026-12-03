# Development status

## Current state

M0 — Foundation is complete for the Qt-free core path. The repository configures, builds, and tests a real C++23 library with pinned test dependencies. Hosted CI passed on Ubuntu 24.04 and macOS 15, including Ubuntu ASan/UBSan. The private remote is [bocchisad/handwriting-studio](https://github.com/bocchisad/handwriting-studio); initial commit: `399e510`. No M1 functionality has been started.

The available project root is `HandwritingStudio/Handwriting_Studio_Codex_Kit`; the requested `Handwriting_Studio` path is absent in this host view. This folder began as a documentation kit. It had no `.git` metadata when M0 work started; following the user's separate publishing request, a private GitHub repository was created and the project pushed. Existing examples were left unchanged.

## Milestones

| Milestone | Status | Evidence |
|---|---|---|
| M0 | Complete — core-only foundation | Clean dev configure/build/CTest, Release and ASan/UBSan presets pass; four real tests pass in each; dependency ADRs recorded; CI workflow passes `actionlint` and YAML parsing; hosted Ubuntu 24.04/macOS 15 CI passes. Qt GUI is not part of M0 and remains uninstalled/unverified. |
| M1 | Not started | Next milestone; no profile, SVG, Unicode, archive, or geometry implementation yet. |
| M2 | Not started | Depends on M1. |
| M3 | Not started | Depends on M2; requires official Qt SDK setup and native GUI verification. |
| M4 | Not started | Depends on M3. |
| M5 | Not started | Depends on M4. |
| M6 | Not started | Depends on M5. |
| M7 | Not started | Depends on M5. |
| M8 | Not started | Depends on M6 and M7. |
| M9 | Not started | Depends on M8. |

## Environment and dependency decisions

- Host: arm64 macOS 27.0.1, Xcode 26.6, SDK 26.5, Apple Clang 21.0.0.21000101.
- C++23 `<expected>` probe: passed.
- User-level Homebrew tools: CMake 4.5.1, Ninja 1.13.2, pkgconf 3.0.11, actionlint 1.7.12.
- vcpkg commit/baseline: `259647f0608545963fa235c5829cfd4db3d28acf`; executable version `2026-11-30-43a535d19973ad34883828ded8ccac274e6905ed`.
- M0 test dependency: GoogleTest 1.18.0, BSD-3-Clause. The manifest pins this exact version.
- Qt selection: Qt 6.12.0 LTS from the official SDK for future GUI targets. Qt was not installed because M0 has no Qt consumer. Qt documentation names macOS 26 as its highest listed OS version; this host runs macOS 27, so local GUI compatibility is unverified. Product distribution licensing remains an owner decision.
- Selected later-stage dependencies and license notes are in `docs/adr/0002-boundary-dependencies-and-licenses.md`; they are not linked in M0.

## Changes

- Added a Qt-free `hw_domain` static target and a C++23 `Result<T>` / structured `Error` contract based on `std::expected`.
- Added GoogleTest coverage for value and error transport, `void` results, and stable error-code names.
- Added CMake 3.28 minimum, Ninja `dev`/`release`/`sanitize` presets, vcpkg manifest/baseline, ignored build output, and format/lint configuration.
- Added Ubuntu 24.04 and macOS 15 GitHub Actions jobs; pinned `actions/checkout` and the vcpkg baseline.
- Added dependency/build ADRs and implementation design/plan documents.
- Updated `docs/BUILD.md` with chosen versions and reproducible commands.

## Verification evidence

| Command/check | Result |
|---|---|
| `xcrun clang++ -std=c++23 ... <expected> probe` | Passed. |
| `cmake --fresh --preset dev` with `VCPKG_ROOT` set | Passed from a fresh dev build directory; configured AppleClang 21.0.0 and Ninja. |
| `cmake --build --preset dev` | Passed. |
| `ctest --preset dev --output-on-failure` | 4/4 passed. |
| `cmake --preset release`, `cmake --build --preset release`, `ctest --preset release --output-on-failure` with `VCPKG_ROOT` set | Configure/build passed; 4/4 passed. |
| `cmake --preset sanitize`, `cmake --build --preset sanitize`, `ctest --preset sanitize --output-on-failure` with `VCPKG_ROOT` set | ASan/UBSan configure/build passed; 4/4 passed. |
| `cmake --list-presets` | `dev`, `release`, and `sanitize` recognized. |
| `python3 -m json.tool CMakePresets.json`; `python3 -m json.tool vcpkg.json` | Both parsed successfully; vcpkg manifest also resolved during all CMake configurations. |
| `actionlint .github/workflows/ci.yml` | Passed with actionlint 1.7.12. It caught an invalid job-level `runner.temp` expression during development; the workflow was corrected and lint passed. |
| Ruby Psych parse of `.github/workflows/ci.yml` | Passed. |
| `ninja -C out/build/dev -t query hw_domain`; `otool -L out/build/dev/hw_domain_tests` | `hw_domain` has no Qt dependency; executable links only libc++ and macOS system libraries. |
| [Hosted GitHub Actions run 47187938542](https://github.com/bocchisad/handwriting-studio/actions/runs/47187938542) | Passed on Ubuntu 24.04 and macOS 15. Ubuntu Debug, Release, and ASan/UBSan each passed 4/4 tests; macOS Debug and Release each passed 4/4 tests. |

## Problems and limits

- The first vcpkg configure failed because `pkg-config` was missing. Installing user-level `pkgconf` 3.0.11 resolved it; the clean configure then succeeded.
- The intended TDD red check failed to compile because `hw/domain/result.hpp` did not yet exist; after implementation, all four tests passed in Debug, Release, and ASan/UBSan.
- The initial hosted GitHub Actions run passed on Ubuntu 24.04 and macOS 15. Windows/MSVC, Linux distributions beyond Ubuntu 24.04, and GUI targets remain unverified.
- Independent final review found no Critical or Important issues; it identified a stale progress line in the plan, which was corrected to match this status.
- Qt and native Widgets behavior, Windows/MSVC, and the minimum CMake version 3.28 were not exercised. Local builds used macOS arm64 with CMake 4.5.1; hosted Linux CI used Ubuntu 24.04.
- `clang-format` and `clang-tidy` executables were not installed or run; their configuration files are present. Compiler warning flags produced no warnings in the observed builds.
- The Qt distribution license remains unresolved by design. Do not package the app until the owner decides and validates obligations.

## Next task

M1 is the next planned milestone: profile models/validation, finite geometry primitives, and constrained SVG import with resource limits and synthetic fixtures. M1 has not begun in this work.
