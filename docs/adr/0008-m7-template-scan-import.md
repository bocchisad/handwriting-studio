# ADR 0008: Optional template-based scan import

- **Status:** Accepted
- **Date:** 2026-12-04
- **Decision owners:** Handwriting Studio project

## Context

M7 needs a local authoring path from a known printed character grid to editable profile variants. The application must remain offline, reject scans that cannot be mapped to a generated template, preserve Qt-free core boundaries, and keep the regular core build free of an image-processing dependency. Scan content is creative user input and must be reviewed before it changes a profile draft.

## Considered options

### General OCR or arbitrary-form recognition

Rejected. M7 has known cell identities and geometry from its own manifest. General recognition would add model/runtime dependencies, broaden resource and privacy risks, and silently guess symbol mappings where the author expects a known template.

### Make OpenCV mandatory for all builds

Rejected. Most engine, editor, project, and CLI work does not need image registration. A mandatory computer-vision dependency would slow all builds and expand the shipped dependency surface.

### Optional OpenCV registration with in-tree vectorizers

Chosen. `hw_import` is built only when `HW_ENABLE_SCAN_IMPORT=ON` and consumes a strict `hw_io::TemplateManifest`. OpenCV 4.14.0 from the pinned vcpkg baseline supplies image decode, QR, ArUco, contours, and projective transforms. Centerline thinning/tracing stays in-tree; outline mode uses OpenCV contour hierarchy. This avoids a second vectorizer dependency and its licensing decision.

### Add Potrace for outline tracing

Rejected. Potrace's upstream project is GPL-2.0-or-later with a separate commercial license. It does not solve the centerline mode and adds a separate integration and distribution decision. M7 uses bounded contour tracing already required for image segmentation.

### Process scans synchronously in the UI action

Rejected. A valid scan can contain tens of megapixels. The UI uses a single bounded `QThreadPool` worker for manifest and scan file reads plus registration, passes immutable paths, supports cooperative cancellation, and installs results only from a queued GUI-thread completion. One cell vectorization is separately bounded to 1,000,000 pixels.

## Decision

`hw_io` owns strict `.hwtemplate` JSON schema version 1 (2 MiB file limit, depth 16, at most 512 pages/cells); `hw_import` owns offline registration and candidates and contains no Qt types. The optional vcpkg `scan-import` feature pins OpenCV 4.14.0 with default features disabled. The QR payload is `HWT/1|<template UUID>|<zero-based page index>|<page count>` and each page requires marker IDs 0–3. Only PNG, JPEG, and single-page TIFF inputs are accepted.

Scan limits are 32 MiB per encoded image, 64 MiB per encoded batch, 50 megapixels per decoded source image, 150 million aggregate source-plus-rectified raster pixels, 512 template cells, 1,000,000 pixels per vectorized crop, 250,000 path commands per imported batch, and the existing 50,000 path-command limit per glyph. Cancellation is checked between image stages; an active OpenCV call may finish before it takes effect.

Template generation supports A4, A5, Letter, and custom page dimensions entered in millimeters. Every accepted cell is explicitly reviewed. The initial vector crop uses the manifest em rectangle and excludes the printed key and cell ID. Blank/failed cells must be skipped or re-vectorized. Imports append a unique variant by default; re-importing the same template cell adds a numeric suffix to avoid variant-ID collisions. Replacement requires selecting one existing variant and confirming. `ScanImportSession` stages the batch in one profile copy, validates the final snapshot once, and only publishes it on complete success. Saving remains the profile editor's existing Save/Save As action; source images are not embedded into profile data.

## Limits and consequences

- M7 does not include OCR, arbitrary forms, network processing, model downloads, inference of contexts/ligatures, or original-handwriting/identity claims.
- Multi-page TIFF is rejected. A scanned page must match one QR identity and all four marker identities; missing template pages are reported but may be omitted.
- Manifest and scan file reads plus registration are off the UI thread, but an individual filesystem or OpenCV call is not interruptible. Cancellation becomes effective at the next stage boundary.
- The core-only dependency graph remains unchanged; scan-enabled builds add OpenCV and its Apache-2.0 notice. M9 must include third-party notices/SBOM before packaging.
- Replacing a profile variant is not a file-level save and cannot happen without the dialog's explicit per-variant consent.

## Validation evidence

The scan tests use generated synthetic pages, including rotated, perspective-warped and mirrored images. The final nine-preset matrix passed with no skipped tests: core 152/152, GUI 194/194, scan core 183/183, and scan GUI 234/234 in their applicable Debug/Release/sanitizer presets. Final independent read-only review found no Critical, Important, or Minor issues. Evidence and the unverified native/physical-page limits are recorded in `STATUS.md` and `docs/QA.md`.
