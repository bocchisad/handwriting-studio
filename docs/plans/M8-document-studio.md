# M8 Document Studio Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Complete document appearance and physical-size controls, RU/EN selection, accessible desktop actions, 100-page handling, and CLI export without duplicating the generation or rendering pipeline.

**Architecture:** Keep appearance in a Qt-free application value persisted in `.hwproject` v2, and adapt it to the existing shared Qt renderer. Add a Qt-backed CLI adapter only to GUI-enabled builds; the core CLI remains Qt-free.

**Tech Stack:** C++23, Qt 6.12.0 Core/Gui/Widgets, CMake, Ninja, vcpkg, GoogleTest, existing project/archive and renderer targets.

**Spec:** `docs/superpowers/specs/2026-12-04-m8-document-studio-design.md`, `ROADMAP.md` M8, `SPEC.md` FR05/FR06/FR10/FR12/FR13/FR14.

## Global Constraints

- C++23; GUI work uses Qt 6.12.0; dependency baseline remains pinned.
- Keep domain, geometry, engine, project storage, and core CLI Qt-free.
- Use the same materialized scene for preview and export; do not parse SVG in render loops.
- Keep source profile samples immutable and keep generated-artwork disclosure visible.
- No network access in runtime or tests; all new examples and tests use synthetic content.
- Preserve strict project validation, atomic output, cancellation, and bounded resource limits.
- Do not add SQLite without a measured catalog benchmark that demonstrates a need.

## Review Focus

- Legacy `.hwproject` v1 without appearance — loads as white/blank; project-store migration test.
- Unknown style, malformed color, and non-finite dimensions — rejected without changing the open project; format/UI validation tests.
- A pattern export canceled after earlier pages — pre-existing destination remains intact; renderer cancellation test.
- CLI output already exists or an output sequence collides — refuses unless `--force`; CLI filesystem tests.
- A 100-page document or 101-page request — export completes at 100 and the configured limit rejects overflow; engine/render tests.
- Long RU and EN labels at device scale factors 1.0, 1.25, 1.5, and 2.0 — controls remain reachable without clipping; GUI geometry tests.
- CLI export without a display and without network — same PDF/SVG/PNG pipeline runs with Qt's offscreen platform; CLI integration and source/dependency audit.

---

## File Map

- Create `include/hw/application/document_appearance.hpp`, `src/application/document_appearance.cpp`: Qt-free appearance value and validation/serialization-facing enum names.
- Modify `include/hw/application/project_store.hpp`, `src/application/project_store.cpp`, `tests/integration/project_store_tests.cpp`, `docs/FORMATS.md`: project v2 round-trip and v1 migration.
- Modify `include/hw/render/renderer.hpp`, `src/rendering/renderer.cpp`, `tests/unit/render_tests.cpp`: shared background painter and export progress.
- Modify `include/hw/ui/main_window.hpp`, `src/ui/main_window.cpp`, `src/ui/glyph_editor.cpp`, `src/ui/ligature_editor.cpp`, `src/ui/scan_import_dialog.cpp`; create `include/hw/ui/localization.hpp`, `src/ui/localization.cpp`: custom page dimensions, appearance controls, language setting, shortcuts, labels.
- Modify `tests/integration/widgets_tests.cpp`, `CMakeLists.txt`: UI acceptance and scale-factor invocations.
- Create `include/hw/cli/export.hpp`, `src/cli/export_qt.cpp`, `tests/integration/export_cli_tests.cpp`; modify `src/app/hwcli_main.cpp`, `CMakeLists.txt`: Qt-backed CLI command and tests.
- Modify `ARCHITECTURE.md`, `docs/UI.md`, `docs/ENGINE.md`, `docs/QA.md`, `README.md`, `PLANS.md`, `STATUS.md`; add ADR 0009.

## Ordered Tasks

### Task 1: Appearance value and project format v2

**Interfaces:** `application::PageBackgroundStyle { blank, ruled, grid }`; `application::DocumentAppearance { style, page_color }`; append `appearance` to `ProjectSnapshot` with white/blank default. The parser accepts an RGBA page color and rejects malformed hex, unknown style, non-finite input, and unknown fields.

- [x] Add `ProjectStoreTests.AppearanceRoundTripsInProjectV2` asserting style and RGBA survive save/load.
- [x] Add `ProjectStoreTests.LegacyProjectV1DefaultsToWhiteBlankAppearance` by mutating a generated archive manifest and asserting v1 read behavior.
- [x] Add rejection tests for unknown style, malformed color, and unknown appearance members; verify existing strict unknown-field behavior remains.
- [x] Run `cmake --build --preset dev --target hw_project_store_tests` and focused `ctest --preset dev -R ProjectStoreTests`; the round-trip test failed on v1 output and lost appearance before implementation, then all 15 project-store tests passed.
- [x] Implement the Qt-free appearance type and project version 2 writer/reader, keeping the v1 reader path.
- [x] Update `.hwproject` format documentation and run focused project-store tests again.

### Task 2: Shared background rendering and bounded progress

**Interfaces:** `RenderOptions` carries `application::DocumentAppearance`; `ExportProgressCallback` receives `(completed_pages, total_pages)`; append an optional callback parameter to `export_pdf`.

- [x] Add `RenderTests.PatternedBackgroundsMatchPageColorInSvgAndRaster` for blank, ruled, grid, base color, and disclosure retention.
- [x] Add `RenderTests.PdfExportsHundredPagesAndReportsBoundedProgress` asserting exactly 100 completed callbacks and a readable PDF header.
- [x] Add `RenderTests.CancelledHundredPagePdfPreservesExistingDestination` canceling after a reported page and comparing existing file bytes.
- [x] Run focused `hw_render_tests`; the patterned-background, progress, and cancellation assertions exposed the missing renderer behavior before implementation.
- [x] Paint background fill and bounded 5 mm grid / 8 mm ruled lines behind paths in the shared painter and SVG serializer; derive a contrasting line color from page luminance.
- [x] Add renderer progress only after each completed PDF page; preserve cancellation checks and QSaveFile rollback.
- [x] Run `cmake --build --preset gui-dev --target hw_render_tests` and `ctest --preset gui-dev -R RenderTests`; all 9 render tests passed during Task 2 implementation.

### Task 3: Custom dimensions and appearance controls

**Interfaces:** `MainWindow` exposes test-named controls `pageWidthMm`, `pageHeightMm`, `pageBackgroundStyle`, and `pageBackgroundColorButton`; custom is an explicit page-size selection. Project save/recovery includes `DocumentAppearance`.

- [x] Add widget tests for page presets, custom 180 × 250 mm settings, and invalid below-minimum values.
- [x] Add UI save/reopen tests proving page size and appearance persist together, including autosave recovery.
- [x] Verify the tests fail against the existing UI with no custom controls or appearance persistence.
- [x] Implement custom width and height spin boxes using the engine's accepted 20–5000 mm range, preset selection, pattern selector, color dialog, and project restoration.
- [x] Update preview `RenderOptions` immediately when appearance controls change; preserve existing ink-color behavior.
- [x] Run focused GUI widget and project-store tests in `gui-dev` and `scan-gui-dev`; custom appearance persistence passed in both and all 15 project-store tests passed in scan-GUI Debug.

### Task 4: RU/EN choice, shortcuts, accessibility, and layout

**Interfaces:** `UiLanguage { english, russian }`; `current_ui_language()` reads the persisted preference or system default once per process; `set_ui_language_preference(UiLanguage)` persists it; shared `ui_text(context, english, russian)` is used across desktop/editor/scan dialogs.

- [x] Add tests for persisted RU/EN choice, RU/EN action checked state, and the restart notice.
- [x] Add tests for standard Open/Save/Undo/Redo/Quit shortcuts and Generate/Export/Variation shortcuts.
- [x] Add accessibility-name checks for page controls, background controls, generation/export/cancel, source text, and visible status/progress.
- [x] Add a geometry test that checks primary controls and dock contents remain inside their visible parent bounds at supported scale factors 1.0, 1.25, 1.5, and 2.0; launch that test via eight CTest environment entries using `QT_SCALE_FACTOR` and language.
- [x] Implement the preference menu and apply the same locale helper everywhere; add explicit shortcuts and missing accessible names.
- [x] Build and run GUI scale/layout tests with `gui-dev`; the full widget plus scale suite passed 42/42. It first exposed a duplicate Ctrl+Z scope and an English-only assertion; both were fixed. Scan-GUI Debug then passed the 18 focused M8 export/widget/scale cases.

### Task 5: CLI export through the shared renderer

**Interfaces:** `run_export_command(args, output, errors, stop_token, progress_callback)` accepts `hwcli export <profile> --text <utf8> --seed <uint64> --format pdf|svg|png --output <path> [--page <1-based>] [--dpi <72..600>] [--background blank|ruled|grid] [--background-color #RRGGBBAA] [--force]`. PDF exports every page; SVG/PNG require one valid page selection. Existing files are refused unless `--force` is set.

- [x] Add CLI tests for deterministic scene/disclosure, multi-page PDF page count/progress, SVG/PNG single-page dimensions, bad flags, missing glyph, bounds including a 101-page request, and overwrite refusal/force.
- [x] Add a cancellation test whose progress callback requests stop after a completed page; assert cancellation status and preserved pre-existing PDF bytes. It exposed and verified a fix for output-reservation cleanup when `--force` is set.
- [x] Verify the core-only CLI has no Qt export adapter; its `export` verb reports that a GUI-enabled build is required.
- [x] Add `hw_cli_export_qt` only within `HW_BUILD_GUI`; make `hwcli_main` construct a headless `QGuiApplication` only for the `export` verb and retain core-only command dispatch otherwise.
- [x] Implement strict parsing and progress to stderr; install cooperative SIGINT/SIGTERM cancellation in the executable without detached work or network calls.
- [x] Build and run `hw_cli_export_tests` in `gui-dev` and `scan-gui-dev`; both passed 6/6. The core-only `hwcli` built in `dev`, and validate/generate remained available.

### Task 6: M8 acceptance, documentation, and gate review

- [x] Run a fresh 100-page PDF export and confirm the 100 callbacks and final output dimensions/page count from renderer evidence. A local GUI-enabled CLI smoke with `QT_QPA_PLATFORM` unset produced a 327,810-byte PDF with 100 A4 MediaBoxes and progress from 1/100 to 100/100.
- [x] Run all nine clean configure/build/CTest presets: `dev`, `release`, `sanitize`, `gui-dev`, `gui-release`, `scan-dev`, `scan-release`, `scan-gui-dev`, `scan-gui-release`.
- [x] Run `git diff --check`, changed-file whitespace validation, CMake/JSON/YAML validation, `actionlint`, and source/link dependency audit. The runtime/test source has no network API; core-only `hwcli` and `hw_engine_tests` link no Qt/OpenCV, and the default `dev` cache does not discover OpenCV.
- [x] Update README, architecture/UI/engine docs, QA matrix, PLANS, and STATUS with exact test totals, environment, issues, and unsupported/unverified behavior.
- [x] Close M8: each ROADMAP gate is evidenced by the final nine-preset matrix and CLI smoke, the offline/source audit passed, and independent review findings were fixed and re-reviewed with no Critical or Important issue remaining.

## Validation Commands

```sh
export VCPKG_ROOT="$HOME/.cache/handwriting-studio/vcpkg"
export HW_QT_ROOT="$HOME/.cache/handwriting-studio/qt/6.12.0/macos"
cmake --build --preset dev --target hw_project_store_tests hwcli
ctest --preset dev -R ProjectStoreTests
cmake --build --preset gui-dev --target hw_render_tests hw_widgets_tests hw_cli_export_tests
ctest --preset gui-dev -R 'RenderTests|WidgetsTests|ExportCliTests'
for preset in dev release sanitize gui-dev gui-release scan-dev scan-release scan-gui-dev scan-gui-release; do
  cmake --fresh --preset "$preset"
  cmake --build --preset "$preset" --parallel 4
  ctest --preset "$preset"
done
```

Expected result: all focused and full suites pass with no skipped/not-run tests; `hwcli export` succeeds without a display using the same shared renderer; core `hwcli` remains buildable without Qt; no hidden network path exists.

## Failure and Rollback

- A project appearance parse/validation failure must fail the load before mutating the current document; v1 remains default white/blank.
- PDF writes remain atomic. Cancellation or render failure preserves an existing destination. CLI refuses overwrite unless `--force` was explicit.
- If custom dimensions or layout controls clip at a supported scaling factor, fix layout or document the actual supported range before closing the gate.
- If a full matrix or offline audit fails, record exact failure and leave M8 partial; do not start M9.

## Open Questions

None blocking. The documented calls use the current project architecture and existing user authorization.

## Decision Log

- Appearance belongs to project/application metadata, not engine generation settings.
- `.hwproject` writer advances to v2; reader preserves v1 compatibility.
- Qt CLI export is optional at the build level and shares `hw_render_qt`.
- Language takes effect on next launch to keep the active window coherent.
- Search/recent stay filesystem/settings-backed until a catalog benchmark justifies SQLite.

## Progress

| State | Evidence |
|---|---|
| Complete — Task 1 | `hw_project_store_tests` passed all 15 `ProjectStoreTests`; project v2 appearance round-trip, strict validation, and v1 white/blank migration are covered. |
| Complete — Task 2 | `hw_render_tests` passed all 9 renderer tests for background styles/colors, SVG/raster agreement, 100-page PDF progress, and atomic cancellation. |
| Complete — Task 3 | `ProjectStoreTests` passed 15/15 in `scan-gui-dev`; `WidgetsTests.CustomPageSizeAndBackgroundAppearancePersistWithProject` passed in GUI and scan-GUI builds. The UI covers presets, custom 180×250 mm, validation, save/reopen, and recovery appearance. |
| Complete — Task 4 | `ctest --preset gui-dev -R 'WidgetsTests|WidgetsLayoutScale_'` passed 42/42; scan-GUI Debug passed 18 focused M8 UI/export/scale cases. Coverage includes RU/EN preference, shortcuts, accessible names, 1280×820 bounds, and all 8 language/scale combinations. |
| Complete — Task 5 | `ExportCliTests` passed 6/6 in `gui-dev` and `scan-gui-dev`; manual headless SVG export succeeded with no `QT_QPA_PLATFORM`, and SIGTERM smoke returned 130 while preserving the previous PDF. Core-only `dev` `hwcli` built and validate/generate succeeded. |
| Complete — Task 6 | All nine clean configure/build/CTest presets and the final CLI/dependency/offline audits pass. The fresh 100-page smoke produced 100 A4 pages and 100 progress events. Documentation records the resolved GUI test recovery-state leak, review findings and fixes, and platform limitations. Independent re-review found no remaining Critical or Important issue; M8 is accepted. |

## Final Acceptance

Complete. M8 passes every ROADMAP acceptance item and this plan's validation. M9 may now start.
