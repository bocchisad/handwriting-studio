# Product specification

## Goal and scope
A local desktop application for expressive, digitally generated handwritten-style typography, personal notes, cards, illustrations and other creative layouts. Users supply their own or authorized glyph artwork; every generated document can be edited and exported. No handwriting identity verification, signature functionality, imitation of third-party identity or claims that a digital result was physically written.

## Functional requirements (FR)
| ID | Requirement | Priority |
|---|---|---|
| FR01 | Create, rename, duplicate, import, export, delete and validate profile; progressive completion | P0 |
| FR02 | Unicode scalar/sequence mapping, distinguish case, punctuation, digits; missing glyph report | P0 |
| FR03 | Import constrained SVG; editable baseline and advance; variants and thumbnails | P0 |
| FR04 | Text input, seeded selection of glyph artwork, basic bounded scale/slant and spacing for artistic styles | P0 |
| FR05 | A4/A5/Letter/custom page, margins, line height, word wrapping, preview | P0 |
| FR06 | Export SVG per page, PDF multi-page, PNG per page; generated-artwork disclosure | P0 |
| FR07 | Save/open self-contained project with resolved scene; atomic save and recovery | P0 |
| FR08 | Glyph canvas with freehand capture, paths, nodes, selection, pan/zoom, undo/redo | P1 |
| FR09 | Context variants and user-authored ligatures for coherent cursive typography; manual adjustment | P1 |
| FR10 | Page backgrounds blank/grid/ruled, color, preview print size, ink style presets | P1 |
| FR11 | Import scanned templates, correct geometry, vectorize, review per cell | P1 |
| FR12 | Local search and indexing, recent projects, autosave, preferences, ru/en localization | P1 |
| FR13 | CLI for batch creative export using same core, optional benchmarks and debug overlays | P1 |
| FR14 | Packaging, offline start, cross-platform smoke tests, documentation and accessibility | P1 |
| FR15 | Advanced extensions, external fonts, additional scripts, rich text, formulas | P2 / future |

P0 = usable MVP; P1 = v1; P2 not promised for v1.

## Main flows
- New profile → choose character set (Russian 66, Latin 52, digits 10; optional punctuation/symbols) → import or draw sample(s) → review metrics → save. Coverage is visible; a single sample is valid, multiple optional.
- New project → choose profile → enter text → missing glyph diagnostics → preview → adjust page/preset → export or save. Empty text is valid. Missing non-whitespace glyphs block export by default; never silently drop characters.
- Glyph editor → select character → add artwork variant → set baseline/advance → undo/redo → save revision. Open projects keep their snapshot, never change without explicit refresh.
- Scan import → choose generated template → preview detection → review mapping → accept/reject → import atomically. No automatic irreversible replacement.
- Reopen project offline without original profile; use frozen scene, with explicit action to regenerate from current profile.

## Non-functional requirements
- Responsive UI; progress/cancel for expensive tasks; diagnostics in Russian/English. No background network, telemetry or cloud dependency.
- Reproducible same-version generation; explicit new seed for new artistic variant. Cross-platform render pixels need not be identical; canonical scene should be stable within documented tolerances.
- User data stored outside install directory. No destructive operations without confirmation; recover last valid save.
- Physical print dimensions correct; no rasterization of vector glyphs in SVG/PDF unless explicit supported fallback (warn).
- Disclosure: preview and exports identify digital generation, e.g. visible small footer “Digitally generated handwriting artwork” and metadata when supported; localized footer on Russian projects. No hidden-source substitution for signatures or official records.

## Out of scope for v1
Cloud accounts, collaboration, mobile, browser, neural model training, OCR of arbitrary handwritten prose, handwriting authentication, signature reproduction, automatic imitation of third parties, full office-suite formatting, comprehensive Unicode bidirectional layout, plugin ABI, GPU-specific rendering and arbitrary SVG features.

## Acceptance
Each milestone must satisfy ROADMAP and QA. Target platforms Windows x64 first, Linux and macOS CI when supported by available toolchains; do not claim verification on platforms not exercised. Any new product decision must be recorded rather than assumed.
