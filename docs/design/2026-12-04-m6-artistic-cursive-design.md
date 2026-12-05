# M6 Artistic Cursive Layout Design

## Intent

Add deterministic, authored cursive composition to the existing local typography editor. Profiles may contain context-specific glyph variants, explicit ligature sequences and optional entry/exit anchors. Named profile presets bound variation and anchor alignment. Users may then make reversible, persisted placement adjustments to a generated scene.

## Goals

- Select isolated, initial, medial and final variants using logical glyphs inside whitespace-delimited words.
- Select explicit authored ligatures over consecutive profile glyph keys, choosing the longest matching sequence.
- Keep unmatched or inapplicable text as separate glyphs; never infer or merge arbitrary outlines.
- Align adjacent authored anchors only when both anchors exist, the glyphs are in the same word and the selected preset's correction limit is satisfied.
- Keep all authored SVG-derived geometry immutable while applying bounded, deterministic scene transforms.
- Persist stable scene item IDs, source ranges and adjustments in the existing frozen scene; support undo/redo in the desktop UI.
- Keep Qt out of domain, profile, geometry, Unicode, engine and application targets.
- Retain generated-artwork disclosure through preview, project persistence and export.

## Non-goals

- RTL shaping, general Unicode shaping, automatic ligature invention, inferred pen trajectories, path boolean operations, arbitrary outline deformation, joins across whitespace or line/page breaks, or editing the source SVG in place.
- A font authoring suite or a new profile database.

## Existing repository facts

- `hw_engine` tokenizes longest authored glyph keys and groups tokens into words between whitespace and line-break tokens. `SceneItem` currently has no persistent ID.
- `ProfileSnapshot` currently contains glyph variants and profile hashes; M1 deliberately rejects `anchors` and `ligatures/`.
- `hw_profile` is Qt-free and currently depends only on domain/geometry; Unicode normalization belongs to the `hw_io` profile boundary.
- `.hwprofile` and `hwscene` are strict formats. `.hwproject` freezes the same scene codec and embeds a canonical profile.
- `SceneView` paints one immutable page snapshot. `MainWindow` owns the current generation and project save/open flow.
- The renderer paints both preview and export from the same scene.

## Approaches considered

1. **Explicit authored data and constrained placement (chosen).** Store contexts, sequences, anchor points and named presets in the profile. The engine performs longest sequence matching within each tokenized word and translates anchored glyph placements only within the selected preset's strict bound. This preserves source geometry and makes unsupported combinations stay discrete.
2. **Automatic joining from outline proximity.** This can make more pairs look connected without author work, but it would guess writing motion from shapes, could distort closed paths, and would not provide reliable authored source mapping. It conflicts with the repository's source-art and geometry constraints.
3. **Encode ligatures as synthetic glyph keys.** This reuses the current trie, but loses the distinction between a source glyph and a matched sequence and makes source-range and profile validation rules unclear. It is rejected.

## Decisions

### Context and ligature selection

1. Normalize the input as today, then tokenize it into longest glyph-key tokens. Whitespace, tabs, line breaks, unsupported controls and missing glyphs split words and reset context.
2. A single glyph token in a word has `isolated`; otherwise the first has `initial`, interior tokens have `medial`, and the last has `final`. Punctuation remains a glyph token and participates in the same word, matching current tokenization.
3. For a requested context, use variants explicitly containing that context; if none exist, use unrestricted variants (`contexts` empty); if neither exists, use all variants as the discrete compatibility fallback. Weighted selection uses the generation seed.
4. Match ligatures by sequences of at least two glyph keys within a word. Choose the longest match; sequence definitions are unique and stable-ID keyed. A matched ligature consumes those tokens and its source range spans their original UTF-8 bytes. Missing or unsupported matches remain individual glyph or missing-glyph items.
5. Ligatures take precedence over individual contextual glyph selection for their consumed tokens. Context for tokens outside the ligature is still based on the original word boundaries.
6. A chosen ligature is one atomic wrap unit. If a line break is needed, move the whole unit when it fits on a fresh line. If the unit itself is wider than the usable line, expand that ligature to its original glyph tokens and use the existing discrete long-word splitting behavior. This keeps a ligature's source range on one line whenever feasible and preserves an explicit discrete fallback.

### Authored anchors and bounded presets

- A variant may carry a finite entry anchor, exit anchor, both or neither in profile em coordinates. Only a left variant's exit and a right variant's entry form a join.
- A profile preset selects hard-bounded scale, shear, tracking and maximum anchor correction values. Presets cannot exceed scale `[0.8, 1.2]`, shear `[-0.15, 0.15]`, tracking `[-0.1em, 0.2em]`, or anchor correction `[0, 0.12em]`. Zero correction disables joins.
- After variants and their deterministic transforms are chosen, align the current glyph's entry anchor to the preceding glyph's exit anchor by translating the current placement. Carry that translation into the next pen position. If the correction exceeds the preset bound, omit the join and keep both glyph placements discrete.
- Alignment is computed within a prepared word before line wrapping, so measured word width includes horizontal corrections. A word split by line wrapping is laid out as discrete segments across the boundary; no correction crosses the break.
- Translation preserves every path command and fill rule, including `ClosePath`. Anchor coordinates and transformed geometry are validated for finite values and configured geometry limits.

### Profile, scene and project formats

- Upgrade `.hwprofile` writing to format version 2. The reader continues to accept v1 and v2; v1 retains its existing behavior and cannot contain ligatures/anchors. V2 adds optional profile presets, `anchors` on glyph/ligature variants and `ligatures/<id>/metadata.json` plus bounded SVG members. Unknown fields, duplicate IDs/sequences (including NFC-equivalent input sequences), unsafe entry names, invalid references and resource-limit violations remain errors.
- Keep `hw_profile` independent of `hw_unicode`: in-memory validation checks exact sequence uniqueness and references to existing keys; `hw_io` normalizes v2 sequence keys and rejects NFC-equivalent duplicates before constructing a snapshot.
- Introduce `LigatureDefinition { id, sequence, variants }`, reusing validated glyph-variant geometry/metrics while keeping the definition's source key sequence explicit.
- Increment the generation algorithm version to 2 and the scene JSON schema to 2. V2 items store a nonzero 64-bit placement ID (as a decimal string), `kind` (`glyph`, `ligature` or `missing_glyph`), and optional ligature ID. IDs are assigned deterministically in page/item order and preserved when a scene is edited.
- Continue decoding `hwscene` v1. On legacy decode, assign deterministic IDs in page/item order. Serialization emits current schema v2. A frozen scene keeps the algorithm version with which it was generated; project load does not regenerate it.
- Continue loading `.hwproject` v1. When its stored generation settings name algorithm version 1, migrate the editable settings to version 2 while keeping the old frozen scene's algorithm version and geometry intact. A new explicit Generate is the only operation that replaces that scene.
- Profile serialization writes canonical SVG path geometry, never the original source file bytes. Import/edit/save operations never target the bundled source sample.

### Scene editing and UI

- Add a Qt-free `SceneEditSession` that owns a copy of a validated `Scene` and translates one item by a finite delta while keeping its ID and source mapping. It also restores a prior item snapshot for exact undo/redo; a restore must retain the target's ID, kind, profile references and source mapping. Recompute item bounds and affected page ink bounds; reject edits whose transformed ink leaves the physical page. The manual page-space move has no anchor-correction limit because it is an explicit user action; geometry coordinates and physical page bounds remain enforced.
- The Document Studio adds an explicit placement-adjust mode, selects items by ID, and translates by mouse drag. `QUndoStack` commands apply/revert the same bounded translation. The project saves the edited scene as its frozen artwork; reopening retains IDs and positions.
- `ProfileEditSession` exposes `add_ligature(LigatureDefinition)`, `replace_ligature(id, LigatureDefinition)` and `remove_ligature(id)`, each with complete-candidate validation and transactional failure.
- The Glyph Editor exposes context category selection and entry/exit anchor fields, with each profile edit as one undo command. A Ligature Editor view supports sequence entry, stable ID/variant metadata, importing authored SVG through the existing constrained reader, drawing with the existing canvas, and undo/redo. Only explicit profile Save publishes the revision.
- A profile preset selector is added to Document Studio. Selecting a preset records its ID in generation/project settings; an empty ID continues to use the explicit current numeric settings with joins disabled.

## Compatibility and migration

The profile writer emits v2 after this milestone. The loader accepts v1/v2; old profiles remain unchanged when only loaded. The project archive stays at version 1 because the embedded scene codec and profile codec are individually versioned and strictly readable. Legacy scene v1 values remain frozen and project-open behavior stays offline. M6-generated scene v2 data carries stable IDs required for selection and adjustment.

## Validation

- Core tests cover context precedence/fallback, longest ligature selection, source byte ranges with NFC, no matching across spaces/tabs/CRLF, missing-glyph fallback, deterministic output, preset limits, anchor bound fallback, stable IDs, scene-edit bounds/undo-compatible inverse operations, closed-path preservation and legacy scene/project decode.
- Profile I/O tests cover v1 read compatibility; v2 canonical write/read; duplicate sequences/IDs; malformed anchors; traversal; unknown fields; oversized ligature SVG and aggregate path commands; source-file byte preservation.
- Widget tests exercise context/anchor/ligature editing and undo/redo, scene selection/drag/undo, save/reopen with stable item IDs, and disclose the edited output on export.
- Visual QA uses only synthetic authored artwork and renders discrete fallback beside authored ligature/anchor composition through the shared renderer. Compare geometry and a rendered PNG, inspect it during the milestone, and retain the command and artifact location in the M6 plan/status.
- Run core Debug, Release and ASan/UBSan; GUI Debug and Release; `ctest`; `git diff --check`; verify `hw_engine_tests` has no Qt dependency.

## Open questions

None block implementation. Ligature wrapping is atomic when feasible and expands to discrete glyphs only if the ligature itself cannot fit on a usable line. Manual movement is bounded by page geometry, not the smaller join-anchor correction limit; undo restores saved item snapshots so repeated float translations do not accumulate rounding error. The chosen limits and v2 schema are implementation calls derived from M6's requirements and existing resource limits; they will be recorded in ADR 0007 and the M6 execution plan.
