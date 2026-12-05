# Storage formats

## Canonical coordinates
Glyph units: units_per_em = 1000 (positive integer), x right, y down (SVG convention). baseline y = 800 for the sample profile; x_height is a positive distance above baseline; ascender/descender are positive distances above/below baseline. A profile may choose other metrics, validated. Path viewBox covers actual geometry; baseline/advance live in JSON, not inferred from SVG bounds. Scene coordinates in mm, x right/y down; raster conversion dpi/25.4. All numeric fields finite; no hidden coordinate flips. Unicode UTF-8 NFC keys, scalar names `U+0430`, multi-scalar `U+0441_U+0442`, ASCII uppercase hex at least 4 digits, no surrogates.

## Canonical SVG subset
Static root svg with namespace/viewBox; path with absolute M/L/Q/C/Z, subpaths, fill, fill-rule, stroke, stroke-width, linecap, linejoin. Canonical geometry has transforms flattened; no text, image, use, style blocks, scripts, animation, filters, masks, external references, href, CSS URLs, DTD/entity expansion or unknown namespaces. Import supports a documented subset and normalizes relative commands and supported transforms/shapes only when validated; unsupported input produces a diagnostic, never silently approximates. Use a vetted parser/tokenizer (selection at M0); Qt SVG renderer is a painter, not an editable path API. Reject or normalize SVG arcs at a documented error bound if implemented. Preserve original source separately, never render unsanitized XML. Outline uses fill, stroke uses centerline + style; do not invent pen trajectory from outlines. Original samples immutable.

## `.hwprofile` ZIP (versions 1 and 2)
```
manifest.json
profile.json
glyphs/U+0430/metadata.json
glyphs/U+0430/001.svg
ligatures/<stable-id>/metadata.json
ligatures/<stable-id>/001.svg
source_samples/… (optional, explicit user choice)
```
`manifest.json` fields: format (`hwprofile`), format_version (1 or 2), profile_id (UUID), optional `entry_hashes` object mapping normalized relative entry names to lowercase SHA-256 hex digests of the exact uncompressed entry bytes. The manifest does not hash itself. `profile.json` stores id, name, revision >=1, languages, metrics, glyph_keys, and in v2 an optional `presets` array. Per-glyph metadata stores key and variants `{id,file,kind,advance,baseline,weight}`; v2 may add `contexts` and `anchors`, and v1 rejects those fields. `file` is one safe filename in the glyph's directory, not an arbitrary path. Context values are isolated/initial/medial/final; an absent or empty list means unrestricted. At generation time a matching context is preferred, then unrestricted variants; if no variant matches the requested context, all authored variants are the deterministic compatibility fallback. Anchors hold optional `entry` and `exit` two-number points in profile em coordinates.

V2 ligature metadata is stored under `ligatures/<stable-id>/metadata.json` and contains the matching ID, a 2..32-key ordered `sequence`, and variants using the same constrained static SVG format. The loader NFC-normalizes sequence keys and rejects duplicate normalized sequences, unknown glyph references, unknown fields and unreferenced files. Ligature SVG command counts are bounded per definition as well as per archive. Presets carry stable IDs and bounded scale, shear, tracking and join-correction ranges. With no preset selected, explicit numeric settings are used and authored anchor correction is disabled. V1 remains readable and has no presets, anchors or ligatures; encountering these fields or archive members in v1 is an explicit error.

For both profile versions, `units_per_em` is 1..1,000,000; baseline is 0..units_per_em; ascender and x-height are positive with ascender <= baseline and x-height <= ascender; descender is 0..units_per_em-baseline. All values are finite. Variant baseline and advance are 0..1,000,000; weight is (0,1,000,000]. Zero advance is permitted only when all key scalars have Unicode category Mn, Mc, or Me. Unknown fields and unsupported major versions are rejected. The writer emits canonical profile v2 while retaining the v1 reader.

Profile edits are validated as complete snapshots, including a maximum of 50,000 path commands across all variants of one glyph. Saving writes a canonical `.hwprofile` at the next revision through the bounded loader and same-directory atomic archive writer; the returned snapshot and hash come from reloading those canonical entries. Bundled sample source files are never write destinations.

## `.hwtemplate` JSON (schema version 1)

The print workflow writes a vector PDF and a companion `.hwtemplate` manifest from the same validated geometry. The manifest stores `schema_version`, a stable `template_id`, source profile ID/content hash and metrics, and ordered pages. Each page stores its zero-based index, physical width/height in millimeters, QR center/size, four registration marker IDs/centers/sizes, and known cells. Each cell has a stable page/cell ID, NFC glyph key, cell and em rectangles in millimeters, and source-profile baseline/advance units. The manifest is strict JSON: unknown fields, invalid identifiers, duplicate cell IDs/keys, non-finite values, overlaps, and out-of-page geometry are rejected. The reader limit is 2 MiB, 512 pages, 512 total cells, and JSON nesting depth 16.

The printed QR payload is `HWT/1|<template UUID>|<zero-based page index>|<page count>`; the corner markers use the fixed OpenCV `DICT_4X4_50` IDs `0` through `3`. Import accepts only generated pages whose QR identity and four marker identities agree with the supplied manifest. Pages may be supplied in any order and any subset; omitted page indexes are reported. Duplicate indexes, mismatched templates, invalid image formats, missing markers, or clipped/degenerate page geometry reject the batch.

Scan inputs are PNG, JPEG, or a single-page TIFF. The scan boundary limits each encoded image to 32 MiB, the full encoded batch to 64 MiB, each decoded source image to 50 megapixels, and aggregate source plus rectified raster storage to 150 million pixels. Each vectorized crop is limited to 1,000,000 pixels; one imported batch is limited to 250,000 path commands in total, and each glyph retains the existing 50,000-command bound. The default crop uses the cell's em rectangle, which excludes the printed key and cell ID. New imports are creative user content: there is no OCR, arbitrary-form recognition, identity claim, or automatic replacement. Template metrics remain in the manifest for review and conversion; accepted geometry is mapped to the current target profile metrics. Appending is the default. Replacing one existing variant requires an explicit selection and confirmation.

## `.hwproject` ZIP
```
manifest.json   # format=hwproject, format_version=2, project_id, revision, entry_hashes
project.json    # source_text, GenerationSettings, document appearance, embedded profile identity
profile/        # canonical embedded .hwprofile members, validated as the same profile schema
scene.json      # complete frozen hwscene v2 result (v1 remains readable), including diagnostics and export eligibility
```
The manifest hashes every other archive member with lowercase SHA-256 over its exact uncompressed bytes; it never hashes itself. The version-1 reader rejects unknown fields and unsupported archive members; the current version-2 reader remains strict and also reads version 1. Project metadata stores the complete validated generation settings, with the 64-bit seed as a decimal string, and identifies the profile revision used by the frozen scene. Version 2 adds a required `appearance` object with `background_style` (`blank`, `ruled`, or `grid`) and `page_color` in `#RRGGBBAA`; version-1 projects load as white with a blank background. The optional `settings.cursive_preset_id` selects a preset for a future explicit generation; older project settings without it load as no selected preset. On load, settings with `algorithm_version: 1` migrate to the current editable settings version 2. This changes settings only: the frozen scene keeps its original engine algorithm version, disclosure and materialized geometry, and is never regenerated during load or save. The separately embedded profile is canonicalized and may therefore have a different content hash from the profile hash recorded by the frozen scene; the project keeps both identities distinct. Scene item source ranges are UTF-8 byte offsets whose endpoints must fall on scalar boundaries. Pages and items preserve order and store physical page geometry and materialized styled path commands. Schema-2 placement IDs survive project edits and save/reopen; legacy schema-1 scenes receive deterministic IDs in page/item order when decoded. JSON members and archive entries use stable sorted ordering; byte-identical ZIP files are not required. New profile edits do not affect saved scenes. Source text is persisted separately from artwork; SVG and PDF use vector paths and do not depend on installed fonts for glyphs. Project archives still reject unrecognized members; appearance patterns are procedural page rendering, so no `assets/` member is required.

## `.hwpreset` JSON
format, format_version, id, name, settings. Store physical sizes in mm, angles degrees, ratios dimensionless, RGBA color as #RRGGBBAA with explicit conversion. Validate ranges and disclose unknown properties. Preset change cannot override document margins unexpectedly.

## M2 CLI scene JSON (`hwscene`, schema versions 1 and 2)
`hwcli generate` writes one JSON document to stdout. Both versions contain the schema name, engine algorithm version, original UTF-8 `source_text`, profile ID/content hash, `seed` as an unsigned decimal string, disclosure, `export_allowed`, structured diagnostics and ordered pages. Each page stores physical dimensions and stroke-aware ink bounds in millimeters; items store kind, normalized glyph key, authored variant ID or missing-glyph label, original UTF-8 byte range, baseline/advance/bounds in millimeters and materialized styled path commands. Coordinates use the page's x-right/y-down convention. Missing glyph items have no paths and carry a blocking diagnostic.

The current writer emits schema 2. It requires a root `cursive_preset_id` (stable ID or `null`) and a nonzero `placement_id` on every item, encoded as a canonical unsigned decimal string. Item IDs must be unique across all pages. Item kinds are `glyph`, `ligature` and `missing_glyph`; a ligature item also requires its stable `ligature_id`. Unknown or misplaced fields are rejected. The decoder accepts schema 1 only with engine algorithm 1 and the legacy item fields; it assigns IDs starting at `"1"` in page order and then item order. Schema 2 accepts engine algorithms 1 and 2 so a frozen legacy scene can be saved in the current container without changing its geometry or algorithm provenance. IDs are bounded to uint64 and reject zero, overflow and noncanonical decimal spellings. Ligatures are matched longest-first within a logical word and never cross whitespace, hard line breaks, missing keys or soft wraps. A ligature too wide for the usable line is expanded to its discrete source keys before splitting. Each scene item preserves the original UTF-8 source byte range, even when matching used NFC-normalized text.

Schema-1 legacy item fragment (the rest of the scene item fields remain required):

```json
{
  "kind": "glyph",
  "glyph_key": "U+0061",
  "variant_id": "plain-a",
  "placeholder_label": "",
  "source_range": { "byte_offset": 0, "byte_length": 1 },
  "baseline_mm": { "x": 20.0, "y": 30.0 },
  "advance_mm": 4.0,
  "bounds_mm": null,
  "paths_mm": []
}
```

Schema-2 item fragment for an atomic ligature:

```json
{
  "placement_id": "17",
  "kind": "ligature",
  "ligature_id": "ab",
  "glyph_key": "U+0061_U+0062",
  "variant_id": "joined-ab",
  "placeholder_label": "",
  "source_range": { "byte_offset": 0, "byte_length": 2 },
  "baseline_mm": { "x": 20.0, "y": 30.0 },
  "advance_mm": 7.0,
  "bounds_mm": null,
  "paths_mm": []
}
```

The fragments show version-specific item identity fields; production glyph and ligature items carry validated paths and geometry bounds. M4 persists the scene schema in `scene.json`; CLI and project storage share one encoder and strict bounded decoder.

## M3 scene exports

- **SVG:** one selected page per file. Root width/height are physical millimeters and the viewBox uses the same page-space coordinates. Authored glyphs are serialized from validated scene path commands; a background path and visible disclosure text are also emitted. The escaped disclosure is present in the SVG title. No profile data, embedded fonts, images, scripts, hyperlinks, or external references are written. Output is bounded to 64 MiB and committed atomically.
- **PDF:** all scene pages in one file, with a visible disclosure on every page and disclosure metadata in the document title. Pages must share one physical width and height. QPdfWriter quantizes page media boxes to whole points (1/72 inch), so a checked physical dimension may differ by at most 0.5 pt from the source millimeters. Path geometry remains vector.
- **PNG:** one selected page per file. Pixel width and height are each `round(mm * dpi / 25.4)`; density metadata is written in dots per meter, and the disclosure is stored as PNG Description metadata and painted visibly. The renderer limits raster output to 50 megapixels and 1200 DPI.

All exports are produced from the committed immutable scene, including any validated manual placement edits; they do not re-read a profile or regenerate text. Cancellation and encoding errors leave an existing destination unchanged via same-directory QSaveFile staging with direct-write fallback disabled. Export is disallowed when generation diagnostics block it. Manual edits preserve placement IDs and source ranges, and the project round-trip stores the moved geometry and disclosure without changing the scene's original generation source.

## Filesystem and database
Working data in OS app data directory; SQLite index rebuildable from profiles/projects. Source files and user projects authoritative. WAL only if validated for chosen use; schema migrations in transactions. Atomic save: write temp in destination directory, flush/check, replace atomically using platform adapter, preserve old data on failure. Backup/recovery and explicit retention settings. No app data in git.

## Input limits (initial proposed defaults, tune by tests)
Archive compressed <=128 MiB, expanded <=512 MiB, entries <=25,000, each <=32 MiB, SVG <=1 MiB, path segments <=50,000 per glyph, coordinate abs <=1e6; JSON depth <=64, XML element depth <=64 and XML nodes <=100,000 per SVG. Reject path traversal, absolute/drive/UNC paths, symlinks, duplicate entries (including case-fold collisions), NUL, invalid UTF-8, archive bombs, DTDs and external references. Stream with cumulative limits; no unzip into arbitrary directory. Images max 50 megapixels before decode allocation; M7 additionally limits scan input to 32 MiB per image, 64 MiB per batch, 50 megapixels per source image, 150 million aggregate source-plus-rectified raster pixels, 1,000,000 pixels per vector crop, and 250,000 path commands per imported batch. Errors explain which limit failed. Higher settings require explicit safe design review.
