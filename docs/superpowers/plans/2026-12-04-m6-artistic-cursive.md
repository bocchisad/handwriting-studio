# M6 Artistic Cursive Layout Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use `superpowers:executing-plans` to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add authored contextual variants, ligatures, bounded anchor joins, profile presets and reversible, persistent scene placement edits.

**Architecture:** Extend immutable Qt-free profile and scene values. Keep profile/archive parsing in `hw_io`, deterministic composition in `hw_engine`, scene codec/edit session in `hw_application`, and put authoring and interaction in `hw_widgets`. The shared renderer remains the only preview/export geometry path.

**Tech Stack:** C++23, Qt 6 Widgets/Qt Test, CMake/Ninja, vcpkg, GoogleTest, nlohmann/json, existing SVG parser and geometry library.

**Spec:** `docs/superpowers/specs/2026-12-04-m6-artistic-cursive-design.md`

## Global Constraints

- C++23 with RAII, standard library types and explicit ownership.
- Domain and geometry targets must not depend on Qt or GUI types.
- Source of truth is canonical SVG plus JSON; generated project contains an immutable resolved scene and enough profile data to reopen offline.
- Generation takes an explicit seed and algorithm version; do not use global mutable RNG.
- Only constrained static SVG is supported; reject unsafe XML, external resources, unsupported features, malformed paths and archive traversal; resource limits are mandatory.
- Preserve source artwork; never modify bundled synthetic or user profile files in place.
- Visual typography remains bounded and user-controllable; generated artwork keeps its disclosure.
- Do not commit changes unless requested; this repository instruction overrides the plan template's usual commit checkpoint.

## Review Focus

- **A ligature crosses whitespace, a hard break or a soft-wrap boundary:** it must not match across words/lines; if the ligature itself is too wide, discrete source glyphs must remain available for wrapping.
- **An NFC-normalized source sequence maps to original UTF-8:** scene source ranges must span original bytes, including multibyte and combining sequences.
- **An authored context is unavailable:** generation must use the documented unrestricted/all-variant fallback, never omit the glyph.
- **Only one side of a join has an anchor or the correction is too large:** preserve both discrete shapes without an inferred join.
- **Manual item movement reaches a page edge:** preserve stable ID/source mapping and reject out-of-page or invalid geometry transactionally.
- **A v1 project is reopened under algorithm v2:** preserve frozen v1 scene geometry and migrate only editable settings until explicit regeneration.
- **Malformed v2 profile data names a ligature member:** reject traversal, duplicate sequence/ID, invalid references, excessive geometry and unknown fields without reading outside the archive or mutating source files.

---

## File Map

- `include/hw/profile/profile.hpp`, `src/profile/profile.cpp`: anchors, ligature definitions, cursive presets and full-snapshot invariants.
- `include/hw/engine/generator.hpp`, `src/engine/generator.cpp`: context resolution, ligature matching, anchor placement, atomic wrapping, persistent item IDs and preset resolution.
- `src/io/profile_loader.cpp`, `src/io/profile_writer.cpp`: `.hwprofile` v2 read/write and bounded ligature member handling.
- `include/hw/application/profile_edit_session.hpp`, `src/application/profile_edit_session.cpp`: transactional ligature edits.
- `include/hw/application/scene_codec.hpp`, `src/application/scene_codec.cpp`, `src/application/project_store.cpp`: `hwscene` v2 IDs, v1 decode and old-settings migration.
- `include/hw/application/scene_edit_session.hpp`, `src/application/scene_edit_session.cpp`: Qt-free copy-on-edit scene placement API.
- `include/hw/ui/glyph_editor.hpp`, `src/ui/glyph_editor.cpp`, `include/hw/ui/glyph_canvas.hpp`, `src/ui/glyph_canvas.cpp`: context/anchor controls and ligature authoring with undo, SVG import and canvas drawing.
- `include/hw/ui/ligature_editor.hpp`, `src/ui/ligature_editor.cpp`, `CMakeLists.txt`: focused ligature editor view and GUI target registration.
- `include/hw/ui/scene_view.hpp`, `src/ui/scene_view.cpp`, `src/ui/main_window.cpp`: item selection, placement mode, drag undo and preset selection.
- `tests/unit/profile_tests.cpp`, `tests/unit/profile_edit_session_tests.cpp`, `tests/unit/engine_tests.cpp`, `tests/unit/scene_codec_tests.cpp`, `tests/unit/application_tests.cpp`, `tests/integration/profile_loader_tests.cpp`, `tests/integration/profile_writer_tests.cpp`, `tests/integration/project_store_tests.cpp`, `tests/integration/widgets_tests.cpp`, `tests/unit/render_tests.cpp`: focused regression coverage.
- `examples/m6-cursive-profile/`: synthetic contextual, ligature, anchor and preset data used by integration and visual QA.
- `docs/adr/0007-m6-context-ligature-and-scene-editing.md`, `docs/ENGINE.md`, `docs/FORMATS.md`, `docs/UI.md`, `docs/QA.md`, `STATUS.md`: decisions, schema/pipeline behavior, usage, QA evidence and gate status.

## Interfaces

- `profile::JoinAnchors` stores optional `geometry::Point` entry and exit anchors in source profile units.
- `profile::LigatureDefinition` stores a stable ID, an ordered vector of at least two existing glyph keys, and weighted `GlyphVariant` geometry.
- `profile::CursivePreset` stores stable ID/name and bounded min/max scale, shear, tracking-in-em and maximum join correction in em.
- `ProfileSnapshot` adds `presets` and `ligatures`; `GenerationSettings` adds an optional `cursive_preset_id` (empty means current explicit numeric ranges and joins disabled).
- `engine::SceneItem` adds a nonzero `uint64_t placement_id`, explicit glyph/ligature/missing kind and optional `ligature_id`. Item IDs are unique within the scene and serialized as unsigned decimal strings.
- `ProfileEditSession::add_ligature(LigatureDefinition)`, `replace_ligature(id, LigatureDefinition)` and `remove_ligature(id)` validate a complete candidate and leave the existing draft unchanged on failure.
- `application::SceneEditSession::begin(shared_ptr<const engine::Scene>) -> Result<SceneEditSession>`, `scene() const -> const engine::Scene&`, `translate_item(uint64_t, geometry::Point) -> Result<void>`, and `restore_item(uint64_t, const engine::SceneItem&) -> Result<void>` mutate only a validated draft copy. Restore requires identity/source fields to match the target and supports exact undo/redo. Both preserve source mapping and stable ID; page ink bounds are recomputed.
- `.hwprofile` writer emits v2, reader accepts v1 and v2. `hwscene` writer emits v2, reader accepts v1 and v2. `.hwproject` stays v1 and loads old settings with algorithm 1 by updating only the editable settings to algorithm 2; the frozen scene version is retained.

## Tasks

### Task 1: Add profile models, validation and v2 storage

**Files:** profile types/validation; profile reader/writer; profile edit session; profile and profile-I/O tests; synthetic M6 fixture.

- [x] Add profile validation tests for unique stable preset/ligature IDs, unique ligature key sequences, sequence length 2..32, referenced glyph keys, finite bounded anchors, and hard preset ranges. Run `cmake --build --preset dev --target hw_profile_tests hw_profile_loader_tests` and `ctest --preset dev -R 'ProfileTests|ProfileLoaderTests'` to confirm new cases fail.
- [x] Add `JoinAnchors`, `LigatureDefinition`, `CursivePreset`, `ProfileSnapshot::ligatures/presets`, and optional anchors on `GlyphVariant`; keep existing aggregate initializers source-compatible with defaulted trailing members.
- [x] Implement complete-snapshot validation. Bound anchor coordinates to `[-2 * units_per_em, 2 * units_per_em]`; reject non-finite/out-of-range values. Require 2..32 sequence entries, exact unique sequences and references to existing glyph keys; keep NFC-equivalent sequence detection in `hw_io` so `hw_profile` remains independent of `hw_unicode`.
- [x] Add reader tests for a v1 profile, a v2 profile with presets/anchors/ligatures and SVG geometry, plus traversal, duplicate IDs/sequences (including NFC-equivalent sequences), unknown fields, missing SVG member and oversize/invalid geometry. Re-run `hw_profile_loader_tests`.
- [x] Read `format_version` 1 or 2 in `profile_loader.cpp`; only v2 may contain preset data, anchors and `ligatures/<id>/metadata.json`. Apply archive, entry, SVG-byte and aggregate path-command limits to ligature artwork as for glyph artwork.
- [x] Add writer round-trip tests proving v2 canonical output sorts stable IDs, writes anchors and ligature data, reloads to the same semantic snapshot, and leaves input profile bytes unchanged. Run `hw_profile_writer_tests` and `hw_project_profile_archive_tests`.
- [x] Write profile archives as `format_version: 2`; serialize canonical static SVG paths, presets and anchors. Continue reading legacy v1 profiles.
- [x] Add `ProfileEditSession` add/replace/remove ligature operations using candidate-copy validation; test rejected edits leave the prior draft unchanged. Re-run `hw_profile_edit_tests`.
- [x] Add a small `examples/m6-cursive-profile/` with initial/medial/final/isolated variants, one authored `ab` ligature, entry/exit anchors and two safe presets. Test it through the real loader and writer.

### Task 2: Implement deterministic context, ligature and anchor composition

**Files:** engine model and generator; engine tests; CLI generation tests where needed.

- [x] Add failing engine tests for context-specific variant choice, unrestricted preference, all-variant compatibility fallback, longest ligature match, source mapping, no whitespace/tab/CRLF/soft-wrap crossing, missing-glyph discreteness, anchor alignment within limit and discrete fallback above it. Run `hw_engine_tests` to confirm failure.
- [x] Add preset ID and ligature metadata to engine models; increment `kGenerationAlgorithmVersion` and default settings to 2. Validate selected preset exists and all configured/preset values remain within hard bounds.
- [x] Refactor token grouping so missing glyphs break context and ligature sequences. Determine word context from the original word token indices before ligature consumption.
- [x] Implement longest sequence matching over tokenized glyph keys. Keep a ligature placement as an atomic wrap unit. If the ligature alone exceeds usable line width, replace it with its authored source glyph tokens before existing long-word splitting.
- [x] Select weighted ligature and contextual glyph variants deterministically. Consume random draws in documented token order and preserve same-version repeatability.
- [x] Compute optional adjacent anchor translations after deterministic scale/shear selection. Only align exit-to-entry pairs in one unbroken word, carry the correction into the following pen position, and leave the pair discrete when the preset bound is exceeded.
- [x] Assign monotonically increasing nonzero placement IDs in page/item order. Preserve `ligature_id`, source byte ranges and contextual variant ID on each placed item.
- [x] Test geometric invariants: close commands/fill rules survive transforms, all output coordinates/bounds are finite, and source profile geometry is unchanged. Run `hw_engine_tests` and `hw_cli_generate_tests`.
- [x] Verify fixed text/profile/settings/seed yields identical canonical scene JSON twice; check core target remains Qt-free.

### Task 3: Version scene codec and preserve old projects

**Files:** scene codec, project store, project store/scene codec tests, format docs.

- [x] Add failing codec tests for v2 IDs/kinds/ligature IDs and for v1 scenes whose decoded IDs are assigned deterministically. Run `cmake --build --preset dev --target hw_scene_codec_tests` and `ctest --preset dev -R hw_scene_codec_tests`.
- [x] Emit `hwscene` schema 2 with item ID strings and ligature metadata; parse schema 1 and 2 with strict required/allowed fields, uniqueness checks and bounded unsigned decimal parsing.
- [x] Add project codec tests that load a v1 `.hwproject`, retain its frozen schema-1 scene and geometry, migrate only settings to algorithm 2, then save/reopen while preserving disclosure and item IDs. Run `hw_project_store_tests`.
- [x] Extend project settings JSON with optional `cursive_preset_id`; accept its absence on old v1 projects. Permit frozen scene algorithm versions 1 and 2; use current settings algorithm version only on explicit generation.
- [x] Preserve scene edits in `.hwproject` round trips and verify item IDs remain unchanged after canonical serialize/parse.
- [x] Document compatibility rules and v1/v2 examples in `docs/FORMATS.md`; ensure opening old projects remains offline and never regenerates.

### Task 4: Add Qt-free scene editing session

**Files:** new application header/source, `CMakeLists.txt`, application tests.

- [x] Add failing tests for begin on valid/invalid scenes; lookup and translation by persistent ID; exact item snapshot restore; rejection of zero/unknown IDs, non-finite deltas, out-of-page ink and geometry overflow; unchanged session after failed edits; and page ink-bound recomputation. Run `hw_application_tests`.
- [x] Implement `SceneEditSession` as a value-owned copy with copy-on-edit transactional translation. Recalculate item and page bounds from transformed paths; keep ID, glyph/ligature metadata, baseline, advance and source range consistent.
- [x] Implement `restore_item` with identity/source validation and exact authored item replacement; recompute affected page bounds.
- [x] Add the new source to `hw_application` and verify `hw_application_tests`, `hw_project_store_tests`, plus `ninja -t query hw_engine_tests` show no Qt dependency.

### Task 5: Expose profile editing for contexts, anchors and ligatures

**Files:** Glyph Editor and canvas UI; widget tests.

- [x] Add widget tests for applying/undoing context category and anchor changes, creating a ligature from an explicit key sequence, drawing/importing its SVG geometry, saving/reopening its profile and rejecting invalid sequences without draft corruption. Run focused `hw_widgets_tests` cases to confirm failure.
- [x] Add context controls and finite x/y entry/exit anchor controls to glyph variant properties; apply each property group as one `QUndoStack` command.
- [x] Add a Ligature Editor view backed by `ProfileEditSession`: sequence entry, stable definition/variant IDs, metrics and style properties, existing canvas drawing, constrained SVG import, and undo/redo. Enforce explicit Save as the only publication path.
- [x] Show exact validation errors from profile rules and keep Generate/profile save fail-closed when canonical publication fails.
- [x] Re-run focused widget tests, full `hw_widgets_tests`, `hw_profile_edit_tests`, and `hw_profile_writer_tests`.

### Task 6: Add document presets and manual scene placement editing

**Files:** `SceneView`, main window, widget/application tests, project persistence.

- [x] Add widget tests for profile preset selection, selecting an item by persistent ID, drag translation, undo/redo using exact before/after item snapshots, save/reopen with stable ID and position, and export disclosure after a manual edit. Confirm failures before implementation.
- [x] Add a preset selector that stores the chosen stable ID in generation settings; empty selection uses the current numeric ranges and disables authored anchor correction.
- [x] Add explicit placement-adjust mode and item hit testing. Convert viewport drag deltas to page millimeters and commit one `SceneEditSession` operation per completed drag.
- [x] Wrap each scene movement in a `QUndoCommand`; undo restores the saved item snapshot and redo restores its after snapshot, avoiding floating-point drift. Update preview, current project snapshot and export source from the edited immutable scene copy.
- [x] Save and reopen the edited scene through the existing `.hwproject` codec. Verify stable placement IDs and visible/metadata disclosure remain intact in SVG/PDF/PNG tests.
- [x] Re-run focused GUI tests and full `hw_widgets_tests`, `hw_render_tests`, `hw_project_store_tests`.

### Task 7: Visual QA, documentation and milestone gate

**Files:** synthetic example/render test or QA artifact; ADR 0007; engine/format/UI/QA docs; plan tracker; `STATUS.md`.

- [x] Add a deterministic synthetic visual comparison of discrete fallback, ligature selection and anchor-aligned composition using the shared scene renderer. Save the rendered output under `out/qa/m6-cursive-comparison.png`, inspect it with the image viewer, and record the exact generation/render command and observed differences. Do not create an expected image by reading runtime output back as its own golden.
- [x] Write ADR 0007 with motivation, the considered automatic-join and synthetic-key alternatives, chosen data/format/scene boundaries, limits, compatibility tradeoffs and actual validation evidence.
- [x] Update `docs/ENGINE.md`, `docs/FORMATS.md`, `docs/UI.md`, `docs/QA.md`, `README.md`, `PLANS.md` and `docs/plans/M6-artistic-cursive.md` with selection, fallback, preset, editing, versioning and usage details.
- [x] Run clean `dev`, `release`, `sanitize`, `gui-dev` and `gui-release` configure/build/CTest gates. Record exact totals and skips, not estimates.
- [x] Run `git diff --check`; verify `hw_engine_tests` dynamic dependencies contain no Qt using `otool -L`; confirm the M6 synthetic fixture bytes are unchanged after all test runs.
- [x] Update `STATUS.md` with observed results. The first fresh dev CTest exposed one stale `hwscene` v1 CLI assertion; the test now checks schema 2 and placement IDs, and the rerun passed. All final Roadmap gates pass.

## Failure and rollback handling

- Keep all geometry edits on validated copies; a failed profile or scene edit must leave the prior snapshot unchanged.
- Never rewrite the fixture source files during tests; canonical saves target a temporary/user profile destination.
- Reject invalid archive members and schema fields at load boundaries; do not silently drop unknown v2 data.
- If a schema or project compatibility test fails, keep the previous scene/profile revision intact and fix compatibility before marking M6 complete.
- If any build matrix leg fails, preserve the actual failing result in the tracker/STATUS and do not proceed to M7.

## Open questions

None. The builder-check review questions were resolved in the design: ligatures are atomic when they fit and expand to discrete keys only when individually too wide; manual movement is constrained by physical page bounds and geometry limits.

## Decision log

- Use explicit authored ligature sequences and anchors, not proximity-based inferred joining.
- Keep canonical SVG/profile geometry separate from scene placements.
- Use `.hwprofile` v2 and `hwscene` v2 with v1 readers; retain `.hwproject` v1 and preserve its frozen scene.
- Preserve a deterministic discrete fallback for unavailable contexts/joins/ligatures.
- Do not create commits or push without an explicit repository workflow request.

## Progress

- [x] M6 design and builder check completed; ambiguity calls recorded in the design.
- [x] Task 1 complete; the focused dev gate passed 49/49 tests.
- [x] Task 1 complete; the focused dev gate passed 49/49 tests.
- [x] Task 2 complete; the focused dev gate passed 31/31 tests and `ninja -t query hw_engine_tests` showed no Qt dependency.
- [x] Tasks 3–7 complete; all five clean build matrix gates passed.

## Final acceptance and remaining work

M6 acceptance is satisfied after the clean core Debug/Release/ASan-UBSan and GUI Debug/Release matrix, visual QA inspection, `git diff --check`, Qt-free engine link check, and unchanged fixture hash check. M7 can start now.
