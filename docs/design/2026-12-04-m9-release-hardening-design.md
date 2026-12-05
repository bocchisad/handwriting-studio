# M9 Release Hardening Design

**Status:** implementation authorized by the active M0–M9 goal; M8 acceptance is recorded in `STATUS.md`.

## Intent

Prepare Handwriting Studio for a controlled first release by exercising parser boundaries, preserving the prior saved project when an overwrite fails, recording the actual dependency inventory and performance, and producing a locally runnable macOS package with clear user guidance. The release work must remain reproducible and must state what has and has not been verified.

## Current facts

- M8 is accepted with nine fresh local presets, a 100-page CLI export smoke, and an offline/source audit.
- The application is C++23/Qt 6.12.0. Core builds stay Qt-free; scan import is an opt-in OpenCV 4.14.0 feature. The application source license was selected later as GPL-3.0-or-later; Qt module terms remain to be checked.
- The project store writes `.hwproject` archives atomically. Automatic recovery is a separate 30-second snapshot under application data; there is no saved-project backup yet.
- `HW_BUILD_BENCHMARKS` currently provides one synthetic engine benchmark and the repository records its M2 Release baseline.
- CMake has no install or package target. The Qt SDK provides deployment helpers. During M9 design, Qt and application licenses were unresolved; the application source license was selected later as GPL-3.0-or-later, while Qt module terms remain open.
- CI currently covers Ubuntu and macOS core builds, with scan tests on Ubuntu. Windows and current uncommitted milestone changes have no hosted result.

## Goals

- Add bounded, synthetic-seeded fuzz targets for the SVG reader and scene JSON parser, plus deterministic property tests for geometry/generation invariants. Run short local fuzz sessions under ASan/UBSan and keep the normal test presets dependency-free.
- Before an explicit save overwrites an existing `.hwproject`, atomically copy its bytes to one adjacent `.hwproject.bak`. Recovery autosaves and first saves do not create backups. If backup creation fails, leave the named project untouched and report the error. Failed project writes must preserve both the named project and the previous backup.
- Generate an SPDX 2.3 JSON inventory and a human-readable third-party notice from local vcpkg package SPDX metadata, the pinned manifest, and the installed Qt SDK version. At M9 design time, unresolved application/Qt licensing was marked `NOASSERTION`; do not infer rights from package names.
- Add a macOS arm64 `.app`/DMG staging workflow with Qt runtime deployment and bundled sample profiles. Run it locally from an isolated directory and empty application-data home. Do not sign, upload, publish, or distribute the artifact.
- Extend CI to run core Debug/Release on available Ubuntu, macOS, and Windows GitHub runners; keep ASan/UBSan and scan-import coverage on Linux. Hosted results for uncommitted changes must not be claimed.
- Measure Release generation and 100-page export on the observed local host, record compiler/build/dependency versions and repeat counts, and keep measurements separate from unverified performance targets.
- Add a concise bilingual user guide for creating/opening/saving, recovery/backups, page appearance, glyph editing, scan import, and exports.
- Finish a release checklist that lists known limitations, untested platforms, and the licensing decision required before distribution.

## Non-goals

- Publishing, code signing/notarization, automatic updates, telemetry, or changing a Git remote.
- Claiming Linux or Windows desktop support without a runnable package and validation on those systems.
- Treating an isolated local macOS run as proof of behavior on a separate physical machine.
- Adding a runtime dependency, network access, or a cloud backup service.
- During M9, setting an application license or deciding the owner's Qt distribution obligations. The application license was selected later; Qt obligations remain open.

## Approaches

### Release scope

1. Build, claim, and publish GUI packages for macOS, Linux, and Windows in this milestone. This has the broadest reach, but Qt SDK/license coverage and native verification are missing for two platforms.
2. Build and locally smoke-test one macOS arm64 package, run core CI on Ubuntu/macOS/Windows runners, and document GUI support claims only for the verified macOS environment. Do not add Developer ID signing or notarization, and do not upload or distribute the artifact while licensing remains unresolved. Xcode link-time ad-hoc signing of the executable is expected; the outer bundle remains unsealed.
3. Add release notes and an SBOM without creating a runnable package. This would leave M9's packaging and clean-environment goals untested.

**Chosen approach:** 2. It provides a real package and a useful CI matrix while keeping every platform claim within the evidence. The package is a local validation artifact only; owner approval remains a prerequisite to distribution.

### Fuzzing and properties

1. Add a third-party fuzzing framework. This adds dependencies and platform-specific setup.
2. Use Clang's built-in libFuzzer for bounded parser harnesses and deterministic GoogleTest property loops for arithmetic/layout invariants.

**Chosen approach:** 2. The local Apple Clang supports `-fsanitize=fuzzer,address,undefined`; the harnesses can exercise existing Qt-free parser APIs with synthetic inputs and no new package.

### Backups

1. Keep only the existing automatic recovery snapshot. It does not retain the last committed version after an intentional overwrite.
2. Keep one adjacent previous-version sidecar and update it atomically before explicit replacement.
3. Keep a multi-version backup catalog under application data, which needs retention settings and recovery UI.

**Chosen approach:** 2. A one-version sidecar protects the common overwrite case, remains visible beside the document, and avoids a new catalog or settings workflow. Tests must prove failed backup/save operations preserve the original project and existing backup.

### Dependency inventory

1. Hand-maintain a license table and a package list.
2. Generate SPDX from installed vcpkg SPDX fragments and add Qt/application records, preserving unresolved license fields where metadata is not authoritative; generate a notice summary from the same inputs.

**Chosen approach:** 2. It ties the report to the actual package tree and keeps unresolved licensing visible. The generator must fail on missing package metadata and must not guess a license.

## Constraints

- C++23, Qt 6.12.0, pinned vcpkg baseline, CMake/Ninja presets, and synthetic test inputs.
- Domain, geometry, engine, project store, core CLI, and fuzz parser APIs remain Qt-free.
- Runtime and tests remain offline; build-time dependency retrieval remains explicit through vcpkg/Qt SDK setup.
- Preserve archive/path/resource bounds, atomic writes, cancellation, generated-artwork disclosure, and sample-profile immutability.
- Keep sanitizer/fuzzer jobs opt-in where compiler support differs; standard `dev`, `release`, and GUI presets remain ordinary builds.
- Preserve explicit user consent before replacing a project. The sidecar is created only for an existing regular project file during explicit save.

## Acceptance evidence

- Deterministic property suites pass in normal presets; bounded libFuzzer runs complete under ASan/UBSan without a crash or sanitizer finding.
- Backup tests cover new-save behavior, successful replacement, backup failure, project-write failure, and preservation of an existing backup.
- SPDX JSON parses and names every installed runtime vcpkg package, Qt 6.12.0, and the application; the application declares GPL-3.0-or-later and unresolved Qt license entries are explicit. Human-readable notices are generated from the same package metadata.
- A Release `.app` and DMG are built for local macOS arm64, contain the Qt runtime and synthetic sample profile, and start from a fresh temp directory with an isolated empty home and no source-tree dependency.
- CI configuration includes available Ubuntu, macOS, and Windows runners for core tests, plus the Linux sanitizer/scan jobs. Missing hosted results are reported.
- A reproducible Release benchmark report includes environment, inputs, page count, warmups/repetitions, measured output, and resource-use method.
- User guide and release checklist are complete. Untested GUI platforms and license decisions are stated. No package is distributed before owner approval.
- Final code review finds no unresolved Critical or Important defect; all nine M8 presets remain green after M9 changes.

## Deferred owner decision at M9 design time

At design time, the application license and Qt component distribution terms were unresolved in repository records. The owner later selected GPL-3.0-or-later for the application source, as recorded in ADR 0002. Qt module terms and package approval remain unresolved.
