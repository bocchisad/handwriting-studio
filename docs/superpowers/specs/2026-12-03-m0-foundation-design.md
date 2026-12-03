# M0 Foundation Design

## Intent

Create a reproducible C++23 build and test foundation for Handwriting Studio so later profile, geometry, generation, storage, and Qt Widgets work can grow behind the architectural boundaries already specified. This directory currently contains the development kit and examples, not application source code; M0 should add the first real, small core module without pretending later features exist.

## Goals

- Build a Qt-free `hw_domain` library with C++23 and explicit structured errors using `std::expected`.
- Add CMake and Ninja presets, a vcpkg manifest pinned to a real registry baseline, and automated CTest coverage.
- Add CI for the host and a supported Linux runner, while making clear that CI configuration itself has not yet run remotely.
- Record tested tool versions, selected dependency sources and licenses, and unresolved distribution licensing decisions.
- Preserve all existing documentation and synthetic examples.

## Non-goals

- No profile loader, geometry engine, SVG implementation, Unicode normalization, archive reader, generator, document model, renderer, Qt widgets, or CLI. These belong to later roadmap milestones.
- No mandatory runtime network, Python, database, GPU, or third-party plugin system.
- No commit, push, package publication, or production license decision.

## Constraints

- Follow `AGENTS.md`, `ARCHITECTURE.md`, `ROADMAP.md`, `docs/BUILD.md`, `docs/QA.md`, and `PLANS.md`.
- `hw_domain` must not depend on Qt or GUI types.
- C++23, CMake 3.28 minimum, Ninja, manifest-mode vcpkg, reproducible dependency versions, RAII, and explicit error returns.
- The M0 gate permits a core-only configuration when Qt is unavailable, but GUI readiness must be reported as blocked until the selected Qt kit is installed and verified.
- Do not claim a CI run without an actual remote run. Do not install privileged system software.
- The requested workspace path is absent in this host view. The available project documentation is at `HandwritingStudio/Handwriting_Studio_Codex_Kit`; that directory has no `.git` metadata, so a Git worktree cannot be created without changing the user's repository setup.

## Approaches

1. **Core-first with Qt deferred to its first consumer (selected).** Build and test the independent core now, pin Qt 6.12 LTS as the selected desktop SDK in the build/dependency ADR, and use the official Qt installer when a Qt target exists. This follows the M0 core-only allowance and avoids adding an unused GUI dependency to the first build.
2. **Install the full Qt SDK during M0.** This would exercise Qt discovery now, but there is no Qt-consuming target in M0 and it would add a large unneeded install before M3.
3. **Build Qt from the vcpkg manifest.** This consolidates acquisition but would compile a large GUI framework from source on this host, slow the foundation build, and mix Qt's SDK distribution with ordinary libraries without a current target that benefits from it.

Approach 1 is selected because it gives a real testable M0 while keeping Qt as the required future UI framework and avoiding false claims of GUI validation.

## Proposed foundation

- `hw_domain` is the first static/internal library. It exposes a small `ErrorCode`, `Error`, and `Result<T>` contract based on `std::expected`; it has no Qt or third-party link dependencies.
- GoogleTest is the M0 test framework. Tests exercise successful and failed value transport and stable error-code naming.
- CMake presets cover `dev`, `release`, and a host-supported sanitizer configuration. `HW_BUILD_GUI=OFF`, `HW_BUILD_TESTS=ON`, `HW_BUILD_BENCHMARKS=OFF`, and `HW_ENABLE_SCAN_IMPORT=OFF` remain explicit defaults.
- vcpkg pins the test dependency and records a real `builtin-baseline`; future parser, Unicode, JSON, and ZIP libraries are chosen and documented in ADRs but only added to the manifest when their milestone consumes them.
- CI configures, builds, and runs CTest on Ubuntu and macOS. If the workflow cannot be run from this non-Git directory, validate its syntax locally and report remote execution as unverified.
- Qt selection: Qt 6.12.0 LTS from the official Qt SDK, using Core, Gui, Widgets, Svg, and PrintSupport when the GUI milestone adds targets. The application's distribution license remains a product-owner decision; do not assert LGPL compliance or select a production license here.

## Decisions left to the implementer

- The verified vcpkg baseline is `259647f0608545963fa235c5829cfd4db3d28acf`; its `gtest` port is 1.18.0 (`BSD-3-Clause`).
- Installed CMake 4.5.1, Ninja 1.13.2, and pkgconf 3.0.11 were confirmed after setup; actionlint 1.7.12 was installed to validate the CI workflow.
- The host-only ASan/UBSan preset is supported by Apple Clang 21 and passed all current tests.
- SVG XML parser, Unicode normalization library, and ZIP library are architectural selections for M1/M4, not implementations in M0. Their ADRs must state scope and license constraints.

## Validation

- Compile a C++23 `std::expected` probe with the selected compiler.
- Run `cmake --preset dev`, `cmake --build --preset dev`, and `ctest --preset dev --output-on-failure` from a clean build directory.
- Also configure/build/test `release` and the supported sanitizer preset.
- Validate `CMakePresets.json`, vcpkg manifest/baseline, CI YAML, format configuration, and target dependency boundaries.
- Update `STATUS.md` with exact host, tool, configure, build, test, CI, and Qt verification evidence.

## Acceptance boundary

M0 is complete only when the ROADMAP acceptance gate is met for the environment actually exercised: clean configure/build/CTest with a real test, reviewed dependency/architecture ADRs, and CI baseline configured and syntax-validated. Qt GUI validation may be marked blocked only if the core-only build and tests pass and the missing Qt SDK is explicitly recorded. Do not begin M1 in this task.
