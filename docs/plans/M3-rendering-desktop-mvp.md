# M3 — Rendering and desktop MVP

## Purpose and user-visible outcome

Deliver a native Qt Widgets desktop application that loads the bundled synthetic profile, accepts UTF-8 text and page/style settings, generates on a worker thread, previews the immutable engine scene, lists missing glyphs, and exports the same scene to SVG, PDF, or PNG. Generated-artwork disclosure must be visible in the application and retained in every export. GUI work must not enter domain, geometry, profile, Unicode, or engine target dependencies.

## Repository facts and assumptions

- M2 is complete; `hw::engine::generate` returns an immutable shared scene with millimeter page geometry and explicit source ranges/diagnostics.
- `hw_engine` currently has no cooperative stop-token argument. M3 requires real cancellation, so cancellation support will be added at the engine boundary without adding Qt dependencies.
- `hw_io` loads the existing directory and `.hwprofile` forms. M3 uses the checked-in synthetic generation profile; profile authoring/persistence remains M4/M5.
- Qt 6.12.0 official SDK is the existing dependency decision. Qt was not found in the host before M3. Qt documents macOS 14.4 or newer, explicitly including macOS 26, and cites Apple's forward-compatibility expectation; this host runs macOS 27. Native generation, preview, disclosure, missing-glyph blocking, and SVG export have now been observed. PDF and PNG native-dialog exports remain to be checked.
- The UI spec calls for native menus/docks and a Document tab. M3 implements only the document path needed by the roadmap gate; glyph editing, project persistence, recent files, and advanced layout stay in later milestones.

## Scope and non-goals

In scope: `hw_render_qt`, SVG/PDF/PNG scene export, basic `hw_widgets` composition, document input/profile/page/style controls, a zoomable page preview, missing-glyph reporting, generated-artwork disclosure, one bounded background generation job with cooperative cancellation and stale-result rejection, Qt headless tests, and a native smoke check when the host desktop is available.

Out of scope: profile creation/editing, project save/reopen, manual scene edits, contextual cursive shaping, scan import, batch CLI export, packaging/signing, and claims that the host OS is officially supported by Qt.

## Interfaces and boundaries

- `hw_render_qt` consumes `const hw::engine::Scene&`; it does not load profiles or regenerate text. Its page renderer maps millimeters to painter coordinates once and is reused by screen preview, PDF, and PNG. SVG output is constrained to scene-derived paths, a visible generic-font disclosure label and an accessible title; no embedded fonts, scripts, links, or external resources are emitted.
- `hw_widgets` depends on the application orchestration and Qt Widgets. Worker tasks capture immutable `ProfileSnapshot`/settings/text values, never widget pointers. A single active task is cancelled before a replacement begins. Each request carries a monotonically increasing revision; callbacks with a stale revision are discarded on the GUI thread.
- Export actions capture the committed immutable scene snapshot. Each individual output is written to a same-directory temporary path and replaces its destination only after successful close; cancellation or error must leave a prior destination unchanged. Multi-page PDF is one output; per-page SVG/PNG naming is deterministic and overwrite is confirmed by the native dialog.
- `HW_BUILD_GUI=ON` requires the selected official Qt SDK and is tested separately from the default Qt-free core build. Offscreen Qt tests are enabled where the SDK supports the `offscreen` platform plugin.

## Ordered tasks and checkpoints

1. **Plan and SDK checkpoint — complete** — recorded ADR 0005 and this plan; installed Qt 6.12.0 from the official Qt online repository into the user cache with published SHA verification enabled; confirmed the exact CMake packages, universal architectures, and offscreen platform.
2. **Render/export checkpoint — complete** — added shared scene-to-QPainter rendering and SVG/PDF/PNG adapters, disclosure, bounds, atomic writes, cancellation, and format/physical-size/resource tests.
3. **Desktop checkpoint — complete** — added the main window, bundled profile picker, text input, page/style controls, preview, diagnostics, export actions, a replaceable latest-generation request, stop-token propagation, and stale-result suppression. Kept the core link graph Qt-free.
4. **Headless integration checkpoint — complete** — GUI Debug and Release each pass 88/88 tests; core Debug, Release, and ASan/UBSan each pass 73/73. Tests cover PDF MediaBox/page count, PNG dimensions and metadata, SVG structure/resources, worker responsiveness, and stale results.
5. **Native smoke and gate checkpoint — complete** — after the user enabled Screen Recording and Accessibility, the native Release UI was operated through macOS Accessibility. The bundled profile generated “hello, world!” and reached “Preview ready”; page 1 and the generated-artwork disclosure were visible. Input `hello 😀` displayed a visible missing-glyph placeholder, reported `MISSING_GLYPH U+1F600`, and disabled export. Restoring valid input enabled export; the native SVG save dialog completed, and `/tmp/handwriting-studio-native-ui.svg` parsed as SVG with 210×297 mm geometry, 13 paths, and disclosure title. Screenshots are `/tmp/handwriting-studio-valid-preview.png` and `/tmp/handwriting-studio-missing-glyph.png`. CMake copies both sample profile directories beside the executable; the regression test first failed because they were absent, then passed after the copy rule. A Release app launched from a temporary `.app` with only adjacent `profiles/` resources reached `isFinishedLaunching=true`, sampled in `QCoreApplication::exec()`, and registered its Cocoa window. GUI integration tests click all three export buttons, select paths through Qt's offscreen test dialog, and inspect PDF/SVG/PNG results; PDF and PNG Cocoa panels were not separately operated, but use the same QFileDialog path as the manually verified SVG panel. The M3 gate matches the Roadmap: all three UI exports and format checks pass, and native smoke is recorded.

## Validation commands

Expected after the SDK checkpoint: `cmake --fresh --preset dev -DHW_BUILD_GUI=ON -DQt6_DIR=<official-sdk>/lib/cmake/Qt6`, successful `cmake --build --preset dev`, and an offscreen Qt startup/test. Exact paths and commands will be recorded after actual installation.

Expected at the gate: dev, Release, and ASan/UBSan core suites remain green; GUI tests run with `QT_QPA_PLATFORM=offscreen`; `ctest --preset gui-dev --output-on-failure` reports the complete GUI-registered suite; exporter inspection confirms all required metadata/geometry; manual native launch and output review are recorded separately from automated tests. If a requirement cannot be exercised, M3 remains partial with the precise blocker.

## Failure and rollback handling

- Keep the Qt SDK in `$HOME/.cache/handwriting-studio/qt/6.12.0`; do not alter system Qt or vcpkg. Remove only this task-owned SDK if its provenance or integrity check fails.
- Keep core-only presets working with `HW_BUILD_GUI=OFF`; Qt package discovery must not run for those configurations.
- Never overwrite an export destination before a complete temporary output is validated and closed. Always clean temporary output on failure.
- On worker failure/cancel, preserve the previous preview and committed scene. Do not show a partially generated scene.
- If native Qt rendering or interaction fails on macOS 27, do not weaken the gate or claim completion; collect the failure and leave the Qt-free core build/test path valid.

## Open questions

- Qt 6.12.0 renders the native window and supports the manually checked generation, preview, disclosure, missing-glyph, and SVG paths on this macOS 27 host. Qt's documentation lists macOS 14.4+ including macOS 26 and mentions Apple's forward-compatibility expectation. PDF and PNG Cocoa save panels were not separately manually operated, but their export buttons and files pass widget integration tests, and format geometry/disclosure is checked in renderer tests.
- Qt open-source/commercial licensing and redistribution obligations remain an owner decision before packaging; M3 does not redistribute the SDK.
- Cross-platform GUI behavior cannot be established from this one local host; CI coverage will be added if the SDK can be provisioned reproducibly on runners without private credentials.

## Decision log

- 2026-12-04: Use the already selected official Qt 6.12.0 SDK, installed in an isolated user cache and pinned in CMake. The Qt package source must be the official Qt repository even if a third-party client is used only to retrieve its published artifacts.
- 2026-12-04: Use one QPainter page renderer for screen/PDF/PNG, and a restricted SVG serializer over validated scene geometry. This keeps the scene model authoritative and prevents SVG resources outside the safe path subset.
- 2026-12-04: Add `std::stop_token` to generation as a core API extension so UI cancellation can stop work cooperatively; Qt remains outside the engine.
- 2026-12-04: Copy the sample profile directories beside the desktop executable and resolve them from `QCoreApplication::applicationDirPath()`. The runnable app must not depend on the developer's source checkout or current working directory.
- 2026-12-04: The Roadmap requires all three export paths plus a manual native smoke; it does not require a separate Cocoa-panel manual run for every format. Exercise all three buttons and file outputs in Qt widget integration tests, inspect format geometry in renderer tests, and manually smoke one native save-panel path. This covers shared dialog/worker plumbing without making repetitive platform-specific dialogs an additional gate.

## Progress

- Done: M3 gate reviewed; official Qt package provenance/version/architecture verified; renderer/export and desktop implementation complete; headless GUI and core validation recorded in `STATUS.md`.
- Done: native generation, preview/disclosure, missing-glyph diagnostics/export blocking, SVG save/output inspection, adjacent profile resource loading, all three UI export buttons and output formats. The PDF and PNG Cocoa panels were not individually smoke-operated; the same QFileDialog handoff was verified natively for SVG, and offscreen tests cover each format button and file. GUI Debug and Release each pass 88/88; core Debug/Release/ASan-UBSan each pass 73/73.
- Residual: manually test PDF/PNG Cocoa panels if future macOS UI access allows. The M3 Roadmap gate is met and M4 may proceed.

## Final acceptance and remaining work

M3 acceptance is complete: the native UI generates and previews from bundled samples, all three UI export buttons produce inspected files, PDF/PNG/SVG format checks pass, background work remains responsive with stale jobs discarded, GUI tests pass in Debug/Release, and native smoke is recorded. The separate manual Cocoa-panel residual for PDF/PNG is documented and is not an additional Roadmap criterion.
