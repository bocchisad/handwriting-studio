# M7 template scan import design

## Intent

M7 lets a profile author print a known character template, write or draw in its cells, scan the page, review each extracted glyph, and apply the accepted batch to a profile. It is a bounded authoring tool for known cells, not a handwriting recognition feature.

## Goals

- Generate a print-ready vector sheet plus a versioned `.hwtemplate` JSON manifest. The manifest has a random stable template UUID, page/cell geometry, source profile metrics, character keys, and four ArUco registration marker positions/IDs. Each page prints a QR carrying the template UUID and page number.
- Detect only this application's generated templates, identify the manifest by its QR, rectify perspective from four registration marks, and crop cells using manifest geometry.
- Use each cell's `em_rect_mm` as the initial vectorization crop. Printed glyph keys and cell IDs remain outside that rectangle so they cannot enter the default candidate geometry; an author may widen a crop only while reviewing its visible raster preview.
- Provide two explicit vectorization modes: centerline strokes (`GlyphKind::stroke`) and filled outlines (`GlyphKind::outline`). Preserve the user's choice per cell.
- Show a review screen with registered pages, cell previews, key mapping, crop controls, vector overlay, mode, threshold/simplification controls, baseline, advance, and an explicit skip control before importing.
- Apply a reviewed batch to a draft `ProfileEditSession`; preflight all geometry and conflicts; append a new variant by default, require selection and consent to replace a specific existing variant, and commit all selected cells or none.
- Stage all accepted decisions in one local profile snapshot, enforce a 250,000 path-command budget across the imported batch in addition to the existing 50,000-command per-glyph limit, and run full-snapshot validation once before publishing the draft. Do not copy and revalidate the growing profile once per cell.
- Keep scan processing deterministic, offline, bounded by file/pixel/cell/path limits, and in a Qt-free `hw_import` library.
- Keep encoded-file reads, image decoding, and page registration off the GUI thread. Use the existing one-worker `QThreadPool` pattern with immutable request data, queued completion, and cancellation; crop vectorization remains bounded to one cell of at most 1,000,000 pixels.
- Test the actual registration, perspective correction, segmentation, vectorization, review data, and atomic profile update with generated synthetic images.

## Non-goals and anti-goals

- No OCR, free-form character recognition, language inference, cloud processing, telemetry, or model download.
- No automatic overwrite, partial batch commit, mutation of bundled/read-only profiles, or editing the source image.
- No support for arbitrary forms or scans without a matching generated template and manifest.
- No attempt to infer authored cursive contexts or ligatures from a scan. Each accepted cell becomes one ordinary profile glyph variant.
- No external or dynamically loaded vectorizer.

## Constraints

- Follow `ROADMAP.md` M7 exactly: template ID and registration marks, printed layout and manifest, OpenCV perspective/segmentation, approved vectorization, review screen, import transaction, distinct stroke and outline types.
- Keep `hw_import`, `hw_application`, and all profile/geometry data models free of Qt types. OpenCV is confined to the optional import boundary; the GUI stays an adapter.
- `HW_ENABLE_SCAN_IMPORT` remains OFF by default. Enabling it adds the optional target and GUI flow; ordinary core-only builds must not discover or link OpenCV.
- Use the repository's pinned vcpkg baseline, not an unpinned latest package. At the current baseline `opencv4` resolves to 4.14.0; supported 4.5.0+ upstream releases are Apache-2.0. Keep third-party notices in the build/package inventory.
- Load PNG, JPEG, and TIFF only. Reject unsupported or malformed files before expensive processing; cap encoded bytes, decoded dimensions/pixel count, and template cells.
- The import is explicit creative artwork supplied by the profile author. Never label it as physically handwritten, suitable for a signature, or an identity match.
- A scan batch may include any subset of pages from one manifest. Missing pages are reported, not treated as a batch error. Each supplied scan page must have a valid, unique page index; all accepted cells across those pages commit together.
- The manifest retains the source profile metrics, but import geometry converts them to the current target profile's `units_per_em` and baseline. A profile ID/hash mismatch appears in review so the author can verify the target.
- A key collision never replaces the glyph's variant set. The default is to append a new variant; replacement requires the author to select exactly one existing variant and confirm.

## Approaches considered

1. **OpenCV registration plus in-tree stroke/outline vectorizers — selected.** Use OpenCV core, imgproc, imgcodecs, and objdetect for QR detection, image decoding, thresholding, contours, and projective transforms. Use a bounded in-tree skeleton tracer for centerline mode and contour/hierarchy tracing for outline mode. The project already requires explicit C++/Qt-free boundaries, and the pinned OpenCV release is Apache-2.0. This gives deterministic offline behavior and avoids importing an unapproved third-party tracer.
2. **OpenCV plus Potrace.** Potrace is a capable bitmap-to-vector tool, but its official source is GPL-2.0-or-later; the author offers a separate commercial license for proprietary integration. It would simplify outline tracing but adds a licensing decision and does not solve centerline extraction. It is not selected.
3. **A fully custom image/registration stack.** This could reduce dependencies, but would add hand-maintained image decoders, QR handling, and perspective detection on every supported platform. It increases correctness and security surface for scans without improving the product workflow. It is not selected.

OpenCV's official licensing page states that 4.5.0 and newer are Apache-2.0; its 4.13 API documents QR encoding and ArUco detection in `objdetect`; the repository's vcpkg baseline supplies 4.14.0. Potrace's official page states GPL-2.0-or-later and documents its separate commercial license. See [OpenCV license](https://opencv.org/license/), [OpenCV QRCode API](https://docs.opencv.org/4.13.0/df/d77/group__objdetect__qrcode.html), [OpenCV ArUco API](https://docs.opencv.org/4.13.0/de/d67/group__objdetect__aruco.html), and [Potrace license](https://potrace.sourceforge.net/).

## Proposed flow

1. The author chooses a profile, page size, and one or more NFC glyph keys. The template generator creates a UUID, stable per-cell IDs, physical cell rectangles, baseline/advance guides, four ArUco markers with fixed corner IDs `0`–`3`, and a QR value `{template_id, page_index, page_count}`. It writes the `.hwtemplate` JSON manifest and exports a companion PDF from the same vector model. Supported sizes are A4, A5, Letter, and custom dimensions; custom width and height are entered in millimeters.
2. The author scans any subset of the printed pages as PNG/JPEG/TIFF images and selects them with the matching manifest. Each scan is one page and has an independent QR page index. Missing pages are listed but allowed; duplicate page indexes or mixed template IDs reject the batch. The UI sends the manifest path and copied image paths to a single-worker coordinator. The worker reads and validates the manifest and each image under their respective limits, verifies each QR UUID and page number, detects all four registration marks, rejects a cropped/ambiguous page, computes a perspective transform, and rectifies the page into template coordinates. Completion returns to the GUI through a queued callback; Cancel requests cooperative stop and discards a late result.
3. The importer segments the known cells, classifies blank cells, and creates deterministic candidates. Stroke mode thins the binary mask, traces centerlines, and estimates a bounded stroke width. Outline mode traces exterior and interior contours with hierarchy and a nonzero/even-odd fill rule consistent with the existing path model.
4. The review screen lets the author change a key, crop bounds, vectorization mode, ink threshold/simplification, baseline, advance, or skip the cell, then re-vectorize changed cells. This screen does not edit path nodes; accepted geometry remains editable later in Glyph Editor. Any nonblank cell that cannot produce valid bounded geometry remains visibly unresolved and cannot silently become an empty glyph.
5. On Import, the application maps template coordinates from source metrics into the current target profile's `units_per_em` and baseline, and displays all key conflicts. The default is to append a uniquely identified variant; when the same template cell is imported again, a numeric suffix makes its new variant ID unique within that glyph. Replacement requires selecting one existing variant and confirming. The application builds the entire batch on one profile snapshot and installs the new immutable draft only if every candidate and the final snapshot validate. Saving remains the existing profile save workflow; bundled profiles require Save As.

## Data and module boundaries

- `hw_io` owns the Qt-free `io::TemplateManifest` value model and versioned `.hwtemplate` JSON reader/writer with resource limits. The companion print-ready PDF is a user export, not trusted executable content.
- `hw_import` owns manifest layout generation, QR/ArUco registration, scan normalization, cell segmentation, vector candidates, and vectorizer versioning. Its public API consumes bounded image bytes and an immutable `io::TemplateManifest` and returns structured `Result` values.
- `hw_application` owns a `ScanImportSession` that stages the reviewed candidate set into a `ProfileEditSession` draft and provides all-or-nothing validation.
- `hw_widgets` owns template creation and the scan review/import screens. OpenCV never owns a widget or accesses UI state.
- `ScanImportCoordinator` owns at most one scan worker. It reads selected paths, invokes the Qt-free registration API with a stop token, and delivers one structured completion/error/cancellation result on the GUI thread. It does not mutate profile state.
- The imported `GlyphVariant` stores its `GlyphKind`, paths, baseline, and advance in the existing profile schema. It does not create ligatures, contexts, or join anchors.

## Limits and failure behavior

- Initial limits: 32 MiB encoded image, 64 MiB aggregate encoded batch, 50 megapixels decoded per image, 150 megapixels aggregate source-plus-rectified raster storage, 512 cells per template, 1,000,000 pixels per vectorized crop, 250,000 path commands across one imported batch, and the existing 50,000-command per-glyph limit. Keep constants centralized and document the tested scan DPI range.
- A missing/mismatched QR, unknown template UUID, unsupported image, missing registration mark, non-convex/degenerate page quadrilateral, clipped page, unreadable cell, or cancellation returns a structured diagnostic and leaves the profile draft untouched. Encoded-file reads and registration do not block the GUI thread.
- A blank cell is shown as blank and skipped by default. A failed nonblank vectorization can be recropped, retuned, retried, or explicitly skipped; it cannot silently become an empty glyph.
- Automatic geometry is a proposal. The review screen always shows the raster crop and vector overlay before Import.
- Replacing an existing key requires an explicit per-key decision. A failed candidate, archive write, final validation, or cancellation cannot update the committed profile or overwrite a destination.

## Verification and acceptance

- A synthetic template with known cells produces a stable manifest layout, unique IDs, a decodable QR, and a printable vector sheet.
- Generated synthetic scans at the documented DPI, rotated and perspective-warped with deterministic transforms, recover the correct page/cell mapping and glyph geometry within a documented physical tolerance.
- Tests distinguish stroke centerlines from filled-outline contours and verify repeatability, holes, blank cells, and malformed/degenerate inputs.
- Unknown, cropped, and corrupted templates are rejected with structured diagnostics; explicit skip is represented in review data.
- Import tests prove conflicts are not overwritten without consent and that a multi-cell failure leaves the source profile hash/revision unchanged.
- GUI tests exercise generation, image selection, review, conflict consent, cancel, and successful import with synthetic files.
- Clean default core/GUI presets pass with scan import disabled; scan-enabled Debug and Release presets build and pass their full test suites. `STATUS.md`, `docs/QA.md`, `docs/BUILD.md`, `docs/FORMATS.md`, and an ADR record actual versions, commands, totals, failures, and limits.

## Decisions left to the builder

- Exact QR payload syntax and the marker drawing dimensions, provided they are versioned and covered by fixtures.
- Default pixel thresholds and curve simplification tolerance, selected from synthetic and hand-authored fixture quality checks and kept deterministic; the review screen lets authors tune them.
- UI composition within the existing Widgets application, preserving Russian/English copy and keyboard accessibility.
