# M4 — Persistent projects implementation plan

> **For agentic workers:** execute tasks in order with test-first RED/GREEN checks. Keep this plan and `STATUS.md` current at every milestone gate.

**Goal:** Save and reopen a self-contained `.hwproject` that preserves source/settings and its immutable generated scene, works without the original profile, and supports safe atomic save, recovery, and recent projects.

**Architecture:** A Qt-free `hw_application` project service owns the project snapshot and shared scene codec; `hw_io` supplies safe archive and embedded profile adapters. The Widgets edge provides dialogs, autosave scheduling, local recent paths, and a recovery choice. Opening restores the frozen scene and never regenerates implicitly.

**Tech Stack:** C++23, existing libzip 1.11.4, nlohmann/json 3.12.0, OpenSSL SHA-256, Qt 6.12.0 Widgets/QSettings, GoogleTest, existing synthetic profile fixtures.

**Spec:** [`docs/superpowers/specs/2026-12-04-m4-project-storage-design.md`](../superpowers/specs/2026-12-04-m4-project-storage-design.md), [`ROADMAP.md`](../../ROADMAP.md) M4, [`docs/FORMATS.md`](../FORMATS.md) `.hwproject`.

## Global Constraints

- C++23 with RAII and structured `Result<T>` errors.
- Domain, geometry, profile, Unicode, and engine targets remain free of Qt and GUI types.
- Source of truth is canonical SVG plus JSON; generated projects embed an immutable resolved scene and enough profile data to reopen offline.
- Only constrained static SVG is accepted; archive traversal, duplicate names, unsafe XML, non-finite values, and resource overages are rejected.
- Background jobs consume immutable snapshots; no global mutable RNG or implicit regeneration.
- No network, SQLite, personal handwriting samples, or writes to install/source directories.
- Update `STATUS.md` from observed command output; M4 acceptance is controlled by `ROADMAP.md`.

## Review Focus

- Missing, duplicate, traversal, absolute, or case-fold-colliding ZIP entry names must reject the complete project before any snapshot is published.
- Oversized, truncated, digest-mismatched, or malformed nested profile/SVG/JSON content must return a bounded structured error without partial data.
- Scene source ranges must be valid UTF-8 byte boundaries and all page/path numbers finite and within documented geometry limits.
- A project with an embedded profile whose source path disappears must still open the same scene and settings; loading must not regenerate it.
- Failed overwrite and autosave must not replace the named project; recovery requires an explicit user choice.

---

### Task 1: Canonical in-memory profile archive adapter

**Files:**
- Create: `include/hw/io/archive.hpp`, `src/io/archive.cpp`
- Modify: `include/hw/io/profile_loader.hpp`, `src/io/profile_loader.cpp`, `CMakeLists.txt`
- Test: `tests/integration/project_profile_archive_tests.cpp`

**Interfaces:**
- Produce bounded `ArchiveEntry { std::string name; std::vector<std::byte> bytes; }` values and `read_zip_archive(path, limits)` / `write_zip_archive_atomically(path, entries, limits)` adapters.
- Produce `serialize_profile_snapshot(snapshot, limits)` and `load_profile_entries(entries, limits)` so nested profile members use the exact profile schema and current validation pipeline.
- Archive output limits include entry count, per-entry bytes, expanded bytes, and final compressed archive bytes. Names are normalized and checked for path traversal, duplicate names, and case-fold collisions.

- [x] **Step 1: Write failing profile archive tests**: canonical profile round-trips by value (all glyph metadata and path/paint commands); malformed profile JSON and unsafe names fail; bad digest fails.
- [x] **Step 2: Run the focused test**: the first target build failed exactly at the missing `hw/io/archive.hpp` API. Two later tests also caught non-NFC archive names and keys before their implementation; those assertions failed for the expected behavior gap.
- [x] **Step 3: Implement memory-entry loading and canonical snapshot serialization** using the existing profile schema, SVG subset and digest rules. Do not serialize arbitrary source XML or add Qt.
- [x] **Step 4: Implement bounded ZIP read/write helpers** with RAII libzip ownership and staging-file cleanup; add platform atomic replacement (same-directory rename on POSIX and replace-existing write-through operation on Windows).
- [x] **Step 5: Run the focused profile/archive tests** and the existing profile-loader test executable. `ctest --test-dir out/build/dev -R 'ProjectProfileArchiveTests|ProfileLoaderTests|SvgReaderTests' --output-on-failure` passed 31/31.

### Task 2: Versioned project snapshot store

**Files:**
- Create: `include/hw/application/scene_codec.hpp`, `src/application/scene_codec.cpp`, `include/hw/application/project_store.hpp`, `src/application/project_store.cpp`
- Modify: `src/cli/generate.cpp`, `CMakeLists.txt`, `docs/FORMATS.md`
- Test: `tests/integration/project_store_tests.cpp`, `tests/unit/scene_codec_tests.cpp`

**Interfaces:**
- `ProjectSnapshot` contains project ID/revision, UTF-8 source text, complete `engine::GenerationSettings`, embedded immutable `ProfileSnapshot`, and `engine::GenerationResult` with frozen scene, diagnostics, and export eligibility.
- Provide `Result<ProjectSnapshot> load_project(path, ProjectLoadLimits)` and `Result<void> save_project(snapshot, path, ProjectSaveLimits)` in `hw::application`.
- Promote the M2 `hwscene` encoder into a Qt-free `hw_application` scene codec and make the CLI call it, so persisted scenes and CLI output share one schema implementation. Add a strict decoder with bounded pages/items/path commands and source-range validation.
- `manifest.json` is strict `hwproject` v1 and hashes every other entry. `project.json` stores source/settings/seed string and the profile identity/hash. `profile/` is canonical profile v1. `scene.json` stores the complete `hwscene` v1 result. No extraction to caller-controlled paths.
- Validate cross-field IDs, source-range boundaries, UTF-8, page/item/path counts, finite geometry, and saved limits before returning a snapshot.

- [x] **Step 1: Write failing real-archive tests**: save/load preserves settings, seed, diagnostics, disclosure, page/item/path data and output eligibility; deleting the source profile after save does not affect reopen; explicit generation with the embedded profile is possible and does not happen during load.
- [x] **Step 2: Write malformed archive tests**: unsupported version, unknown v1 property, missing required member, traversal, digest mismatch, malformed JSON, invalid UTF-8/range, and over-limit project all reject with structured errors.
- [x] **Step 3: Write atomic failure test**: start with a readable valid project, force an output-size/staging failure through the real bounded archive writer, verify save fails and the original project still loads with the old revision and scene.
- [x] **Step 4: Run focused tests and observe the missing project API/schema failures.** The project API and schema were added only after the test-first missing-API check.
- [x] **Step 5: Implement project encode/decode and validation** without calling the generator from `load_project`.
- [x] **Step 6: Run the full core Debug suite**. The final clean Debug suite passed 93/93.

### Task 3: Widget Save/Open and frozen-scene restore

**Files:**
- Modify: `include/hw/ui/main_window.hpp`, `src/ui/main_window.cpp`, `src/app/handwriting_studio_main.cpp`, `CMakeLists.txt`
- Test: `tests/integration/widgets_tests.cpp`

**Interfaces:**
- Add File menu actions `Open Project…`, `Save Project`, `Save Project As…`, and `Regenerate` via the existing Generate action.
- Save captures the current document controls, selected embedded profile, and committed generated result. Open restores controls, embedded profile choice, diagnostics, export eligibility, and the saved scene directly.
- Opening performs no generation; pressing Generate afterward explicitly replaces the restored scene using the embedded profile and saved/current settings.
- Use native save/open dialogs in the product; disable native dialogs only in offscreen widget tests.

- [x] **Step 1: Add failing widget tests** that generate from a synthetic profile, save through the actual action, clear the current view, open through the actual action, and verify scene/settings are restored before any Generate click; then click Generate and observe the job/result update.
- [x] **Step 2: Run the focused widget tests and observe missing action/restore behavior.** The test-first check exposed the missing project actions and restore path before implementation.
- [x] **Step 3: Implement Save/Open actions and restoration**; guard programmatic widget restoration from being marked as edits.
- [x] **Step 4: Run the focused widget tests and all GUI Debug tests.** The final clean GUI Debug suite passed 111/111.

### Task 4: Recovery autosave and local recent projects

**Files:**
- Modify: `include/hw/ui/main_window.hpp`, `src/ui/main_window.cpp`, `src/app/handwriting_studio_main.cpp`, `docs/UI.md`
- Test: `tests/integration/widgets_tests.cpp`

**Interfaces:**
- Autosave dirty, valid snapshots to a dedicated `QStandardPaths::AppDataLocation/recovery/last-session.hwproject`; never use the named project path for recovery writes.
- At startup, present explicit Recover and Discard choices when a valid recovery project exists. Recover opens it without assigning its recovery path as the named project; subsequent Save asks for a project destination. Discard removes only the recovery file after that explicit choice.
- Keep at most ten most-recent project paths in app-local `QSettings`; update after successful explicit open/save, never after merely showing a dialog.
- Provide an injectable app-data directory and autosave interval for deterministic tests; production defaults remain platform paths and 30 seconds.

- [x] **Step 1: Add failing widget tests** for separate recovery path and unchanged named-project bytes/revision, explicit startup restore/discard choice, Save As after recovery, and recent-project order/bound.
- [x] **Step 2: Run focused tests and observe the missing recovery/recent behavior.**
- [x] **Step 3: Implement autosave/recovery prompt and bounded recent list** with QSettings and a timer; recovery uses the dedicated atomic project store.
- [x] **Step 4: Run focused tests and full GUI Debug/Release suites.** The final clean GUI Debug and Release suites each passed 111/111.

### Task 5: M4 gate, documentation, and review

**Files:**
- Modify: `ARCHITECTURE.md`, `docs/FORMATS.md`, `docs/QA.md`, `docs/UI.md`, `STATUS.md`, this plan, `docs/adr/0006-m4-self-contained-project-archive.md`

- [x] **Step 1: Run clean core Debug/Release/ASan-UBSan and GUI Debug/Release configure/build/test presets** after the complete implementation. Final clean suites passed 93/93, 93/93, 93/93, 111/111, and 111/111 respectively.
- [x] **Step 2: Verify a saved project after removing the source profile**, inspect archive members and every manifest SHA-256, reopen it, compare frozen scene/settings, resave, and explicitly regenerate from the embedded profile. Covered by `ProjectStoreTests.ReopensAfterTheOriginalProfileDirectoryIsRemoved`.
- [x] **Step 3: Run `git diff --check` and inspect target dependencies**; the Ninja link graph and `otool -L` output for `hw_engine_tests` contain no Qt dependency.
- [x] **Step 4: Review the M4 implementation against the design and Review Focus.** Self-review found no Critical or Important issues; Windows atomic replacement remains code-reviewed but not runtime-tested on this macOS host.
- [x] **Step 5: Update `STATUS.md` with only observed results.** The M4 Roadmap gate is satisfied; M5 remains not started until this status update is complete.

## Current repository facts and assumptions

- `engine::GenerationResult` already owns a `shared_ptr<const Scene>`, diagnostics, and `export_allowed`; M3 exports that committed immutable scene.
- `GenerationSettings` is a Qt-free value type. M4 now provides a shared Qt-free `hwscene` codec and bounded decoder for CLI output and persistence.
- M2's `hwscene` encoder now lives in `hw_application`, preventing project and CLI schema drift.
- `ProfileSnapshot` is parsed from directories and `.hwprofile` ZIPs by `hw_io`; a self-contained project needs a canonical profile serializer plus in-memory archive-entry loading to avoid temporary extraction paths.
- MainWindow now exposes Save/Open actions; it embeds and restores project profiles while retaining bundled profile choices.
- M4 will use the existing pinned libzip/OpenSSL/nlohmann packages; no new external dependency is planned.
- The documented atomic-save behavior must work on Windows as well as POSIX even though this worktree's real build host is macOS arm64; Windows-specific behavior can be code-reviewed but not claimed as runtime-tested unless a Windows run exists.

## Failure and rollback handling

- A project load returns an error and no partially usable snapshot. UI leaves the current document untouched if Open fails.
- A save stages in the destination directory and commits only after archive close, size validation, and flush. Failure deletes the stage and preserves the existing destination.
- Recovery writes never target the current named project. A declined recovery removes only its dedicated recovery file after the user's explicit Discard action.
- If an acceptance test fails, fix the implementation or mark M4 partial. Do not weaken bounds, unknown-field checks, or prior-file-preservation tests.

## Open questions

- No SQLite threshold is needed in M4; defer it until a measured local-catalog query justifies that dependency.
- Page backgrounds/manual overrides/assets are not currently represented in the M3 scene and are deferred until a milestone introduces them.
- Qt packaging/license terms remain a product-owner decision already recorded in `STATUS.md`; M4 does not package Qt.

## Decision log

- 2026-12-04: Use a bounded self-contained ZIP snapshot, embedded canonical profile, frozen scene JSON, and local `QSettings` recent list. This follows `docs/FORMATS.md` and the explicit offline-reopen gate; no SQLite dependency is introduced.
- 2026-12-04: Move the M2 `hwscene` encoder into a Qt-free application codec and add a bounded decoder. This avoids a duplicate implementation of the same public schema and makes persistence testable in the core-only build; the cost is that `hw_cli` depends on the application target.
- 2026-12-04: Treat the M3 Roadmap gate as complete based on all three export actions/output integration tests plus recorded native UI smoke and native SVG save-panel flow. Separate native PDF/PNG Cocoa panel interaction remains a documented residual, not an extra Roadmap gate.
- 2026-12-04: Preserve both the canonical embedded-profile content hash and the hash used by the committed scene. Canonical profile serialization can normalize content, but load/resave must retain the old frozen scene's profile identity until the user explicitly regenerates.

## Progress

- Planning: complete.
- Implementation: Tasks 1–5 complete; M4 acceptance gate passed.
- Validation: final clean core Debug/Release/ASan-UBSan suites each passed 93/93; GUI Debug/Release each passed 111/111 on Apple Clang 21 arm64 macOS 27 with Qt 6.12.0. The offline profile removal, archive members and SHA-256 values, exact frozen-scene preservation, resave, and explicit regeneration are covered by a real-archive integration test.
- Build commands used fresh `dev`, `release`, `sanitize`, `gui-dev`, and `gui-release` presets with `VCPKG_ROOT=/Users/gothscum/.cache/handwriting-studio/vcpkg`; GUI presets also used `HW_QT_ROOT=/Users/gothscum/.cache/handwriting-studio/qt/6.12.0/macos` and `QT_QPA_PLATFORM=offscreen` for CTest.
- M3 residual: native PDF and PNG Cocoa save panels were not individually operated. Their UI buttons and output files passed GUI integration tests and format checks; native SVG save flow was manually exercised.

## Final acceptance

M4 is accepted only after the ROADMAP M4 gate is demonstrated: an embedded-profile project reopens offline with the exact frozen scene/settings, generation is an explicit action, malformed archives fail safely, a failed replacement leaves the previous project readable, recovery uses a separate file and explicit consent, local recent paths work, and all applicable Debug/Release/sanitizer tests pass. Until then, `STATUS.md` must keep M4 partial/in progress and M5 must remain not started.
