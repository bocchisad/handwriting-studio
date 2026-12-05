# Roadmap and milestone gates

Implement in order. Each milestone must leave a buildable repository, tests, documentation and STATUS.md evidence. A milestone is not complete merely because files exist. P0 = M0–M4; v1 = M0–M9. No invented test results or deadlines.

| ID | Deliverable | Dependencies | Gate |
|---|---|---|---|
| M0 | Foundation | none | clean configure/build/CTest, dependency ADR, CI baseline |
| M1 | Profile and geometry | M0 | synthetic profile load, validation and geometry tests |
| M2 | Core generation | M1 | deterministic multi-line scene and diagnostics |
| M3 | Rendering and desktop MVP | M2 | working UI + preview + SVG/PDF/PNG |
| M4 | Project storage | M3 | offline reopen, atomic save/recovery |
| M5 | Glyph editor | M4 | editable samples and undo/redo |
| M6 | Artistic cursive typography | M5 | context/ligature support and visual QA |
| M7 | Scan import | M5 | reviewed import of generated templates |
| M8 | Document polish and CLI | M6,M7 | usability and batch export |
| M9 | Release hardening | M8 | packages, safety, performance, docs |

## M0 — Foundation
Tasks: inspect host; choose tested C++23 compiler, Qt 6 version and acquisition path, vcpkg baseline, CMake/Ninja; record ADRs for SVG parser, Unicode library, archive library, license. Add root CMakeLists, presets (dev, release, sanitize if supported), vcpkg manifest, `.gitignore`, formatting config, minimal target(s), test harness, CI build. No invented version hashes. Do not install privileged software without permission.
Acceptance: from clean build directory run configure/build/ctest; one real test runs; dependency graph respects architecture; CI config validates; status records actual environment. If Qt missing, core-only preset may pass while GUI remains explicitly blocked.

## M1 — Profile and geometry
Tasks: result/errors, canonical path model, bounds, transform, metrics; safe SVG subset parser/adapter; UTF-8/NFC, profile loader, limit checks, immutable snapshot; synthetic fixtures; CLI profile validation command.
Acceptance: sample profile loads; malformed XML, invalid geometry, duplicate IDs, traversal and oversized resources rejected; baseline and physical unit tests pass; source files unchanged; test unsupported SVG with explicit diagnostic. Domain/geometry test target links no Qt.

## M2 — Core generation
Tasks: tokenize text with whitespace, missing-glyph diagnostics, authored variant selection, explicit seed/version, bounded artistic transforms, measured word wrap, pages, scene model. Add `hwcli generate` producing scene JSON for tests. Fixture extends alphabet enough for synthetic sentences.
Acceptance: empty text, punctuation, CRLF, multiple pages and missing glyph cases pass; same seed reproduces scene; different seed can produce alternate artistic layout when variants permit; invalid settings fail; no silent omissions or out-of-page ink without diagnostic; engine benchmarks record actual baseline.

## M3 — Desktop MVP and export
Tasks: Qt main window, profile picker, input editor, preview scroll/zoom, page settings, style controls, missing glyph list, background job/cancellation, SVG/PDF/PNG exporters with generated artwork disclosure. Shared scene rendering and export.
Acceptance: create profile or use sample, input text, generate, preview, export all three; PDF page dimensions/page count checked; PNG dimensions checked at 300 DPI; SVG contains paths and no external links; UI stays responsive with slow job, stale result ignored; test headless where feasible and manually smoke test.

## M4 — Persistent projects
Tasks: `.hwproject` snapshot, atomic replace, autosave with separate recovery file, schema validation, project revision, local recent projects. SQLite index only if needed now; otherwise filesystem catalog, document deferral.
Acceptance: reopen after external profile is renamed/deleted; preserve frozen scene and settings; explicit regeneration; malformed archive handled; simulated write failure leaves prior file readable; recovery does not overwrite original without consent. Tag MVP only after M0–M4 pass.

## M5 — Glyph editor
Tasks: library browser, coverage/missing indicator, per-character variants, canvas drawing, metrics guides, pan/zoom, nodes, stroke/outline styles, Qt undo stack, profile revisions, import SVG with errors, keyboard controls.
Acceptance: add/edit/remove variant, undo/redo, save/reopen, no corruption of original sample; baseline and advance changes reflected in new generation; previously saved project stable. Test empty variant and invalid path; smoke test tablet when hardware available.

## M6 — Artistic cursive layout
Tasks: initial/medial/final/isolated categories, user-authored ligature sequences, optional join anchors for creative lettering, bounded deformation and profile presets. Maintain discrete fallback. Manual scene adjustments with undo and persistent IDs.
Acceptance: no join across whitespace/line boundary; unsupported combination remains discrete; original SVG preserved; verify ligature selection, source range mapping, closure and geometry invariants; visual comparison with synthetic artwork; export disclosure retained.

## M7 — Template scan import
Tasks: template generator with unique template ID and registration marks, printed layout and manifest, OpenCV perspective/segmentation, approved vectorizer, review screen, import transaction. No general handwritten OCR. Separate stroke and filled outline types.
Acceptance: synthetic rotated/perspective image recovers intended cells; default crop excludes printed key/ID labels; cropped/unknown template rejected or manual mapping required; no overwrite without consent; batch failure, aggregate-command-limit rejection, or cancellation preserves the profile; review and import result reproducible with fixtures. Registration and bounded file reads stay off the GUI thread. Document limits and license of vectorizer.

## M8 — Document Studio polish
Tasks: page backgrounds, mm controls, presets, localization, recent files and search, keyboard shortcuts, accessibility, CLI export, 100-page handling, progress/cancel. Implement SQLite index if catalog benchmark supports it.
Acceptance: ru/en interface switch; no clipping at supported scaling; keyboard access to primary actions; CLI uses same scene pipeline; multi-page export and cancellation tested; no hidden network dependencies.

## M9 — Release hardening
Tasks: fuzz/property tests, sanitizers, dependency/SBOM notices, packaging, performance profiles, user docs, backups and clean-machine smoke test. CI on Windows, Linux and macOS where runners available. No auto-update or plugin ABI by default.
Acceptance: QA release checklist complete; no critical known data loss/security defects; documented benchmark environment and results; runnable package on each claimed supported OS; clearly state untested targets; user licensing approval before distribution.
