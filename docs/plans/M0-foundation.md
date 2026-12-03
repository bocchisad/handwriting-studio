# M0 Foundation — Implementation Plan

## Purpose and outcome

Turn the supplied development kit into the first buildable Handwriting Studio codebase. A developer can configure, compile, and run a real Qt-free C++23 test suite with CMake, Ninja, and manifest-mode vcpkg; CI repeats that path. The application GUI stays explicitly unverified until a later milestone introduces a Qt target.

## Current repository facts and assumptions

- Project instructions and all Markdown documentation were read, including `AGENTS.md`, `README.md`, `SPEC.md`, `ARCHITECTURE.md`, `ROADMAP.md`, `PLANS.md`, `STATUS.md`, and `docs/{BUILD,ENGINE,FORMATS,QA,UI}.md` plus `prompts/*.md`.
- The only existing implementation-adjacent artifacts are documentation and synthetic profile examples; no application source, CMake files, or `.git` metadata exists in the available folder.
- The actual available root is `HandwritingStudio/Handwriting_Studio_Codex_Kit`; the requested `Handwriting_Studio` path is absent in this host view. Work is scoped to the available kit root and only new build/source files will be added.
- Host is arm64 macOS 27.0.1 with Xcode 26.6, macOS SDK 26.5, Apple Clang 21.0.0. A standalone C++23 `<expected>` syntax probe passed. CMake, Ninja, vcpkg, and Qt were absent before setup.
- Homebrew prefix is owned by the current user. Homebrew metadata reports CMake 4.5.1 and Ninja 1.13.2. Upstream vcpkg master resolved to `259647f0608545963fa235c5829cfd4db3d28acf`; use this exact real commit only after confirming its package metadata.
- Git worktree isolation is unavailable because the supplied folder has no Git repository. Do not run `git init` or commit user files as part of M0.
- The design is `docs/superpowers/specs/2026-12-03-m0-foundation-design.md`. A fresh builder check reported no important unanswered questions. The user requested execution, so the selected core-first approach proceeds without an extra approval pause.

## Scope and non-goals

In scope: non-privileged developer-tool setup, C++23 core boundary, a structured `Result<T>` contract, CMake/Ninja presets, vcpkg baseline and GoogleTest, CTest, formatting configuration, CI, dependency/architecture ADRs, exact verification evidence in `STATUS.md`.

Out of scope: Qt Widgets or installation of the Qt SDK, profile/SVG/JSON/ZIP parsing, geometry, generation, rendering, persistence, GUI, CLI, packaging, M1 work, Git initialization, commits, and production licensing decisions.

## Design and interfaces

- `hw_domain` is a static library that depends only on the C++ standard library. Public API: `enum class ErrorCode`, `struct Error { ErrorCode code; std::string message; }`, `template<class T> using Result = std::expected<T, Error>`, and `std::string_view error_code_name(ErrorCode) noexcept`.
- A small GoogleTest executable verifies `Result<int>` success/error transport, `Result<void>` success/error transport, and stable machine-readable error-code names.
- CMake standard is C++23, required, extensions off. `HW_BUILD_GUI=OFF`, `HW_BUILD_TESTS=ON`, `HW_BUILD_BENCHMARKS=OFF`, and `HW_ENABLE_SCAN_IMPORT=OFF` are explicit defaults. Sanitizers are available only on supported Clang/GCC builds.
- `dev`, `release`, and `sanitize` configure/build/test presets use `out/build/<preset>` and Ninja. Shared presets use `VCPKG_ROOT` from the environment, never an absolute machine-specific toolchain path.
- Qt selection is Qt 6.12.0 LTS from the official Qt SDK, to be added when a Qt-consuming target exists. The available Xcode version meets Qt's documented Xcode 16-or-newer floor; this host's macOS 27 is newer than the macOS 26 version explicitly listed in the current Qt support table, so host GUI compatibility remains unverified.
- M0 vcpkg manifest contains only GoogleTest, pinned through the actual vcpkg registry baseline. ADRs also select nlohmann/json (MIT), utf8proc (MIT plus Unicode data terms), pugixml (MIT), and libzip (BSD-3-Clause) for the first milestones that consume them; these are not installed or linked in M0. Qt OSS components include LGPLv3/GPLv3 alternatives to commercial licensing; the owner must resolve distribution obligations before packaging.

## Relevant files

- Create: `CMakeLists.txt`, `CMakePresets.json`, `vcpkg.json`, `.gitignore`, `.clang-format`, `.clang-tidy`
- Create: `include/hw/domain/result.hpp`, `src/domain/result.cpp`, `tests/unit/result_tests.cpp`
- Create: `.github/workflows/ci.yml`
- Create: `docs/adr/0001-toolchain-and-build.md`, `docs/adr/0002-boundary-dependencies-and-licenses.md`
- Create/update: `README.md`, `docs/BUILD.md`, root `STATUS.md`
- Create/update: this plan with checkpoint evidence

## Ordered tasks and checkpoints

### Task 1 — Toolchain and vcpkg setup

1. Install user-scoped Homebrew CMake and Ninja; do not use `sudo` or modify system toolchain files.
2. Clone and bootstrap upstream vcpkg under the user's cache at the exact verified baseline commit. Record actual tool versions and port metadata.
3. Compile the C++23 `<expected>` probe with the selected `clang++` and run `cmake --version`, `ninja --version`, and `vcpkg version`.

Checkpoint: tools execute from the shell; compiler probe succeeds; source workspace has no generated build output yet.

### Task 2 — Qt-free core and real tests (TDD)

1. Create minimal CMake/vcpkg wiring needed to configure `hw_domain_tests`.
2. Write `tests/unit/result_tests.cpp` first. Configure/build and observe expected compilation failure because the public result API is not implemented.
3. Add `result.hpp` and `result.cpp` with the exact interface above. Rebuild and run the targeted tests; record red/green output.
4. Run all CTest tests. Confirm `hw_domain` has no Qt or third-party link dependency.

Checkpoint: a real C++23 test executable runs and tests both success and structured failure, including `void` results.

### Task 3 — Reproducible CMake, presets, and CI

1. Add dev/release/sanitize configure, build, and test presets; set the explicit feature flags and warning levels.
2. Add manifest-mode `vcpkg.json` with a real `builtin-baseline` and GoogleTest dependency. Keep Qt and later-stage libraries out of M0 linkage.
3. Add Ubuntu 24.04 and macOS 15 GitHub Actions jobs that bootstrap the pinned vcpkg commit and run configure/build/CTest.
4. Validate JSON, YAML syntax with `actionlint`, preset parsing, manifest baseline, and target link graph. State that remote Actions execution is unverified until the directory is in GitHub and the workflow actually runs.

Checkpoint: local preset paths resolve, CI workflow syntax parses, and the CI commands match the local dev workflow.

### Task 4 — ADRs, build documentation, and status

1. Record CMake/Ninja/compiler/vcpkg/Qt choices, acquisition paths, real versions, platform limits, and license notes in ADRs.
2. Record selected future JSON, Unicode, XML, and ZIP dependencies, their package names and licenses, when they are consumed, and why no format parser is implemented in M0.
3. Update `docs/BUILD.md` with actual commands and non-privileged setup steps.
4. Update root `STATUS.md` with exact configure/build/CTest output, preset results, CI validation result, unverified Qt/remote CI state, remaining risks, and next task M1 only if every M0 gate passes.

Checkpoint: a reader can reproduce the tested core build and distinguish tested facts from planned choices.

## Validation commands and expected results

- `clang++ -std=c++23 -Wall -Wextra -Wpedantic -x c++ -fsyntax-only` with a `<expected>` sample: exit 0.
- `cmake --list-presets`: prints `dev`, `release`, and `sanitize`.
- For each supported preset: `cmake --preset <preset>`, `cmake --build --preset <preset>`, `ctest --preset <preset> --output-on-failure`: configure/build exit 0 and one or more tests pass. The sanitize preset is run only if the installed host toolchain supports its compile/link/runtime flags.
- `git status` cannot be used until the user provides a Git checkout; report this fact rather than initializing a repository.
- Validate JSON manifests/presets, CI YAML with `actionlint`, and the configured target link graph. No remote CI success will be claimed without a hosted run.

## Failure and rollback handling

- If Homebrew cannot install CMake/Ninja without elevated privileges, stop installation and leave source changes unclaimed as build-tested; report the exact error and keep the documented core-only commands.
- If vcpkg bootstrap or GoogleTest build fails, inspect its actual diagnostic and repair only M0. Do not replace tests with homemade assertions or disable them to achieve a green build.
- If Qt cannot be tested because no Qt SDK is installed, keep `HW_BUILD_GUI=OFF` and explicitly mark GUI setup blocked; do not claim desktop readiness.
- Local tools are installed in the user-owned Homebrew prefix and vcpkg cache, not in system directories. Build output is confined to ignored `out/build/`; deleting it is the clean rollback for generated artifacts.

## Open questions

- Product owner must select the application distribution license and determine whether LGPLv3 compliance or a Qt commercial license is appropriate before release. M0 does not make this choice.
- Full Qt GUI compatibility on macOS 27 is not documented by the selected Qt support table at this time; verify when Qt is installed or use a documented supported macOS CI runner.

## Decision log

- 2026-12-03: choose core-first M0; defer Qt SDK installation because M0 has no Qt target and the roadmap explicitly allows core-only validation.
- 2026-12-03: choose Qt 6.12.0 LTS official SDK for later desktop targets; do not obtain Qt through vcpkg.
- 2026-12-03: use Apple Clang 21.0.0 on arm64 and user-owned Homebrew CMake/Ninja; maintain CMake minimum 3.28 for project portability.
- 2026-12-03: use upstream vcpkg manifest mode with a real pinned registry baseline; add only currently consumed dependencies to the manifest.
- 2026-12-03: no Git initialization, commit, push, or production license assignment.
- Ruling (2026-12-03): The available folder has no `.git`, so isolated worktree/diff/commit workflow is unavailable. Proceed in the supplied folder, create only planned source/config files, and update only requested documentation; do not initialize Git. Cost if wrong: no Git rollback is available, and any pre-existing uncommitted edits to the updated docs could not be separated (initial contents were read before editing).

## Progress

- Task 1 — complete: CMake 4.5.1, Ninja 1.13.2, pkgconf 3.0.11 and actionlint 1.7.12 installed in the user-owned Homebrew prefix; vcpkg bootstrapped at the pinned baseline. The initial missing `pkg-config` host requirement was fixed with `pkgconf`.
- Task 2 — complete: watched the test fail because `result.hpp` was absent, implemented the Qt-free API, and passed all four tests in dev, release, and ASan/UBSan presets.
- Task 3 — complete: all configure/build/test presets work; JSON and CMake presets parse; CI passes actionlint; the core link graph and binary contain no Qt dependency. After the M0 handoff, the user requested a GitHub repository; hosted CI passed on Ubuntu 24.04 and macOS 15 after the initial push.
- Task 4 — complete: toolchain/dependency ADRs, README, build docs, and STATUS updated with actual evidence and unresolved limitations.
- Independent builder check: `nothing important left`.
- Independent final review: no Critical or Important issues. A stale progress line was corrected to keep this plan consistent with STATUS.
- Ruling: no `.git` metadata exists, so worktree isolation and Git diff/commit review were unavailable. Work proceeded in place without initializing Git; only planned new files and requested documentation were changed. Cost if wrong: no Git rollback is available, and unseen edits in those updated docs could not be separated; initial contents were read before editing.

## Final acceptance and remaining work

M0 acceptance: passed for the core-only path on arm64 macOS with a clean dev configure/build/CTest run, four real tests in dev/release/ASan/UBSan, Qt-free target linkage, verified dependency ADRs, and CI workflow validation with actionlint. Hosted CI subsequently passed on Ubuntu 24.04 (Debug, Release, ASan/UBSan) and macOS 15 (Debug, Release). Qt GUI, macOS 27 GUI compatibility, CMake 3.28 itself, Windows, and Linux distributions beyond Ubuntu 24.04 remain unverified and are recorded in `STATUS.md`. No M1 implementation began. M1 is the next milestone after this M0 handoff.
