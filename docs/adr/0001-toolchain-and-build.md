# ADR 0001: M0 toolchain and build path

- Status: accepted for M0
- Date: 2026-12-03

## Context

The project requires C++23, Qt 6 Widgets, CMake, Ninja, vcpkg, and a Qt-free domain/geometry/engine boundary. At M0 start, the available folder was a documentation kit without Git metadata or application code. M0 creates the first reproducible core build and test path without claiming the GUI is built.

## Host evidence

- macOS 27.0.1, arm64; Xcode 26.6, macOS SDK 26.5.
- Apple Clang 21.0.0.21000101; a standalone `-std=c++23` `<expected>` probe compiled successfully.
- CMake 4.5.1, Ninja 1.13.2, and pkgconf 3.0.11 installed as user-owned Homebrew packages after the initial inspection found them missing.
- vcpkg checked out and bootstrapped from `259647f0608545963fa235c5829cfd4db3d28acf`; its executable reports `2026-11-30-43a535d19973ad34883828ded8ccac274e6905ed`.
- Manifest baseline resolves GoogleTest 1.18.0 (`BSD-3-Clause`). The test package is used only in build/test configurations.

## Decision

- Require standard C++23 (`CMAKE_CXX_STANDARD_REQUIRED=ON`, extensions off).
- Set the project minimum to CMake 3.28 as proposed by `docs/BUILD.md`; use Ninja single-configuration presets. The local build was exercised with CMake 4.5.1 and Ninja 1.13.2.
- Use manifest-mode vcpkg with the real upstream baseline above. Pin GoogleTest to 1.18.0 in `vcpkg.json`. Keep `VCPKG_ROOT` external to the source tree and environment-based in shared presets.
- Use `hw_domain` as the initial static library. It links only standard-library code and has no Qt or third-party link dependency.
- Select Qt 6.12.0 LTS from the official Qt SDK for later GUI work; do not obtain Qt from vcpkg or build it from source. Qt is not installed in M0 because no current target consumes it.
- Run baseline CI on Ubuntu 24.04 and macOS 15. Pin `actions/checkout` to the verified v7.0.1 commit `3d3c42e5aac5ba805825da76410c181273ba90b1`; pin vcpkg itself to the baseline commit. The workflow passed local linting and hosted CI on both runners ([run 47187938542](https://github.com/bocchisad/handwriting-studio/actions/runs/47187938542)); all configured builds and tests passed.

## Compatibility and licensing

Qt's current Qt 6.12 documentation lists Xcode 16/macOS 15 SDK or newer and macOS 14.4 or newer (including macOS 26) for macOS builds. This host's Xcode exceeds that floor, but macOS 27 is newer than the highest OS version named in that support table; local GUI compatibility is not claimed. Qt 6.12 requires CMake 3.25 or newer, so the project minimum 3.28 is sufficient.

Qt licensing offers commercial and open-source paths; open-source components may be under LGPLv3 or GPLv3, and Qt licensing documents identify the terms by component. The product owner must choose the distribution route and confirm the exact modules' obligations before packaging. This ADR does not assign the application license; its current selection is recorded in ADR 0002.

## Alternatives considered

- Install Qt during M0: rejected because no M0 target uses Qt and the roadmap explicitly permits a core-only build when Qt is unavailable.
- Build Qt from vcpkg: rejected because it would make the initial build substantially heavier without exercising a Qt integration target.
- Use an ad-hoc downloaded CMake or Ninja binary: rejected in favor of the existing user-owned Homebrew prefix and a documented minimum version.

## Consequences

The local developer can reproduce a Qt-free configure/build/test with CMake, Ninja, vcpkg, and the selected compiler. GUI integration and runtime behavior remain unverified until the official Qt SDK is installed and a GUI target exists. CMake 4.5.1 is the version tested locally; the CMake 3.28 minimum is not separately tested on this host.

## Sources

- Qt 6.12 supported macOS configurations: https://doc.qt.io/qt-6/macos.html
- Qt 6.12 CMake requirements: https://doc.qt.io/qt-6/qt6-buildsystem.html
- Qt licensing: https://doc.qt.io/qt-6/licensing.html
- vcpkg manifest mode: https://learn.microsoft.com/en-us/vcpkg/concepts/manifest-mode
