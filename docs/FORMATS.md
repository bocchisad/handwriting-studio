# Storage formats v1

## Canonical coordinates
Glyph units: units_per_em = 1000 (positive integer), x right, y down (SVG convention). baseline y = 800 for the sample profile; x_height is a positive distance above baseline; ascender/descender are positive distances above/below baseline. A profile may choose other metrics, validated. Path viewBox covers actual geometry; baseline/advance live in JSON, not inferred from SVG bounds. Scene coordinates in mm, x right/y down; raster conversion dpi/25.4. All numeric fields finite; no hidden coordinate flips. Unicode UTF-8 NFC keys, scalar names `U+0430`, multi-scalar `U+0441_U+0442`, ASCII uppercase hex at least 4 digits, no surrogates.

## Canonical SVG subset
Static root svg with namespace/viewBox; path with absolute M/L/Q/C/Z, subpaths, fill, fill-rule, stroke, stroke-width, linecap, linejoin. Canonical geometry has transforms flattened; no text, image, use, style blocks, scripts, animation, filters, masks, external references, href, CSS URLs, DTD/entity expansion or unknown namespaces. Import supports a documented subset and normalizes relative commands and supported transforms/shapes only when validated; unsupported input produces a diagnostic, never silently approximates. Use a vetted parser/tokenizer (selection at M0); Qt SVG renderer is a painter, not an editable path API. Reject or normalize SVG arcs at a documented error bound if implemented. Preserve original source separately, never render unsanitized XML. Outline uses fill, stroke uses centerline + style; do not invent pen trajectory from outlines. Original samples immutable.

## `.hwprofile` ZIP
```
manifest.json
profile.json
glyphs/U+0430/metadata.json
glyphs/U+0430/001.svg
ligatures/… (optional)
source_samples/… (optional, explicit user choice)
```
`manifest.json` fields: format ("hwprofile"), format_version (1), profile_id (UUID), optional entry hashes (SHA-256 canonical bytes). `profile.json`: id, name, revision >=1, languages, metrics, glyph_keys (canonical sequence list). Per-glyph metadata: key, variants array of {id,file,kind,advance,baseline,weight,contexts,optional anchors}. `file` is a single relative filename, not arbitrary path. Context enum isolated/initial/medial/final; absent means unrestricted. Validate uniqueness, positive advance for non-combining glyphs, positive weight and metric bounds. For ligatures, require explicit authored sequence and geometry. Missing optional fields default only per schema; unknown major version rejected; minor compatible extensions preserved or explicitly warned. Exact examples in examples/profile.

## `.hwproject` ZIP
```
manifest.json   # format=hwproject, format_version=1, project_id, revision
project.json    # source UTF-8 text, settings, page format, seed (decimal string), engine version, profile hash, overrides
profile/        # embedded snapshot, same validated structure
scene.json      # resolved page/item descriptors and canonical path geometry or local asset refs
assets/         # optional validated local background images
```
Scene item: id, source range (UTF-8 byte offsets, validate boundaries), path geometry, transform/paint, bounds; page: width_mm,height_mm, ordered items. Include disclosure item and schema version. Save as stable sorted canonical JSON and stable archive entry order; byte-identical ZIP not required. Seed string avoids numeric precision loss in other tools. New profile edits don't affect saved scene. Persist original text separately from artwork; SVG and PDF should be vector paths, not depend on installed fonts for glyphs.

## `.hwpreset` JSON
format, format_version, id, name, settings. Store physical sizes in mm, angles degrees, ratios dimensionless, RGBA color as #RRGGBBAA with explicit conversion. Validate ranges and disclose unknown properties. Preset change cannot override document margins unexpectedly.

## Filesystem and database
Working data in OS app data directory; SQLite index rebuildable from profiles/projects. Source files and user projects authoritative. WAL only if validated for chosen use; schema migrations in transactions. Atomic save: write temp in destination directory, flush/check, replace atomically using platform adapter, preserve old data on failure. Backup/recovery and explicit retention settings. No app data in git.

## Input limits (initial proposed defaults, tune by tests)
Archive compressed <=128 MiB, expanded <=512 MiB, entries <=25,000, each <=32 MiB, SVG <=1 MiB, path segments <=50,000 per glyph, coordinate abs <=1e6; JSON depth <=64. Reject path traversal, absolute/drive/UNC paths, symlinks, duplicate entries (including case-fold collisions), NUL, invalid UTF-8, archive bombs, DTDs and external references. Stream with cumulative limits; no unzip into arbitrary directory. Images max 50 megapixels before decode allocation; use separate memory budget. Errors explain which limit failed. Higher settings require explicit safe design review.
