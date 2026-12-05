# M5 Glyph Editor design

## Intent

Add a native editor for the authored glyph data used by Handwriting Studio. A user must be able to browse profile coverage, select a character and variant, draw and reshape vector paths, set glyph metrics and paint, undo or redo edits, import a constrained SVG, and save a new profile revision. The editor must keep shipped sample profiles unchanged and must not alter a previously committed project scene until the user explicitly generates again.

## Goals

- Provide a Glyph Editor workspace beside the existing Document workspace.
- Browse glyph keys and show complete/missing coverage; filter by text or Unicode code point.
- Add, edit, and remove per-character variants with stable IDs.
- Draw freehand vector paths, select and move path nodes/control points, and pan/zoom the canvas.
- Show units-per-em, baseline, x-height, ascender, descender, active variant baseline, advance, and ink bounds as guides or measurements.
- Edit stroke/outline kind, fill/stroke colors, stroke width, fill rule, caps, joins, weight, advance, and baseline.
- Bind editor undo/redo and Ctrl+Z/Ctrl+Shift+Z (Ctrl+Y) to a `QUndoStack`; store one command per completed gesture/property change.
- Import only the existing validated SVG subset, report parser errors to the user, and place accepted geometry in profile units.
- Save validated changes as an incremented `.hwprofile` revision through bounded atomic archive writing. Reopen the saved profile and observe the same model and hash.
- Make changed profile metrics and paths available to explicit document regeneration while preserving the currently committed scene.
- Cover editing, invalid geometry, SVG rejection, revision persistence, sample immutability, generation changes, and undo/redo with synthetic tests.

## Non-goals

- Context-specific selection, authored ligatures, join anchors, or cursive joining (M6).
- Scan import/vectorization (M7), backgrounds/presets (M8), arbitrary SVG, raster painting, or pressure synthesis.
- Replacing/removing a built-in sample profile on disk. Bundled samples are read-only sources; the first save from one writes a user-selected copy.
- A general local catalog/index or profile search service (M8).
- Automatic document regeneration when profile content changes.

## Current repository facts

- `ProfileSnapshot`, `Glyph`, `GlyphVariant`, and `StyledPath` are value types; profile snapshots passed to generation are `shared_ptr<const ...>`.
- `validate_snapshot` enforces non-empty variant IDs, supported path/style data, positive weight, metric bounds, and at least one styled path per committed variant. Geometry validation rejects malformed command sequences and non-finite/out-of-range values.
- `read_svg(span<byte>, SvgLimits)` already parses only the allow-listed static SVG subset and returns validated paths plus a viewBox.
- `serialize_profile_snapshot` produces canonical `.hwprofile` members and hashes; `write_zip_archive_atomically` provides bounded same-directory staging and atomic replace; `load_profile_entries` uses the same loader validation as profile files.
- The main window currently owns profile choices, the document scene view, generation coordinator, and project save/open. The profile picker contains bundled samples; no glyph editing surface exists.
- A glyph key with zero variants is valid in the current profile schema and represents missing coverage; deleting its last variant can therefore be an intentional, undoable edit.
- `ProfileChoice` currently has no source provenance. Bundled/read-only versus user-writable status and an optional source path must be made explicit before adding profile Save actions.
- The CMake project requires Qt 6.12.0 only in `hw_render_qt`, `hw_widgets`, the desktop application, and GUI tests. Qt undo support is available through the already-linked Widgets/Gui modules.
- Existing application project snapshots embed a profile independently from the frozen scene. Scene profile identity is retained separately so editing a profile cannot silently rewrite a saved scene.

## Approaches considered

1. **Profile-value editor with a custom-painted canvas and Qt undo commands (selected).** Keep the canonical editable data as validated `ProfileSnapshot`/`StyledPath` values. A small Qt-free editing session owns a draft and exposes checked operations; `QUndoStack` commands apply one semantic change at a time. A custom `QWidget` paints those values, guides, nodes, and selection directly. This follows the existing immutable model, avoids duplicating artwork in a graphics scene, and lets tests inspect the same geometry that profile serialization and generation use. It requires explicit coordinate transforms and node hit testing.
2. **QGraphicsScene item editor.** Use `QGraphicsPathItem` objects as the editable source and convert them back to geometry values when saving. This supplies built-in transforms and selection, but makes a second scene graph authoritative and risks divergence in fill/stroke/path-command semantics. Existing `SceneView` is read-only and does not provide profile-unit editing.
3. **External SVG editing workflow.** Export a glyph to a temporary SVG and launch a separate editor. This avoids in-app node editing but breaks the native workflow, does not meet the undo/redo and tablet canvas acceptance, and would make save/reopen validation indirect.

Choose approach 1. The application model remains Qt-free, while painting, pointer gestures, keyboard routing, file dialogs, and `QUndoStack` remain in `hw_widgets`.

## Proposed behavior and boundaries

### Workspace and browser

- Put Document and Glyph Editor in tabs in the main workspace.
- The editor browser shows the selected profile, a text/code-point filter, glyph-key list, per-key variant list, and a coverage count. A visible coverage-target selector makes the denominator explicit: current profile keys, Russian alphabet, English alphabet, digits, or unique glyph keys in the active document. Absent target keys appear as missing rows; a profile key with zero variants is also marked missing. The editor does not invent fallback artwork.
- Selecting a glyph/variant loads its value into the canvas and metric controls. Add Variant starts a temporary draft with a new stable ID; an empty draft is not inserted into a valid profile snapshot and cannot be saved or used for generation until it has valid geometry.
- Remove Variant requires a confirmation. Removing the final variant keeps the glyph key and marks it as missing coverage. Undo can restore the removed value.

### Canvas and geometry

- The custom canvas maps glyph em units to logical pixels around the visible units-per-em square. It paints the background, metric guides, advance guide, fill/stroke paths, selected anchors/control points, and hover feedback.
- Pen gestures record a finite sequence of `MoveTo`/`LineTo` commands in profile units and commit once on release. A stroke variant uses the selected stroke style; an outline variant closes a drawn contour and uses fill. Empty/cancelled gestures add no model data.
- Node mode hit-tests endpoints and quadratic/cubic control points. A drag changes only the selected coordinate and creates one undo command on release. Existing `geometry::validate_styled_path` and `profile::validate_snapshot` decide whether a completed edit can publish.
- Middle-button drag or Space+left drag pans. Wheel zoom is centered on the pointer; fit/reset restores the full em square and guides. All interaction coordinates convert through one tested canvas transform.
- Imported SVG geometry is parsed by `read_svg`. On acceptance it is uniformly scaled by `units_per_em / max(viewBox.width, viewBox.height)` and centered in the em square; unsupported or invalid SVG displays the structured parser error and is not inserted.

### Editing, undo, and profile commit

- A Qt-free `ProfileEditSession` starts from a const snapshot, retains the base revision, and owns a mutable draft. It exposes checked add/replace/remove variant and metric operations plus validation; it never mutates the input snapshot.
- `QUndoCommand` instances call those operations with before/after values. Pointer motion previews do not push commands; release pushes one command. Selection changes do not dirty the profile.
- A successful save increments the base profile revision exactly once, serializes the candidate, reloads those canonical in-memory entries through `load_profile_entries` to validate and calculate the new content hash, writes `.hwprofile` atomically, and returns that immutable snapshot. A failed validation/write leaves the base snapshot and destination intact.
- `ProfileChoice` carries an optional source path and read-only provenance. Built-in profiles cannot be saved over their resource directory; Save from a built-in profile always chooses a new `.hwprofile` destination. An explicitly opened user profile can save atomically to its own path or use Save As.
- Editing updates the main window's active profile value for an explicit Generate action. The visible/committed scene remains frozen. Saving a project before Generate stores the current profile plus the old scene identity; reopening still restores the old scene without generation.
- Undo history becomes clean after a successful profile save. The saved profile is re-openable through the editor's Open Profile action and participates in project embedding.

### Error handling and accessibility

- No malformed or incomplete variant is silently discarded. The canvas displays validation errors with an actionable field/command location; file errors identify the path and structured cause without logging source artwork.
- Provide named accessible buttons/actions, keyboard traversal, shortcuts for undo/redo, add/remove variant, pen/select/pan tools, and fit canvas. UI text is translatable English/Russian.
- Canvas operations and file loads are bounded by the current SVG/profile limits. No network, arbitrary external-resource loading, or background work on widget objects.

## Acceptance mapping

- Add/edit/remove and undo/redo: application-session unit tests plus widget interaction tests.
- Save/reopen/revision/hash: real `.hwprofile` archive integration tests and editor workflow tests.
- No sample corruption: compare bundled fixture bytes before/after edits and saves to a separate user destination.
- Baseline/advance effect: generate before and after a metric change with a fixed synthetic profile/text/seed and compare the resulting placement geometry; no automatic generation is triggered by editing.
- Empty variant and invalid path: session/validation tests reject commit while leaving the base snapshot intact.
- SVG errors: invalid, oversized, unsupported and valid synthetic SVG imports have explicit outcomes.
- Tablet: perform a native pen smoke only if the available host exposes tablet hardware; otherwise record that limitation without substituting mouse tests.

## Decisions left to implementation

- Use a custom `QWidget` canvas rather than `SceneView`; the editor has different units, interaction, selection, and node behavior.
- Keep editor session code Qt-free in `hw_application`; GUI undo commands are adapters over the session.
- Store imported/drawn path data as native `StyledPath` commands and use the existing `.hwprofile` serializer as the only durable source of truth.
- Treat bundled sample profiles as read-only; user profile replacement is atomic and explicit.
- Do not auto-generate on edit; expose changed artwork to the existing Generate action.
