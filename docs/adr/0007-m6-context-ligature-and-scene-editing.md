# ADR 0007: Authored cursive composition and persistent scene edits

- **Status:** Accepted
- **Date:** 2026-12-04
- **Decision owners:** Handwriting Studio project

## Context

M6 adds connected artistic composition to the existing deterministic scene generator. The system must preserve authored artwork, Unicode source mapping, explicit user control, offline project reopening, and the architecture rule that profile/engine/application models stay Qt-free. It must also leave a safe discrete result when a contextual form, ligature, or join is unavailable.

Manual placement changes create a second concern: the preview, saved project, and every exporter must refer to the same exact scene, and undo must not accumulate floating-point error.

## Considered options

### Infer joins from proximity

Rejected. Distance between outlines does not identify intended pen motion, can join unrelated symbols, and makes results depend on geometry heuristics. It would make unsupported cases difficult to explain and reproduce.

### Store joined forms as synthetic glyph keys

Rejected. Synthetic keys blur the distinction between a source glyph and a ligature, complicate profile coverage and editing, and risk losing the original multi-key UTF-8 source range. They also duplicate an existing authored profile concept.

### Explicit profile ligatures and anchors

Chosen. The author supplies stable ligature IDs, ordered source-key sequences, variants, and optional entry/exit anchors. Contexts, preset bounds, and explicit fallback rules determine when the materialized geometry may be used.

### Regenerate scene edits from source settings

Rejected. Regeneration may select different variants, geometry, or placements. It cannot provide exact undo/redo or preserve a frozen project result.

### Store exact scene item snapshots for moves

Chosen. A Qt-free `SceneEditSession` validates edits on a copied scene, while the Qt adapter stores before/after item snapshots in one `QUndoCommand` per completed drag. The scene keeps stable placement IDs and source ranges.

## Decision

Profile JSON and SVG remain the canonical authoring boundary. `.hwprofile` v2 stores presets, contextual variant tags, optional entry/exit anchors, and ligature definitions under stable IDs. `hw_io` applies the existing archive/SVG/path limits and rejects unknown or invalid data. V1 profiles remain readable.

`hw_engine` resolves a context-specific variant, then an unrestricted variant, and falls back to the full authored set if the context is unavailable. It matches the longest ligature inside a logical word and never consumes across whitespace, a line break, a missing key, or a soft-wrap boundary. A ligature that cannot fit the content width expands into discrete source glyphs. All items retain byte ranges into the original UTF-8 text.

Anchor correction is opt-in through a selected stable preset ID. The preset bounds the maximum correction as well as scale, shear, and tracking. The engine aligns only adjacent exit/entry anchors inside a word and leaves items discrete if anchors are missing or the correction exceeds the bound. Empty preset selection uses numeric controls and applies no authored join correction.

`.hwscene` v2 writes nonzero placement IDs as canonical decimal strings, item kinds, ligature IDs, and preset ID. The v1 decoder remains and assigns deterministic placement IDs. `.hwproject` stays at v1 and stores the frozen materialized scene. Opening and saving it does not regenerate geometry.

The application edit session translates only a validated candidate copy in page millimeters, recalculates ink bounds, and rejects geometry outside physical page bounds. The view commits one QUndoCommand after a drag; undo and redo restore exact item snapshots. `GenerationCoordinator` accepts the edited immutable scene so save, preview, and export all consume the same result.

## Limits and compatibility tradeoffs

- Joins are authored artistic composition; the system does not infer cursive motion or claim that generated output is an original handwritten source.
- Supported sequences use validated stable IDs and 2–32 existing glyph keys. Full shaping and RTL remain outside scope.
- Context fallback may choose any authored variant when the requested context is absent; deterministic seeding remains the deciding rule.
- A scene item is moved as a whole. Path-node editing of generated placements and baseline/advance reflow are not part of M6.
- Old profile and scene inputs remain readable. Current writers use v2; the project archive stays v1 to preserve its existing container contract.

## Validation evidence

Implementation follows the M6 plan in `docs/plans/M6-artistic-cursive.md`. Task 6 passed 47/47 focused GUI, renderer, and project-store tests. Tests cover preset persistence, selecting by persistent ID, a page-space drag, exact scene JSON restoration on undo/redo, stable ID/position on `.hwproject` save/reopen, disclosure after editing in SVG/PDF/PNG, and disabling placement adjustment for invalid overflow scenes while preserving editing for valid missing-glyph scenes.

The deterministic synthetic comparison is `out/qa/m6-cursive-comparison.png`; it is rendered through the shared `paint_page` path with seed 42. The generator verifies two discrete glyphs, one authored ligature, and a 2.52 mm bounded anchor shift; the inspected image shows the three outcomes and disclosure. After final review fixes, the clean matrix passed on arm64 macOS with Apple Clang 21.0.0.21000101: dev 151/151, release 151/151, sanitize 151/151, gui-dev 193/193, gui-release 193/193 with no skips. The first fresh dev CTest attempt exposed a stale CLI schema-version assertion; after the test was updated to schema v2 and rebuilt, the full dev run passed. Review regressions now reject v2 contexts in v1 profiles, require decoded item/page bounds to match path geometry, report page overflow, and gate placement adjustment on scene-edit session eligibility. Final independent review found no Critical or Important findings. `git diff --check`, the Qt-free `hw_engine_tests` dependency check, and the 11-file synthetic fixture hash comparison also passed.
