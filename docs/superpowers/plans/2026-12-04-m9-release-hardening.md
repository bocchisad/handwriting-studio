# M9 Release Hardening Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Harden the accepted M8 application with bounded fuzz/property coverage, recoverable project overwrites, reproducible dependency and performance reports, a locally runnable macOS package, cross-platform core CI configuration, and bilingual user guidance.

**Architecture:** Keep fuzzed parsers and project storage Qt-free. Add backup behavior to the application project-store API and call it only for explicit named-project saves. Generate release inventory from local vcpkg SPDX metadata, initially add the Qt package with unresolved licensing marked `NOASSERTION`, and package the GUI only for local macOS arm64 validation. The later application license selection is recorded in ADR 0002.

**Tech Stack:** C++23, Qt 6.12.0, CMake/Ninja, pinned vcpkg, Clang libFuzzer, GoogleTest, Python standard library, CPack/Qt deployment helpers, GitHub Actions.

**Spec:** `docs/superpowers/specs/2026-12-04-m9-release-hardening-design.md`, `ROADMAP.md` M9, `docs/QA.md`.

## Global Constraints

- Preserve the C++23 baseline, Qt 6.12.0 GUI baseline, and pinned vcpkg baseline.
- Keep domain, geometry, engine, project store, core CLI, and fuzz parser APIs Qt-free.
- No runtime/test network dependency; fuzz/property inputs and package smoke data are synthetic.
- Preserve archive/resource limits, atomic writes, explicit overwrite consent, generated-artwork disclosure, and sample-profile immutability.
- Fuzz targets are optional and require a Clang toolchain with libFuzzer; normal presets remain unchanged.
- Create one adjacent `.hwproject.bak` only when explicit save replaces an existing regular named project; recovery autosaves never create this backup.
- Build and smoke an unsigned macOS arm64 artifact locally; do not sign, upload, publish, or distribute it.
- At plan time, the application and Qt distribution licenses were unresolved; notices used `NOASSERTION` rather than guessing. The owner later selected GPL-3.0-or-later for the application source; Qt module terms remain to be checked.
- Keep all changes in the existing local worktree; do not commit or push.

## Review Focus

- A malformed or oversized SVG/scene input reaches the parser through the fuzzer: no crash, unbounded allocation, hang, or sanitizer finding; bounded input is rejected cleanly.
- An overwrite targets an existing project and either the backup or new write fails: the previous project bytes and any prior backup remain readable and unchanged.
- A vcpkg package lacks SPDX metadata or declares `NOASSERTION`: SBOM generation fails closed for missing metadata and preserves unknown license status instead of inventing a license.
- A packaged app starts outside the checkout with no prior Qt settings or recovery state: Qt runtime and synthetic profile resolve from the bundle and no source-tree path is required.
- A Windows runner lacks `pkg-config` and a macOS/Linux runner has it: CI setup stays conditional and each job uses only tools available on that runner.

---

## File Map

- Create `tests/unit/release_property_tests.cpp`: deterministic geometry/generation properties using fixed seeds.
- Create `tests/fuzz/svg_reader_fuzzer.cpp` and `tests/fuzz/scene_json_fuzzer.cpp`; modify `CMakeLists.txt`: optional Clang/libFuzzer targets and synthetic corpora.
- Modify `include/hw/application/project_store.hpp`, `src/application/project_store.cpp`, `src/ui/main_window.cpp`, and `tests/integration/project_store_tests.cpp`: explicit-save backup API and overwrite integration.
- Create `tools/generate_release_metadata.py`, `tests/tools/test_generate_release_metadata.py`, and `docs/THIRD_PARTY_NOTICES.md`: local SPDX 2.3 and notice generation.
- Modify `benchmarks/engine_bench.cpp` or add `tools/run_release_bench.py`; create `docs/benchmarks/M9-release-profile.md`: repeatable Release profile and measured results.
- Modify `CMakeLists.txt`, `CMakePresets.json`, `docs/BUILD.md`, `.github/workflows/ci.yml`: macOS arm64 app/DMG staging, Qt runtime deployment, and core CI on available Ubuntu/macOS/Windows runners.
- Create `docs/USER_GUIDE.md`; update `README.md`, `docs/QA.md`, `ARCHITECTURE.md`, `PLANS.md`, and `STATUS.md` with M9 procedures, evidence, limits, and gate state.

## Ordered Tasks

### Task 1: Deterministic properties and optional fuzzers

**Interfaces:** `HW_BUILD_FUZZERS` defaults OFF. Fuzzers export `LLVMFuzzerTestOneInput(const std::uint8_t*, std::size_t)` and invoke `io::read_svg` / `application::parse_scene_json` with bounded limits. Property tests use fixed seeds and assert geometry bounds, deterministic generation, and finite values.

- [x] Add deterministic sampled-curve bounds and seeded-generation properties; run them against the existing implementation. If a real invariant violation appears, first reduce it to a named regression test and fix it; if the accepted implementation already satisfies the invariant, keep this as test-only coverage and do not invent a failing case.
- [x] Add a geometry/generation property loop over at least 500 fixed-seed synthetic cases; assert finite output and valid calculated bounds without modifying profile data.
- [x] Add SVG and scene-JSON libFuzzer harnesses with an explicit maximum input size of 1 MiB and valid synthetic seed corpus files.
- [x] Configure `fuzz-dev` with `HW_BUILD_FUZZERS=ON`, Clang, ASan/UBSan, and libFuzzer; fail configuration with a clear message when unsupported.
- [x] Run each fuzzer for a bounded `-runs=1000` smoke over its synthetic corpus and the property test; record output and sanitizer result.
- [x] Re-run `dev`, `release`, and `sanitize` CTest suites.

### Task 2: Atomic previous-version project backup

**Interfaces:** Add `application::save_project_with_backup(snapshot, path, limits)`. Existing `save_project` remains the no-backup primitive used by recovery. For an existing regular file, atomically copy exact bytes to `<path>.bak` before replacing the project; reject directories/symlink targets and enforce the existing archive byte bound. If backup creation fails, do not call the project writer.

- [x] Add ProjectStore tests for first save (no backup), successful overwrite (backup equals prior bytes), existing-backup replacement, backup-path failure (primary unchanged), and project-write failure (primary/backup unchanged or still valid).
- [x] Run the focused project-store tests and confirm each new behavior test fails on the current API.
- [x] Implement bounded streaming copy through a same-directory atomic temporary file; return a structured I/O/resource error without changing the destination on failure.
- [x] Update only explicit named Save/Save As flows in `MainWindow` to use the backup API; keep recovery autosave on `save_project`.
- [x] Add a widget test proving explicit overwrite creates the `.bak`, and recovery autosave does not create or replace it.
- [x] Run all project-store tests and focused save/recovery widget tests.

### Task 3: Dependency SBOM and third-party notices

**Interfaces:** `tools/generate_release_metadata.py --installed-root <vcpkg_installed/triplet> --qt-version 6.12.0 --output-dir <directory>` emits `sbom.spdx.json` (SPDX 2.3) and `THIRD_PARTY_NOTICES.md` using Python's standard library only. Package records use local `share/*/vcpkg.spdx.json` metadata. Missing package records are fatal; unknown license fields remain `NOASSERTION`. The app is declared GPL-3.0-or-later; Qt remains `NOASSERTION` pending module review.

- [x] Add Python tests with small synthetic SPDX fixtures for package IDs, version, license, duplicate package names, unknown license, missing metadata, stable output, and upstream copyright copying.
- [x] Implement deterministic aggregation with stable SPDX identifiers and document source paths and generation time behavior.
- [x] Generate package notices and `docs/THIRD_PARTY_NOTICES.md` from the actual `macos-package` `arm64-osx-macos14` vcpkg install tree; all 10 upstream copyright files were copied. The checked-in notices match that final package triplet.
- [x] Validate generated SPDX 2.3 required fields, IDs, and relationship references in code/tests. Neither `jsonschema` nor `spdx_tools` is installed, and no schema file is checked in; full external JSON Schema validation is not claimed.
- [x] Compare installed package names, versions, and concluded-license set with `vcpkg license-report`; Qt remains `NOASSERTION`, while the app is declared GPL-3.0-or-later.

**TDD note:** The pre-implementation test invocation failed at module import because the generator did not yet exist, so it did not produce the expected missing-metadata diagnostic. The implemented synthetic fixture test now asserts and receives that exact diagnostic. This ordering deviation is recorded rather than represented as a pre-implementation behavior test.

### Task 4: Release performance profile

**Interfaces:** Reuse `hw_engine_bench` for generation and `hwcli export` for the 100-page renderer path. `tools/run_release_bench.py` records command, seed/input size, pages, elapsed time per process, output bytes, compiler/CMake/Ninja/dependency versions, OS/CPU/RAM, and peak RSS when the host exposes it. Results go in `docs/benchmarks/M9-release-profile.md`.

- [x] Add deterministic parsing/output tests for the benchmark report helper using synthetic command results; malformed, missing, non-finite, and invalid PDF/progress measurements are rejected.
- [x] Run five independent Release engine benchmark processes with fixed inputs and five 100-page PDF exports; all PDFs passed 100-page, A4 MediaBox, and complete progress validation.
- [x] Measure peak RSS using macOS `/usr/bin/time -l`; record the maximum observed value, not an estimate.
- [x] Record per-process results, median, nearest-rank p95, range, run count, environment, and workload limitations. Compare engine results with M2 because the 2,000-glyph synthetic workload matches; do not compare the PDF export with an unmeasured prior workload.
- [x] Add the reproducible command to `docs/BUILD.md`; explicitly keep performance targets as hypotheses, not acceptance thresholds.

### Task 5: Installable local macOS arm64 package

**Interfaces:** Add a `macos-package` configure/build preset with GUI ON, tests/scan import/benchmarks OFF, `CMAKE_BUILD_TYPE=Release`, and arm64 triplet/architecture. Install `handwriting-studio.app`, deploy Qt runtime using the Qt 6.12 CMake deployment helper, bundle synthetic profiles, generate SPDX/notices, and create a local DMG through CPack. Do not add signing or upload steps.

- [x] Add packaging configuration and a testable install rule while preserving the existing developer executable and bundled-profile lookup. Development keeps `application-directory/profiles`; package profiles use `Contents/Resources/profiles` through a tested runtime fallback.
- [x] Configure, build, install, and package the Release app; inspect `Info.plist`, executable architecture, Qt frameworks/plugins, sample profiles, and notice files. The DMG checksum verifies and its mounted contents include the app, SBOM, notices, and copied license files.
- [x] Copy the staged bundle outside the checkout and run it with a fresh temporary `HOME`, no source-tree paths, and Qt offscreen. LaunchServices started the copied bundle and both packaged profiles validate. macOS `NSRunningApplication.terminate()` accepted a quit request and reported the process terminated; the isolated home had no files after exit. CUA could not find an accessibility window (`cgWindowNotFound`), so shutdown was verified through the macOS application lifecycle API.
- [x] Confirm `otool -L` resolves Qt libraries inside the deployed bundle and no dynamic dependency points into the Qt SDK or source tree. The audit covered all 15 bundled Mach-O files; all 10 nested Qt framework/plugin signatures verified.
- [x] Record the tested host as local macOS arm64 only. The outer bundle is not Developer ID signed or notarized and is not approved for distribution; its executable carries Xcode's ad-hoc link signature.

### Task 6: CI matrix and bilingual user/release documentation

**Interfaces:** GitHub Actions core matrix includes `ubuntu-24.04`, `macos-15`, and `windows-2025`; ASan/UBSan and scan-import run on Ubuntu, while platform-specific package deployment remains local macOS-only. `docs/USER_GUIDE.md` covers the shipped workflows in Russian and English.

- [x] Update workflow setup so `pkg-config` checks/install occur only on Ubuntu/macOS and the Windows runner uses the Visual Studio C++ compiler with Ninja.
- [x] Add core Debug/Release tests for Windows, retain sanitizer and scan tests on Ubuntu, and retain Debug/Release core tests on macOS.
- [x] Run `actionlint`, YAML parsing, and all locally available CI-equivalent presets. The original plan left hosted checks pending; after the user explicitly authorized pushing, hosted run [47515052069](https://github.com/bocchisad/handwriting-studio/actions/runs/47515052069) passed the Ubuntu/macOS/Windows matrix.
- [x] Add bilingual user steps for profile selection/search, document generation, page settings, save/reopen, recovery and `.bak`, scan template import/review, export, keyboard/accessibility notes, and limitations of synthetic artwork.
- [x] Add an M9 release checklist covering build, tests, fuzzing, backup restore, dependency inventory, app launch, untested platforms, and licensing approval.
- [x] Update `README.md`, `docs/BUILD.md`, `docs/QA.md`, `ARCHITECTURE.md`, `PLANS.md`, and `STATUS.md` with exact evidence and remaining risks.

### Task 7: M9 final acceptance and review

- [x] Run fresh configure/build/CTest for all nine M8 presets after M9 code changes. All nine passed; the first `scan-gui-release` build hit a one-time 30-second GoogleTest discovery timeout, then its test-list binary passed directly and the rebuilt preset passed 271/271.
- [x] Run all applicable M9 property, fuzz, backup, metadata, benchmark-report, packaging, and clean-environment checks; preserve logs and artifacts under ignored `out/`. Properties, fuzzing, backup, metadata, benchmark, package, startup, clean shutdown, and post-shutdown data inspection passed.
- [x] Run final whitespace, CMake preset, JSON/YAML, actionlint, source/network, and core link audits.
- [x] Complete the independent whole-M9 Security Review. It found no Critical or Important findings and recorded one Medium (P2) staging-path race. The follow-up fix is recorded in ADR 0011 and verified with a deterministic regression.
- [x] Close M9 only if its ROADMAP gate is evidenced, no Critical known security/data-loss defect remains, the local package runs, and platform/license limitations are explicit. The local gate and configured hosted CI matrix are complete; distribution licensing remains unapproved. The Medium (P2) finding was closed in the follow-up.

## Validation Commands

```sh
export VCPKG_ROOT="$HOME/.cache/handwriting-studio/vcpkg"
export HW_QT_ROOT="$HOME/.cache/handwriting-studio/qt/6.12.0/macos"
cmake --fresh --preset fuzz-dev
cmake --build --preset fuzz-dev --parallel 4
out/build/fuzz-dev/hw_svg_reader_fuzzer tests/fuzz/corpus/svg -runs=1000 -max_len=1048576
out/build/fuzz-dev/hw_scene_json_fuzzer tests/fuzz/corpus/scene -runs=1000 -max_len=1048576
ctest --preset dev -R 'ReleasePropertyTests|ProjectStoreTests'
cmake --fresh --preset macos-package
cmake --build --preset macos-package --parallel 4
cmake --install out/build/macos-package --prefix out/packages/macos-arm64/stage
cpack --config out/build/macos-package/CPackConfig.cmake -G DragNDrop
python3 tools/generate_release_metadata.py --installed-root out/build/macos-package/vcpkg_installed/arm64-osx-macos14 --qt-version 6.12.0 --output-dir out/packages/macos-arm64/metadata
actionlint .github/workflows/ci.yml
```

The final plan executor must record exact commands/results in a per-plan ledger. No commit/push was part of the original plan; the user later authorized pushing the branch to GitHub.

## Failure and Rollback

- Fuzzer crash or sanitizer finding blocks M9 until reduced to a deterministic regression test and fixed.
- Backup or new-save failure must preserve the previous project; never silently continue without the backup during an explicit overwrite.
- Missing/ambiguous SBOM metadata fails generation rather than silently omitting a component.
- Package/deployment failure leaves the package gate open; do not relabel a plain executable as a runnable desktop package.
- A failed/slow benchmark is recorded as observed; do not adjust inputs after measurement to improve reported numbers.
- If an OS cannot be exercised, record it as unverified and do not claim it as supported.

## Open Questions

- AppleScript and the available desktop bridge could not access the offscreen window; a direct Cocoa launch was rejected by the execution environment. The LaunchServices package instance later exited through macOS `NSRunningApplication.terminate()`, and the isolated home was empty afterward.
- The application source license is GPL-3.0-or-later. Qt module distribution terms remain an owner decision before distribution; local artifacts are not distributed.

## Progress

| State | Evidence |
|---|---|
| Complete — Task 1 | Final `dev`, `release`, `sanitize`, and `fuzz-dev` each passed 164/164. Both libFuzzer targets completed 1,000 runs under AppleClang ASan/UBSan with no crash/finding. Final logs are in ignored `out/m9-final-acceptance/fuzz-dev.log`; earlier logs remain under `out/fuzz/`. |
| Complete — Task 2 | Project-store tests passed 20/20. Qt widget test passed 1/1 after its expected pre-fix failure. Sidecar byte preservation, failure paths, first-save behavior, and symlink rejection are covered. |
| Complete — Task 3 | Seven Python standard-library tests pass. Generated SPDX 2.3 contains 12 records (10 vcpkg, app and Qt); local vcpkg `license-report` reports `Apache-2.0`, `BSD-3-Clause`, `MIT`, and `Zlib`, matching the emitted vcpkg set. Ten upstream copyright files were copied. The current app record declares GPL-3.0-or-later with copyright `2026 bocchisad`; Qt remains `NOASSERTION`. Two runs with `SOURCE_DATE_EPOCH=1796385600` produced byte-identical SPDX and notices. A full external SPDX schema validator is unavailable; required-field and relationship validation is tested. `docs/THIRD_PARTY_NOTICES.md` is regenerated from the actual `arm64-osx-macos14` package triplet. |
| Complete — Task 4 | `python3 tests/tools/test_run_release_bench.py` passed 5/5. Release engine and GUI Release builds succeeded. `tools/run_release_bench.py` completed five independent engine processes and five independent GUI CLI PDF exports; every PDF had 100 A4 MediaBoxes and progress 1/100 through 100/100. M9 engine inner median across process medians: 0.923313 ms (M2 matched baseline 0.938729 ms). PDF export median: 0.279268 s, nearest-rank p95: 0.280273 s, range 0.258244–0.280273 s. Maximum peak RSS across ten runs: 47,874,048 bytes via `/usr/bin/time -l`. Exact runs and environment are in `docs/benchmarks/M9-release-profile.md`; reproducible command and target status are in `docs/BUILD.md` and `docs/QA.md`. |
| Complete — Task 5 | Release app and DMG built and inspected on local arm64 macOS; LaunchServices started an isolated copy with a fresh temporary `HOME`, profile checks passed, `NSRunningApplication.terminate()` accepted a quit request and reported termination, and the isolated home was empty after exit. CUA did not expose an accessibility window. |
| Complete — Task 6 | Ubuntu/macOS/Windows workflow and bilingual guide/checklist are present. `actionlint`, YAML parsing, and local nine-preset matrix passed. After the user authorized pushing, hosted run 47515052069 passed all configured jobs: Windows/macOS Debug/Release, Ubuntu Debug/Release/ASan-UBSan, and Ubuntu scan-dev. |
| Complete — Task 7 | All nine M8 presets passed (164 core, 230 GUI, 195 scan core, 271 scan GUI for this revision); final fuzz/property, metadata, benchmark-report, package, link, source/network, whitespace, YAML/JSON, and actionlint checks passed. A one-time GoogleTest discovery timeout on initial `scan-gui-release` build resolved on rerun. Independent Security Review found no Critical or Important issue and recorded one Medium (P2) staging-path race; its follow-up fix is in ADR 0011. Hosted matrix 47515052069 passed, and follow-up matrix 47536368545 passed after ZIP size-limit error mapping was made consistent. |

## Final Acceptance

Complete for local macOS arm64 and configured hosted Ubuntu/macOS/Windows validation. The Medium (P2) staging-path race is fixed in the follow-up described by ADR 0011. The application license is GPL-3.0-or-later; Qt module terms and signing/notarization approval remain pending.
