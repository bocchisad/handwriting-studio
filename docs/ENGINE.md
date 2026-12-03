# Engine and rendering design

## Generation pipeline
1. Validate profile, settings, UTF-8 text; normalize to NFC without changing stored source. Map normalized tokens back to source ranges; use ICU/utf8proc or a validated equivalent at boundary. Handle CRLF, spaces, tabs and explicit line breaks; support LTR initially, report unsupported controls and RTL rather than misrendering silently.
2. Resolve authored glyphs/ligatures and context using logical words; unsupported characters produce diagnostics. Whitespace is layout, not a glyph lookup. Keep stable ordering.
3. Select authorized artwork variants and apply bounded artistic transforms; stable seed and version. Preserve authored shape and original file. Use authored presets, no authenticity/forensic simulation or evasion goals. Keep output clearly identified as digitally generated.
4. Measure transformed geometry and advance; compose words and lines, then pages. Recompute context if a word is actually split. Whole-word wrapping preferred; overlong word uses explicit break strategy or error. No clipping by default; warn when content exceeds page.
5. Optional authored cursive ligatures or controlled joins only for compatible artwork; respect no-join settings, punctuation, spacing, word and line boundaries. Do not infer original pen motion from outline. If no compatible connection, keep discrete glyphs.
6. Build immutable scene with bounds, placements, colors and digital-artwork disclosure. UI preview and exporters consume this same scene.

## Geometry invariants
- All points and transforms finite, coordinate/unit conversion centralized; no mutation of original glyphs. Bounding boxes include stroke thickness; conservative bounds allowed if documented.
- Baseline mapping: local point p maps to page origin + scale*(p - (0, baseline)), then artistic transforms anchored consistently. Apply same transform to all points and associated metrics/anchors. Advance measured separately from ink bounds. Nonuniform scale and strokes have a documented consistent policy (outline conversion or explicit stroke scaling).
- Use affine transformations first; advanced curve editing uses de Casteljau and derivative/bounds tests. Non-affine editing is optional after geometry correctness; avoid topology-breaking changes and use original on validation failure with diagnostic.
- Geometry equality uses tolerance in model units, not screen pixels. Preserve subpath closure and fill rule. Never join across unsupported glyphs or page boundary.

## Determinism
Explicit seed, fixed RNG algorithm/version and test vectors; avoid platform-dependent std::hash and unspecified distribution implementations for persisted reproducibility. Stable glyph iteration by ID; no dependence on hash map or worker completion order. Same input/settings/profile hash/engine version yields same scene within documented tolerance. Parallelize only independent work; preserve ordering. Keep frozen scene as authoritative for reopening.

## Rendering
Convert model paths to QPainterPath; renderer transforms page mm to target device. QPainter with antialiasing, viewport culling. Preview may cache page tiles but export uses scene vectors. SVG export write canonical path data per page with physical width/height and viewBox. PDF use QPdfWriter with page layout and newPage; verify physical dimensions and vector paths. PNG render QImage with bounded DPI and dimensions; cancel and stream one page at a time. Background artwork and generated disclosure separate layer; disclosure retained in all exports. Use exact unit tests e.g. A4 at 300 DPI ~2480 x 3508 px using documented rounding. Never use screen DPI for export.

## Missing data and diagnostics
Empty profile/text valid in editor; missing symbols display clearly marked placeholders and source offsets, export blocked by default. No hidden substitution using system font. Optional explicit fallback profile (future), identify its use. Structured codes include INVALID_UTF8, MISSING_GLYPH, UNSUPPORTED_SCRIPT, PAGE_OVERFLOW, UNSUPPORTED_SVG, INVALID_GEOMETRY, CANCELLED. Errors not swallowed.
