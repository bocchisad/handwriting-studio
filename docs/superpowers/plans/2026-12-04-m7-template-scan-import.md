# M7 template scan import implementation plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Generate registered glyph sheets, rectify scanned pages, vectorize reviewed cells as strokes or outlines, and atomically import the accepted batch into an editable profile.

**Architecture:** Add a Qt-free `hw_import` target behind `HW_ENABLE_SCAN_IMPORT`, with versioned template data owned by `hw_io`, OpenCV restricted to image registration and vectorization, and a transactional `hw_application::ScanImportSession`. Qt Widgets provides template creation, scan review and explicit profile conflict handling.

**Tech Stack:** C++23, CMake/Ninja, vcpkg, OpenCV 4.14.0 (core/imgproc/imgcodecs/objdetect; Apache-2.0), Qt 6.12 Widgets, GoogleTest, existing profile/geometry/archive APIs.

**Spec:** `docs/superpowers/specs/2026-12-04-m7-template-scan-import-design.md`

## Global Constraints

- `HW_ENABLE_SCAN_IMPORT` remains OFF by default; an ordinary core-only build must not discover or link OpenCV.
- Use the pinned vcpkg baseline; it resolves `opencv4` to 4.14.0. Do not install or resolve an unpinned OpenCV release.
- Scan input is PNG, JPEG, or TIFF; reject unsupported/malformed input before expensive work.
- Initial bounds: 32 MiB encoded image, 64 MiB encoded batch, 50 megapixels decoded per image, 150 megapixels aggregate source-plus-rectified raster storage, 512 cells per template, 1,000,000 pixels per crop, 250,000 path commands per imported batch, and the existing 50,000-command per-glyph limit.
- `hw_import`, `hw_application`, and profile/geometry models contain no Qt types; OpenCV stays behind `hw_import`.
- No OCR, cloud/network processing, model downloads, telemetry, automatic overwrite, or partial profile commits.
- Every imported cell is reviewed; missing pages are reported, while all selected cells across supplied pages commit together or none do.
- New variants append by default. Replacing an existing variant requires selecting that one variant and explicit consent.
- Use synthetic, deterministic image fixtures. Do not represent imported creative artwork as a physical handwriting or identity claim.

## Review Focus

- Encoded image bombs and unsupported formats: enforce per-file, aggregate-batch, and decoded-pixel limits before allocation in `scan_registration_tests`.
- Missing, duplicate, reordered, mismatched, or cropped pages: cover marker/QR/page-index failures in `scan_registration_tests`; ensure the default crop uses `em_rect_mm` and excludes printed keys/IDs.
- Perspective, rotation, mirror, and changed profile metrics: verify page-to-template geometry and current target scaling in `scan_registration_tests` and `scan_import_session_tests`.
- Blank, noisy, connected, and hole-bearing marks in both vector modes: pin blank classification, skeleton paths, contour hierarchy, and deterministic output in `scan_vectorizer_tests`.
- Existing-key collisions, aggregate path-command limits and one invalid candidate in a batch: prove no replacement without consent, bounded aggregate geometry, one-draft staging, and unchanged profile revision/hash on failure in `scan_import_session_tests`.

---

## File Map

- `include/hw/io/template_manifest.hpp`, `src/io/template_manifest.cpp`: versioned template data and bounded JSON file I/O.
- `include/hw/import/template_generator.hpp`, `src/import/template_generator.cpp`: deterministic page/cell layout from a profile and validated key list.
- `include/hw/import/template_symbols.hpp`, `src/import/template_symbols.cpp`: OpenCV QR/ArUco module matrices returned as Qt-free binary-pattern data for vector PDF drawing.
- `include/hw/import/scan_import.hpp`, `src/import/scan_import.cpp`, `src/import/scan_vectorizer.cpp`: bounded image decode, QR/ArUco registration, perspective rectification, cell crops, and the two vectorization modes.
- `include/hw/application/scan_import_session.hpp`, `src/application/scan_import_session.cpp`: all-or-nothing profile edit transaction and source-to-target metric mapping.
- `include/hw/ui/template_sheet_renderer.hpp`, `src/ui/template_sheet_renderer.cpp`: print PDF from the shared manifest/model.
- `include/hw/ui/scan_import_dialog.hpp`, `src/ui/scan_import_dialog.cpp`: template creation, multi-image selection, page/cell review, retry/skip and conflict consent.
- `CMakeLists.txt`, `CMakePresets.json`, `vcpkg.json`, `.github/workflows/ci.yml`: opt-in dependency, targets, scan-enabled presets, and CI coverage.
- `tests/unit/template_manifest_tests.cpp`, `tests/unit/template_generator_tests.cpp`, `tests/unit/scan_vectorizer_tests.cpp`, `tests/integration/scan_registration_tests.cpp`, `tests/integration/scan_import_session_tests.cpp`, `tests/integration/scan_import_widgets_tests.cpp`: format, geometry, transaction and widget coverage using synthetic scans.
- `docs/BUILD.md`, `docs/FORMATS.md`, `docs/ENGINE.md`, `ARCHITECTURE.md`, `README.md`, `docs/QA.md`, `docs/adr/0008-m7-template-scan-import.md`, `PLANS.md`, `STATUS.md`: documented boundaries, formats, use, dependency license, QA evidence and current gate.

## Interfaces

- `io::TemplateManifest` stores schema version, template UUID, source profile ID/hash/metrics, and ordered `TemplatePageManifest` records. Each page stores physical dimensions, four marker IDs/centers, and `TemplateCellManifest` records with stable cell ID, NFC glyph key, cell/em rectangles in millimeters, baseline units, and advance units.
- `io::load_template_manifest(path, limits) -> Result<TemplateManifest>` and `io::save_template_manifest_atomically(manifest, path, limits) -> Result<void>` own the `.hwtemplate` JSON contract.
- `import::make_template_manifest(profile, keys, options, template_id) -> Result<io::TemplateManifest>` lays out at most 512 cells and derives page count and coordinates.
- `import::make_template_symbols(manifest, page_index) -> Result<TemplateSymbols>` returns binary matrices for the page QR and four ArUco markers without exposing OpenCV or Qt types.
- `import::register_scan_pages(manifest, encoded_pages, limits) -> Result<RegisteredScanBatch>` validates page QR/ArUco IDs, rejects duplicate/mixed pages, lists missing page indexes, and returns canonical grayscale page rasters plus cell pixel rectangles.
- `import::vectorize_cell(raster, crop, glyph_kind, options, target_metrics) -> Result<profile::GlyphVariant>` returns geometry in the requested profile metrics, with finite commands within the current per-glyph limit.
- `application::ScanImportSession::begin(target_profile, source_metrics)` creates a draft. `apply_batch(span<const ScanImportDecision>) -> Result<shared_ptr<const ProfileSnapshot>>` accepts only validated append or explicitly authorized replace decisions and returns a new immutable snapshot; the source snapshot remains untouched on any failure.

---

### Task 1: Opt-in OpenCV dependency and build presets

**Files:**
- Modify: `vcpkg.json`
- Modify: `CMakeLists.txt`
- Modify: `CMakePresets.json`
- Modify: `.github/workflows/ci.yml`
- Modify: `docs/BUILD.md`

**Interfaces:**
- Consumes: existing `HW_ENABLE_SCAN_IMPORT`, which defaults to OFF.
- Produces: optional `scan-import` vcpkg feature and dependency resolution; `scan-dev`, `scan-release`, `scan-gui-dev`, and `scan-gui-release` presets set the `VCPKG_MANIFEST_FEATURES` CMake cache variable and CMake option together. Task 2 creates `hw_import` with its first real source.

- [x] **Step 1: Add the manifest feature and verify default isolation.** Declare `opencv4` 4.14.0 as a `scan-import` vcpkg feature with default features disabled and `calib3d` (required for upstream `objdetect`), `jpeg`, `png`, `tiff`, and `quirc`; add the exact version override. Add `scan-dev`/`scan-release` without GUI and scan GUI Debug/Release presets with `VCPKG_MANIFEST_FEATURES=scan-import` in `cacheVariables`. Test `cmake --fresh --preset dev` and inspect configure output/cache to confirm no OpenCV package was discovered. **Expected:** normal preset configures without OpenCV package discovery.
- [x] **Step 2: Run default build tests.** Run `cmake --build --preset dev --parallel 4` and `ctest --preset dev --output-on-failure`. **Expected:** existing core tests pass and `hw_engine_tests` has no OpenCV dependency.
- [x] **Step 3: Add conditional dependency discovery.** When `HW_ENABLE_SCAN_IMPORT=ON`, require the manifest feature and discover OpenCV 4.14.0 components core, imgproc, imgcodecs, and objdetect. Do not create an empty library target; Task 2 adds `hw_import` together with its first real source. Retain Qt-free core targets.
- [x] **Step 4: Configure the scan-only preset.** Run `cmake --fresh --preset scan-dev`. **Expected:** vcpkg resolves pinned OpenCV 4.14.0 and CMake finds the required components.
- [x] **Step 5: Add scan-enabled CI.** Add an Ubuntu 24.04 scan-import job using the pinned vcpkg checkout, build `scan-dev`, and run its full CTest suite. Run `actionlint` and the repository YAML parser on the workflow. **Expected:** the scan job's configure/build/CTest and both workflow validators pass.

### Task 2: Template manifest format and layout model

**Files:**
- Create: `include/hw/io/template_manifest.hpp`
- Create: `src/io/template_manifest.cpp`
- Create: `include/hw/import/template_generator.hpp`
- Create: `src/import/template_generator.cpp`
- Create: `include/hw/import/template_symbols.hpp`
- Create: `src/import/template_symbols.cpp`
- Create: `tests/unit/template_manifest_tests.cpp`
- Create: `tests/unit/template_generator_tests.cpp`
- Modify: `CMakeLists.txt`

**Interfaces:**
- Consumes: `profile::ProfileSnapshot`, existing atomic file patterns, and Task 1's optional OpenCV package.
- Produces: `io::TemplateManifest`, bounded load/save functions, and `import::make_template_manifest`.

- [x] **Step 1: Test manifest round trip and rejection.** Add `TemplateManifestTests.RoundTripsVersionOnePageGeometryAndCellKeys`, `RejectsUnknownVersionDuplicateCellIdsAndOutOfPageGeometry`, and `RejectsOversizedOrMalformedJsonWithoutWriting`. Assert page physical units, NFC keys, four unique marker IDs, source metrics/hash, QR geometry, and stable cell IDs survive round trip.
- [x] **Step 2: Run the format tests red.** Build `hw_template_manifest_tests` in `out/build/scan-dev`; missing API compilation failed on the absent header before implementation. CTest cannot trigger a compile and returns no selected tests until GoogleTest discovery has a built executable.
- [x] **Step 3: Implement manifest schema v1.** Add `load_template_manifest` and `save_template_manifest_atomically`; validate UUID shape, positive page size, bounded cell/page counts, finite geometry, unique IDs, valid NFC glyph keys, supported schema version, QR and registration geometry, and safe atomic replacement.
- [x] **Step 4: Create the real `hw_import` target and deterministic layout.** Add `hw_import` with `template_generator.cpp` and `template_symbols.cpp`, linked to Qt-free domain/geometry/profile/I/O and OpenCV objdetect. Add `TemplateLayoutOptions` with A4/A5/Letter/custom page size and margin. `make_template_manifest(profile, keys, options, template_id)` rejects invalid keys/dimensions, paginates, assigns `pNNN-cNNN` cell IDs, reserves the QR header and stores QR geometry, and retains profile ID/hash/metrics. `make_template_symbols` uses fixed ArUco marker IDs `0`–`3` and encodes template UUID/page index/count in a QR matrix.
- [x] **Step 5: Test pagination and physical layout.** Add pagination, overlap, printable bounds, deterministic repeat, A4/A5/Letter/custom size and cell limit tests. Add a symbol test that decodes QR payloads for two page indexes and detects each ArUco ID `0`–`3` using the OpenCV decoder/detector.
- [x] **Step 6: Build and run the format/layout tests.** All 8 focused template tests and the full scan-dev suite passed; malformed/oversized JSON returned structured errors and left the existing destination bytes unchanged.

### Task 3: Image decoding, QR/ArUco registration, and segmentation

**Files:**
- Create: `include/hw/import/scan_import.hpp`
- Create: `src/import/scan_import.cpp`
- Create: `tests/integration/scan_registration_tests.cpp`
- Modify: `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 2's `io::TemplateManifest` and `import::ScanImage` bounded byte sources.
- Produces: `import::RegisteredScanBatch`, `import::RegisteredPage`, `import::RasterImage`, `import::PixelRect`, and `register_scan_pages`.

- [x] **Step 1: Add registration/limit regression tests.** Added `ScanRegistrationTests.RectifiesRotatedAndPerspectiveWarpedPagesAndKeepsCellIndexes`, `RejectsMissingOrMismatchedQrAndUnknownTemplate`, `RejectsDuplicatePageIndexButReportsMissingPages`, `RejectsCroppedOrMissingArUcoMarkers`, `RectifiesMirroredPageUsingMarkerIdentity`, `DecodesPngJpegAndSinglePageTiff`, `RejectsOversizedMalformedAndUnsupportedImagesBeforeDecodeAllocation`, `HonorsCancellationBeforeReadingTheFirstImage`, and `RejectsAggregateEncodedBytesBeforeParsingImages`. Synthetic pages are generated from manifest geometry and deterministically rotated/perspective-warped.
- [x] **Step 2: Run registration tests red.** Tests-first runs exposed the absent importer API; the later cancellation/aggregate regressions also failed before their API/limits were implemented.
- [x] **Step 3: Implement bounded decoding and registration.** Decodes only PNG/JPEG/TIFF, enforces 32 MiB per image, 64 MiB aggregate encoded bytes, 50 MP per source image and 150 million aggregate source-plus-rectified pixels before/around image allocation, validates QR template/page IDs and the four marker IDs, rejects duplicate/mixed/clipped pages, checks finite perspective transforms, rectifies to canonical pixels, and reports missing indexes.
- [x] **Step 4: Segment cells.** Uses validated manifest rectangles to emit a canonical grayscale page and default crop geometry from the glyph em rectangle, excluding the printed key and cell ID while preserving cell IDs/keys; it does not recognize arbitrary characters.
- [x] **Step 5: Verify registration tests.** The final clean `scan-dev` and `scan-release` suites pass after the em-rectangle correction.

### Task 4: Stroke and outline vectorizers with review data

**Files:**
- Modify: `include/hw/import/scan_import.hpp`
- Create: `src/import/scan_vectorizer.cpp`
- Create: `tests/unit/scan_vectorizer_tests.cpp`
- Modify: `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 3's canonical grayscale `RasterImage`, `PixelRect`, and existing `profile::GlyphKind`.
- Produces: `import::VectorizationOptions`, `import::CellCandidate`, and `vectorize_cell(raster, crop, glyph_kind, options, target_metrics)`.

- [x] **Step 1: Add vectorizer regression tests.** Added stroke centerline/width, outline hole/fill-rule, candidate kind, blank/noise, invalid crop/resource, and deterministic path tests.
- [x] **Step 2: Run vectorizer tests red.** The absent vectorizer API was the initial compile failure before implementation.
- [x] **Step 3: Implement deterministic preprocessing.** Applies bounded grayscale thresholding and simplification settings, removes components below the configured area threshold, and validates crop/resource bounds.
- [x] **Step 4: Implement stroke mode.** Uses deterministic skeleton thinning and open centerline traces, estimates bounded width, maps to target profile metrics, and returns explicit errors for invalid candidates.
- [x] **Step 5: Implement outline mode.** Traces contour hierarchy, preserves holes with the supported fill rule, simplifies within configured tolerance, and emits validated closed paths.
- [x] **Step 6: Verify vectorizer tests.** Full scan suites pass; the tests assert deterministic paths, valid stroke/outline types, blank classification and bounds.

### Task 5: Atomic profile import session and conflict policy

**Files:**
- Create: `include/hw/application/scan_import_session.hpp`
- Create: `src/application/scan_import_session.cpp`
- Create: `tests/integration/scan_import_session_tests.cpp`
- Modify: `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 4's `import::CellCandidate`, current `ProfileSnapshot`, and existing `ProfileEditSession`.
- Produces: `application::ScanImportSession::begin(target_profile, source_metrics)`, `apply_batch(span<const ScanImportDecision>)`, and immutable next revision.

- [x] **Step 1: Test append, replace, scaling and atomicity.** Added the planned cases plus explicit skip without creating an empty glyph; append, per-variant consent, metric mapping, one-draft commit, and unchanged-source failure are asserted.
- [x] **Step 2: Run the session tests red.** The missing session API was the initial compile failure before implementation.
- [x] **Step 3: Implement session draft.** Begins from an immutable target, maps source geometry/metrics, validates append/replace/skip decisions and selected variant IDs, uses a stable template/cell ID with a collision-free numeric suffix on repeated imports, and stages all changes in one local profile snapshot.
- [x] **Step 4: Commit only a validated batch.** Enforces a 250,000 imported path-command budget, validates one final snapshot after all decisions, and exposes it only on complete success; it performs no file I/O or per-cell full-profile copies.
- [x] **Step 5: Verify session tests.** Final scan Debug/Release suites pass append, consented replacement, metric mapping, atomic failure, explicit skip, repeated-import ID uniqueness, and aggregate-command-limit cases.

### Task 6: PDF sheet generation and Qt review/import flow

**Files:**
- Create: `include/hw/ui/template_sheet_renderer.hpp`
- Create: `src/ui/template_sheet_renderer.cpp`
- Create: `include/hw/ui/scan_import_dialog.hpp`
- Create: `src/ui/scan_import_dialog.cpp`
- Create: `include/hw/ui/scan_import_coordinator.hpp`
- Create: `src/ui/scan_import_coordinator.cpp`
- Modify: `src/ui/main_window.cpp`
- Modify: `include/hw/import/scan_import.hpp`, `src/import/scan_import.cpp`
- Modify: `tests/integration/scan_import_widgets_tests.cpp`
- Modify: `CMakeLists.txt`
- Create or modify: `tests/integration/scan_import_widgets_tests.cpp`

**Interfaces:**
- Consumes: Task 2 manifest/layout, Task 3 registered pages, Task 4 candidates/re-vectorization, Task 5 session.
- Produces: optional `Create template…` and `Import scan…` actions from the selected profile; a review dialog that returns a fully validated immutable draft or cancellation.
- Also produces: `ScanImportCoordinator::request(manifest_path, image_paths)` with one bounded `QThreadPool` worker, `cancel()`, `is_busy()`, and queued result/error/cancel completion. The worker reads and validates the bounded manifest and 32 MiB-bounded images, then invokes `register_scan_pages(manifest, images, stop_token)`; paths are copied before launch. The GUI offers a cancellable busy dialog and opens review only after success.

- [x] **Step 1: Add offscreen UI red tests.** Added the planned PDF/manifest, blank skip, recrop/re-vectorize, conflict, cancellation and MainWindow synthetic import tests; added event-loop responsiveness and background cancellation-with-unchanged-profile regressions.
- [x] **Step 2: Run the widget tests red.** Initial runs failed on absent actions/dialog APIs; the new worker tests failed before the coordinator/stop-token implementation.
- [x] **Step 3: Implement PDF template rendering.** Renders guides, ArUco IDs, labels and QR payload from shared manifest geometry and writes the PDF/manifest pair with bounded atomic behavior.
- [x] **Step 4: Keep scan reads and registration off the UI thread.** Uses one QThreadPool worker for manifest and scan reads, 32 MiB per-scan and 64 MiB aggregate read limits, immutable path copies, stop-token checks between stages, a window-modal cancellable progress dialog, and queued completion.
- [x] **Step 5: Implement review dialog.** Displays page/cell crops and candidates, exposes key/crop/mode/threshold/simplification/metric corrections, retry/skip, and explicit per-variant replacement consent; unresolved candidates block import and vectorization is bounded to 1,000,000 pixels.
- [x] **Step 6: Wire profile draft and save.** Applies the full accepted batch transactionally to the editor draft; existing Save/Save As writes the revision and imported source scans are not retained.
- [x] **Step 7: Verify UI tests.** Final scan-GUI Debug/Release pass timer/event-loop, cancel-before-review, unchanged profile, review edits, explicit replacement, MainWindow success, asynchronous manifest loading, and custom page-size controls.

### Task 7: Documentation, CI evidence, and M7 acceptance

**Files:**
- Create: `docs/adr/0008-m7-template-scan-import.md`
- Modify: `ARCHITECTURE.md`, `docs/BUILD.md`, `docs/FORMATS.md`, `docs/ENGINE.md`, `README.md`, `docs/QA.md`, `PLANS.md`, `STATUS.md`, `.github/workflows/ci.yml`

**Interfaces:**
- Consumes: tested M7 behavior and actual local/hosted build results from Tasks 1–6.
- Produces: reproducible build and use docs, license notice, QA record, accepted/rejected decision, and accurate `STATUS.md` gate.

- [x] **Step 1: Document architecture and supported limits.** Updated architecture, build, format, engine, UI, QA and ADR docs with target boundaries, pinned OpenCV/license, schema, limits, QR/markers, vector modes, metric mapping, replacement policy, worker/cancellation and unsupported OCR/arbitrary forms.
- [x] **Step 2: Run the complete local matrix.** All nine fresh presets passed after the review fixes: core 152/152, GUI 194/194, scan core 183/183, scan GUI 234/234; no tests were skipped or not run.
- [x] **Step 3: Check architecture and fixtures.** The default engine graph/cache remains free of Qt/OpenCV, scan builds use pinned OpenCV 4.14.0, fixture generation stays in memory or temporary directories, and whitespace, actionlint, YAML and JSON validators pass.
- [x] **Step 4: Request independent read-only final review.** Initial review findings (printed labels in the default crop and repeated profile copies/validation) were fixed and verified. A follow-up found a repeated-import ID collision, GUI-thread manifest read, missing custom-page controls, and stale documentation; all were fixed. Final review found no remaining Critical, Important, or Minor issues.
- [x] **Step 5: Close or hold the gate.** The clean nine-preset matrix, synthetic perspective/cell tests, GUI transaction tests, documentation, and final review pass. ADR 0008 is Accepted; `STATUS.md` records M7 Complete and M8 starting.
