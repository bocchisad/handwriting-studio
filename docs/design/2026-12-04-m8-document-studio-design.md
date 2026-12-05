# M8 Document Studio Design

**Status:** design recorded; implementation is authorized by the active M1–M9 goal.

## Intent

Complete the existing document workflow so users can set a physical page size, choose a useful page background, switch the interface between Russian and English, and export the same generated scene from the command line. Existing project files must remain offline, portable, and readable; preview and export must keep using the same materialized scene and rendering behavior.

## Current facts

- A4, A5, and Letter presets, margins in millimeters, line height in millimeters, cursive presets, recent projects, glyph search, and cancellable GUI generation/export already exist.
- The document UI has no custom width/height controls or page background control. `RenderOptions` paints a solid color and is shared by preview and exporters.
- `.hwproject` version 1 stores generation settings, a frozen scene, and an embedded profile. Its strict reader rejects unknown members.
- `hwcli` currently validates profiles and writes generated `hwscene` JSON. Qt rendering lives in `hw_render_qt`, which is only built by GUI presets.
- UI wording currently selects Russian from the system locale and otherwise English. There is no user preference.
- The engine and document store already bound generation to 100 pages by default; renderer and project limits also cap pages at 100.

## Goals

- Blank, ruled, and grid backgrounds with an editable page color, rendered consistently in preview, SVG, PNG, and PDF.
- A4/A5/Letter and custom width/height values in millimeters, persisted with the project.
- Strict, backward-compatible project appearance persistence: new saves use `.hwproject` v2; v1 files load with a white blank page.
- A persistent RU/EN setting accessible from the desktop UI. It takes effect on the next launch so all existing widgets and dialogs use one language consistently.
- CLI PDF export for every page, and SVG/PNG export for an explicitly selected page, using `engine::generate` and the existing renderer.
- CLI progress, cooperative cancellation, safe default refusal to overwrite, and an explicit `--force` override.
- Keep existing recent-file and glyph-search features, add keyboard shortcuts and accessibility checks for primary document actions, and exercise layouts at supported scale factors.
- Verify an exact 100-page document/export and the existing upper bound.
- Preserve offline behavior and keep SQLite deferred unless measured catalog evidence requires it.

## Non-goals

- SQLite catalog/index, cloud sync, network access, auto-update, plugin ABI, font installation, auto-translation, or a broad redesign of the editor.
- Multi-page raster/vector bundles from one CLI output argument; the CLI selects one SVG/PNG page, while PDF contains every page.
- Immediate in-place language retranslation. A selected language is saved immediately and takes effect after relaunch, which avoids a mixed-language UI and protects unsaved editor state.

## Approaches and calls

### Page appearance

1. Put background settings in `GenerationSettings`. This is simple to persist but mixes rendering appearance into deterministic text layout.
2. Add an application-level `DocumentAppearance` value to project snapshots, then adapt it to the Qt renderer. This keeps the engine independent of presentation and gives saved projects an explicit place for document-level style.
3. Store appearance only in `QSettings`. This is simpler but breaks portability and makes reopening a project depend on machine preferences.

**Call:** approach 2. Store a page style enum and RGBA page color in the Qt-free application layer, serialize it in project format v2, and provide the v1 default. The renderer receives that value and uses the same page painter for all output types.

### CLI rendering

1. Add duplicate SVG/PDF/PNG serialization to the core CLI. This would duplicate the validated renderer and risk output drift.
2. Make all CLI builds require Qt. This would remove the existing useful core-only command line.
3. Add a Qt-backed CLI export adapter only when the Qt GUI/render target is enabled.

**Call:** approach 3. Core-only builds retain `validate-profile` and `generate`; Qt-enabled builds add `export` through `hw_render_qt` without another rendering implementation.

### Language selection

1. Rebuild or retranslate every active widget immediately, including secondary editors and dialogs.
2. Save RU/EN in application settings and apply it on the next launch.

**Call:** approach 2. It keeps language consistent across the existing bilingual UI and avoids interrupting an unsaved project. The settings menu will state when the change takes effect.

### Catalog search

1. Add a database-backed project catalog now.
2. Keep recent projects in the existing bounded settings list and glyph search in the profile editor; add an index only after a representative catalog benchmark shows a need.

**Call:** approach 2, following the roadmap's conditional SQLite requirement and the architecture rule that a database is rebuildable metadata only.

## Constraints

- C++23, Qt 6.12.0, existing pinned vcpkg baseline; no new dependency.
- Domain, geometry, engine, project storage, and core CLI remain Qt-free.
- All document output uses the same immutable generated scene; no hidden runtime or test network access.
- Keep bounded page dimensions, file sizes, path counts, output writes, and cancellation behavior.
- Preserve digitally generated artwork disclosure and existing overwrite protections.

## Remaining implementation detail

The plan defines the public value types, strict JSON fields, CLI flags, supported scale-factor test matrix, and acceptance checks. Pattern line contrast is derived from the selected page color; it is not a second persisted color setting.
