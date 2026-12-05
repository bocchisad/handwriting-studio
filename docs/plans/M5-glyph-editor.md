# M5 Glyph Editor Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use `superpowers:executing-plans` to implement this plan task-by-task. Steps use checkbox syntax. Do not commit unless explicitly requested; `AGENTS.md` controls this repository.

**Goal:** Add a native glyph editor that browses coverage, edits vector variants with undo/redo, imports the constrained SVG subset, and saves safe profile revisions without changing frozen project scenes or bundled samples.

**Architecture:** A Qt-free `hw_application::ProfileEditSession` owns a validated draft and checked variant operations. `hw_io` serializes, validates, atomically writes, and returns the canonical immutable profile revision. The Widgets layer supplies a browser, custom-painted glyph canvas, Qt undo commands, dialogs, and main-window/project integration; edits become available to generation only through an explicit Generate action.

**Tech Stack:** C++23, current Qt 6.12.0 Widgets/Gui/Test SDK, existing profile/geometry/SVG/archive adapters, `QUndoStack`, GoogleTest and Qt Test. No new external dependency.

**Spec:** [`docs/superpowers/specs/2026-12-04-m5-glyph-editor-design.md`](../superpowers/specs/2026-12-04-m5-glyph-editor-design.md), [`ROADMAP.md`](../../ROADMAP.md) M5, [`SPEC.md`](../../SPEC.md) FR03/FR08, [`ARCHITECTURE.md`](../../ARCHITECTURE.md).

## Global Constraints

- Keep domain, geometry, profile, Unicode, engine, application, and CLI targets free of Qt types and libraries.
- Keep the canonical source as validated `ProfileSnapshot`/`StyledPath` values; `shared_ptr<const ProfileSnapshot>` remains the generation boundary.
- Only the existing bounded static SVG subset is accepted; unsupported content returns a structured error and is never inserted.
- All geometry stays finite in profile em units and passes `geometry::validate_styled_path` and `profile::validate_snapshot` before a command is committed.
- Bundled sample profiles are read-only and must not be overwritten; user profile writes use bounded same-directory atomic replacement.
- Keep edits local and reversible; no background network, sample rewriting, implicit generation, or detached workers.
- Preserve a project's immutable committed scene when the editor changes the active profile; only Generate replaces it.
- No commit unless the user explicitly requests one.
- Update `STATUS.md` from observed configure/build/test output; M5 acceptance is controlled by `ROADMAP.md`.

## Review Focus

- An empty pending variant or malformed path must not enter a committed profile; tests: `ProfileEditSessionTests.EmptyVariantIsRejectedWithoutChangingTheDraft` and `ProfileEditSessionTests.InvalidPathEditLeavesDraftUnchanged` (Task 1).
- Undo/redo of a completed pen gesture, node drag, property change, add, and remove must restore exact model-unit values without one command per pointer-move event; tests: `WidgetsTests.GlyphCanvasGestureAndNodeEditsUndoAndRedo` (Tasks 3–4).
- Coverage must have an explicit denominator and identify absent target keys as well as present glyph keys with no variants; tests: `WidgetsTests.CoverageTargetShowsAbsentAndVariantlessKeys` (Task 3).
- Unsupported/oversized/malformed SVG must report an error and leave the editor model and saved profile unchanged; tests: `WidgetsTests.SvgImportRejectsUnsupportedAndOverLimitContentWithoutMutation` (Task 5).
- Editing an embedded profile may update the active profile but must not mutate the old committed scene or a bundled source; tests: `WidgetsTests.ProfileEditKeepsCommittedProjectSceneUntilExplicitGeneration` and `ProfileWriterTests.SavingAnEditedSampleLeavesItsSourceBytesUnchanged` (Tasks 2 and 6).

---

### Task 1: Qt-free profile editing session

**Files:**
- Create: `include/hw/application/profile_edit_session.hpp`, `src/application/profile_edit_session.cpp`
- Modify: `CMakeLists.txt`
- Test: `tests/unit/profile_edit_session_tests.cpp`

**Interfaces:**
- Consumes: `profile::ProfileSnapshot`, `profile::GlyphVariant`, `geometry::StyledPath`, and `profile::validate_snapshot`.
- Produces: `ProfileEditSession::begin(shared_ptr<const ProfileSnapshot>) -> Result<ProfileEditSession>`, `draft() -> const ProfileSnapshot&`, `replace_variant(glyph_key, variant_id, value) -> Result<void>`, `add_variant(glyph_key, value) -> Result<void>`, `remove_variant(glyph_key, variant_id) -> Result<void>`, and `next_revision() -> Result<ProfileSnapshot>`.
- Committed variants always have at least one valid styled path. The UI's empty new-variant draft stays outside the session until the first path is drawn. Removing the final variant is allowed and leaves the key as missing coverage.

- [x] **Step 1: Add failing session tests** for replace/add/remove, duplicate IDs, missing keys/IDs, empty variants, invalid path data, snapshot immutability, and revision overflow.
- [x] **Step 2: Run `hw_profile_edit_tests` and observe the missing session API.** The first target build failed on the absent `hw/application/profile_edit_session.hpp` as expected.
- [x] **Step 3: Implement value-owned draft operations** in `ProfileEditSession`; validate a candidate before swapping it into the draft so errors leave the prior draft intact.
- [x] **Step 4: Test revision preparation**: a successful edit yields `base.revision + 1`, keeps profile identity/metrics, and the base `shared_ptr<const ProfileSnapshot>` remains byte/value unchanged.
- [x] **Step 5: Run `ctest --test-dir out/build/dev -R 'ProfileEditSessionTests|ProfileTests' --output-on-failure`.** Focused suite passed 13/13; complete core Debug suite passed 99/99.

### Task 2: Canonical profile revision writer

**Files:**
- Modify: `include/hw/io/profile_loader.hpp`, `src/io/profile_writer.cpp`, `src/io/profile_loader.cpp`, `CMakeLists.txt`
- Test: `tests/integration/profile_writer_tests.cpp`

**Interfaces:**
- Consumes: `serialize_profile_snapshot`, `load_profile_entries`, `write_zip_archive_atomically`, and Task 1's revision candidate.
- Produces: `save_profile_snapshot_atomically(const ProfileSnapshot&, const filesystem::path&, const LoadLimits&) -> Result<shared_ptr<const ProfileSnapshot>>`. It serializes and validates canonical entries, computes the canonical immutable result/hash through `load_profile_entries`, then atomically writes those exact entries; it returns the new snapshot only after the write succeeds.
- Normalize filesystem paths as UTF-8 before calling libzip, matching `src/io/archive.cpp`, so opened/saved Unicode `.hwprofile` paths have consistent behavior.

- [x] **Step 1: Add failing real-archive tests** for save/reopen, revision/hash change, value-equal paths/styles/metrics, unsupported geometry rejection, configured limits, and an output-size failure preserving an existing readable archive.
- [x] **Step 2: Run `hw_profile_writer_tests` and observe the missing atomic profile writer.** The red build reported the absent `save_profile_snapshot_atomically` API.
- [x] **Step 3: Implement the atomic writer** by reusing the canonical serializer, in-memory loader, and bounded archive adapter; do not hand-write another profile schema.
- [x] **Step 4: Add a profile-loader regression test for Unicode `.hwprofile` paths** and normalize libzip path conversion to the existing archive adapter.
- [x] **Step 5: Run `ctest --test-dir out/build/dev -R 'ProfileWriterTests|ProfileLoaderTests|ProjectProfileArchiveTests' --output-on-failure`.** Focused archive/profile suite passed 22/22; full core Debug passed 104/104.

### Task 3: Glyph browser and revision-safe editor shell

**Files:**
- Create: `include/hw/ui/glyph_editor.hpp`, `src/ui/glyph_editor.cpp`
- Modify: `include/hw/ui/main_window.hpp`, `src/ui/main_window.cpp`, `src/app/handwriting_studio_main.cpp`, `CMakeLists.txt`
- Test: `tests/integration/widgets_tests.cpp`

**Interfaces:**
- Extend `ProfileChoice` with optional `source_path` and `read_only` provenance. The app marks both bundled sample profiles read-only; an explicit Open Profile action loads a user `.hwprofile` as writable.
- `GlyphEditorWidget` emits the selected/revised immutable profile through a typed Qt signal; `MainWindow` updates its active profile and source metadata without changing the current `GenerationResult`.
- Add Document and Glyph Editor central tabs; the glyph browser includes profile open/save/save-as, explicit coverage target, glyph filter/list, variant list, and validation state. Add/remove controls arrive with their undoable editing model in Task 4.

- [x] **Step 1: Add failing widget tests** for coverage counts with denominator targets (profile keys, Russian letters, English letters, digits, active document text), an absent key row, a zero-variant key, and profile selection synchronization.
- [x] **Step 2: Run the focused widget test and observe the missing editor/browser.** The red build failed on the absent `hw/ui/glyph_editor.hpp` as expected.
- [x] **Step 3: Implement the Glyph Editor tab and browser** with named/accessibly labeled controls and explicit built-in read-only provenance. Keep existing Document and export controls functional.
- [x] **Step 4: Add failing tests for Open Profile and sample Save As**; verify profile ID/revision/load result and that the bundled source bytes remain unchanged.
- [x] **Step 5: Implement native Open Profile/Save/Save As actions** using the atomic writer; reject a destination matching a read-only bundled source.
- [x] **Step 6: Run `QT_QPA_PLATFORM=offscreen ctest --test-dir out/build/gui-dev -R 'WidgetsTests.Glyph|WidgetsTests.OpenProfileAndSaveAs|WidgetsTests.MainWindowProvidesSampleProfileEditorPreviewAndGenerationControls' --output-on-failure`.** Focused suite passed 4/4; complete GUI Debug suite passed 125/125.

### Task 4: Canvas, metrics, styles, and undoable editing

**Files:**
- Create: `include/hw/ui/glyph_canvas.hpp`, `src/ui/glyph_canvas.cpp`
- Modify: `include/hw/ui/glyph_editor.hpp`, `src/ui/glyph_editor.cpp`, `CMakeLists.txt`
- Test: `tests/unit/glyph_canvas_tests.cpp`, `tests/integration/widgets_tests.cpp`

**Interfaces:**
- Canvas geometry conversion is a pure, testable `GlyphCanvasTransform` mapping em-space points to widget points and back; zoom/pan and pointer-centered wheel zoom use that transform.
- Canvas displays validated paths, baseline/x-height/ascender/descender and advance guides, node/control handles, selection, and validation errors. Pen gestures create one styled path at release; Node mode edits endpoints/control points and creates one command at release.
- `QUndoStack` commands use Task 1 session operations and hold before/after variant values; selection/pan/zoom do not dirty profile content.

- [x] **Step 1: Add failing `GlyphCanvasTransform` tests** for center, scale, inverse round-trip, pan, zoom-at-cursor, and y-down baseline mapping. The first target build failed on the absent `hw/ui/glyph_canvas.hpp` as expected.
- [x] **Step 2: Implement transform and paint-only canvas** for a synthetic variant and metric guides; verify model-unit coordinates appear at their expected canvas locations.
- [x] **Step 3: Add widget tests** for add/remove variant, pen gesture, endpoint/control-point drag, fill/stroke style, active-variant baseline/advance edits, and exact undo/redo behavior.
- [x] **Step 4: Implement one-command-per-completed-gesture undo** with undoable add/remove, freehand polyline drawing, node/control editing, middle-button/Space pan, wheel zoom, fit, style controls, and variant metrics. Invalid session candidates restore the pre-edit canvas value.
- [x] **Step 5: Run `QT_QPA_PLATFORM=offscreen ctest --test-dir out/build/gui-dev -R 'GlyphCanvas|WidgetsTests.Glyph|MissingGlyphVariantIsCommittedOnlyAfterDrawing' --output-on-failure`.** Focused suite passed 12/12; complete GUI Debug suite passed 137/137; complete core Debug suite passed 106/106.

### Task 5: SVG import and keyboard controls

**Files:**
- Modify: `include/hw/ui/glyph_editor.hpp`, `src/ui/glyph_editor.cpp`, `src/ui/glyph_canvas.cpp`
- Test: `tests/integration/widgets_tests.cpp`, `tests/unit/svg_reader_tests.cpp` only if a parser defect is discovered

**Interfaces:**
- Import path consumes `io::read_svg(span<byte>, SvgLimits)` and inserts its validated `StyledPath` values after uniform fit-to-em scaling and centering; parser errors are surfaced unchanged in the editor status panel.
- Bind Ctrl+Z, Ctrl+Shift+Z/Ctrl+Y, add/remove variant, select/pen/pan, and fit to named actions; route undo/redo to the focused editor stack, not the document text editor while the Glyph Editor tab is active.

- [x] **Step 1: Add failing GUI tests** for a valid synthetic SVG import and unsupported, malformed, and over-limit imports that leave the draft unchanged and show structured errors. The initial focused run failed because the SVG import button did not exist.
- [x] **Step 2: Implement the import action** with a bounded read capped at SVG max-bytes + 1, the existing SVG parser, uniform fit-to-em centering, and one undoable profile command.
- [x] **Step 3: Add keyboard tests** for undo/redo focus routing, tool shortcuts, fit, and variant commands.
- [x] **Step 4: Implement named accessible actions and focused undo-stack routing.** Ctrl+Y is added only if distinct from the platform `QKeySequence::Redo`, avoiding a duplicate macOS shortcut.
- [x] **Step 5: Run the focused SVG and keyboard tests.** Focused GUI tests passed 3/3; a valid imported path was undone/redone and saved/reopened at revision +1; rejected content preserved the serialized draft and surfaced the parser message/code unchanged.

### Task 6: Document/generation integration and M5 gate

**Files:**
- Modify: `src/ui/main_window.cpp`, `include/hw/ui/main_window.hpp`, `src/ui/generation_coordinator.cpp`, `docs/UI.md`, `docs/ENGINE.md`, `docs/FORMATS.md`, `docs/QA.md`, `ARCHITECTURE.md`, `STATUS.md`, this plan
- Test: `tests/integration/widgets_tests.cpp`, `tests/integration/project_store_tests.cpp`

**Interfaces:**
- Profile edits update the main window's active immutable profile, but never modify `SceneView::scene_snapshot()` or the committed generation result.
- Explicit Generate consumes the revised profile snapshot. Saving/reopening a `.hwproject` before Generate embeds the current profile while retaining the old frozen scene; loading must not regenerate.
- Saving an editor revision marks its `QUndoStack` clean and updates the profile choice's source path/read-only status only after a successful atomic write.

- [x] **Step 1: Add failing integration tests** that generate a baseline scene, edit variant baseline/advance, verify the existing scene remains exactly unchanged, explicitly regenerate with the same source/seed, and confirm positions/advance differ as expected. `WidgetsTests.ProfileEditKeepsCommittedProjectSceneUntilExplicitGeneration` passed.
- [x] **Step 2: Add failing project tests** that save/reopen after a profile edit without regeneration and compare the frozen scene and embedded edited profile independently. The same integration test saves/reopens a real `.hwproject`, compares serialized frozen scene JSON, verifies the edited embedded profile, then explicitly regenerates.
- [x] **Step 3: Implement profile-change propagation** to generation, project save and recent profile choices; keep generation an explicit action and disable it while the active editor draft is invalid. Failed canonical publication also blocks Generate/project saves until a valid snapshot is published again.
- [x] **Step 4: Verify add/edit/remove, undo/redo, SVG import, profile revision save/reopen, sample-source immutability, invalid/empty profile rejection, and frozen-project stability.** Added regression coverage for the aggregate per-glyph command limit, active baseline and ink bounds, and preserving unedited metric precision.
- [x] **Step 5: Run clean core Debug/Release/ASan-UBSan and GUI Debug/Release configure/build/CTest presets.** Final results: Core 107/107 in each of Debug, Release, and ASan/UBSan; GUI 145/145 in both Debug and Release.
- [x] **Step 6: Inspect `git diff --check` and target dependencies; confirm `hw_domain`, `hw_geometry`, `hw_profile`, `hw_unicode`, and `hw_engine` remain Qt-free.** Whitespace check passed; all five core test executables have no Qt dynamic dependency, and `hw_engine_tests` links the core graph only.
- [ ] **Step 7: Native smoke test editor navigation, drawing, node edits, zoom/pan, Save/Reopen, and profile regeneration.** Not completed: CUA could not start its runtime, the AppKit process had no accessible/active window, and desktop capture was black. A Cocoa-QPA subset passed 14/15 cases; keyboard routing was skipped after native window activation timed out. Tablet input is unverified.
- [x] **Step 8: Review the full M5 change against the design and Review Focus; fix Important/Critical findings test-first, document lower-priority deferrals, then update `STATUS.md`.** The independent final review found no remaining Critical or Important code issues after the aggregate-limit, guide/bounds, precision, and status fixes. The ROADMAP software gate passes; native interactive smoke and tablet input remain recorded limitations.

## Failure and rollback handling

- Invalid/incomplete variants stay in an explicit pending draft and never enter a serializable snapshot. Failed operations leave the session unchanged and show a structured error.
- SVG import parses completely before pushing a command; failure leaves the session unchanged.
- Atomic profile write stages beside the target. A failed write leaves the prior `.hwprofile` readable and does not advance the in-memory base revision or clear undo history.
- Bundled profile paths are read-only; the editor blocks any save destination resolving to the bundled source path.
- A project Open failure leaves the current document and scene untouched. Editing the active profile does not rewrite a frozen scene; Generate remains explicit.
- If a gate fails, keep M5 partial and M6/M7 not started. Do not relax geometry, SVG, archive, or validation limits to obtain green tests.

## Open questions and implementation assumptions

- Coverage target choices are explicit and fixed in the design: current profile keys, Russian letters (66), English letters (52), digits (10), and unique glyph keys from active document text.
- The current schema allows a glyph key with no variants; the UI will expose that as missing coverage and permit undoable removal of its final variant.
- Stroke pressure is not required for M5; no pressure data is invented. Tablet testing is conditional on available hardware.
- Profile source samples remain read-only. The app can open user `.hwprofile` files from the editor; general indexing/search is M8.
- No new external dependency is planned. Windows and other OS behavior remains explicitly unverified unless an appropriate CI run is available.

## Decision log

- 2026-12-04: Use a Qt-free profile edit session, custom-painted canvas, and Qt `QUndoStack` adapters so validated geometry values remain canonical and no second graphics scene becomes authoritative.
- 2026-12-04: Define coverage denominator with an explicit character-set/document-text target because profile snapshots do not store a required glyph inventory.
- 2026-12-04: Carry profile source path/read-only provenance in `ProfileChoice`; built-in samples are never writable. Save revisions through canonical serializer/loader and bounded atomic archive writer.
- 2026-12-04: Keep a project's committed scene frozen while editing; propagate the new profile only to explicit generation and future project snapshots.
- 2026-12-04: Import SVG through a bounded `QFile` read plus the existing strict parser, then apply one uniform em-space transform to paths and stroke widths. Parser messages stay unchanged while error code and source path remain available as status-label properties.
- 2026-12-04: Scope editor shortcuts to the Glyph Editor and use Qt's platform Undo/Redo keys; append Ctrl+Y only when it does not duplicate the platform Redo key.

## Progress

- Planning: M5 design and plan recorded. Tasks 1–6 and review are complete; the manual native smoke in Task 7 is unverified because the current desktop session does not expose an active native window.
- Validation: Task 1 focused 13/13 and full core Debug 99/99; Task 2 focused 22/22 and full core Debug 104/104; Task 3 focused GUI 4/4 and full GUI Debug 125/125; Task 4 focused GUI 12/12, full GUI Debug 137/137, and full core Debug 106/106; Task 5 focused GUI 3/3, full GUI Debug 140/140, and full core Debug 106/106. Final clean matrix after Task 6: core Debug/Release/ASan-UBSan 107/107 each and GUI Debug/Release 145/145 each. Cocoa-QPA selected M5 UI tests: 14 passed, keyboard routing skipped because no native window became active.
- Review: initial design builder check found no blockers; independent final code review found no Critical or Important issues after the aggregate profile limit, active baseline/ink bounds, unedited metric precision, and status documentation were addressed.

## Final acceptance

M5 is accepted only when users can add/edit/remove variants, draw and reshape paths, use undo/redo, inspect explicit coverage targets, import supported SVG with clear rejection of unsafe/invalid input, save/reopen an incremented profile revision, and generate new geometry from edited baseline/advance values while the old scene/project and bundled samples remain unchanged. Empty variants and invalid paths must be rejected. Required clean core Debug/Release/ASan-UBSan and GUI Debug/Release suites must pass, and `STATUS.md` must record native/tablet smoke limits. The ROADMAP software acceptance gate passed; the separate native-interaction smoke in Task 7 remains unverified and is listed as a limit. Do not start M6 or M7 until all M5 acceptance criteria pass.
