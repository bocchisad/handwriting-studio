# UI specification

Qt Widgets, standard native menus and dockable panels. UI labels are localized (ru/en); icons with accessible names. Start with simple layouts, avoid a custom widget toolkit.

## Main window
Menu File/Edit/View/Profile/Tools/Help, recent projects, settings. Central workspace tabs for Document and Glyph Editor. Left dock: text editor/profile library or pages; center: zoomable page/glyph canvas; right dock: properties. Status bar: profile revision, page count, job state, diagnostics. Support hide/show docks, persist safe layout, reset UI layout. Native file dialogs; never auto-export to a destructive destination.

## Document Studio
Input multiline plain UTF-8 text; profile selector; page size/orientation, margins, line height, spacing, ink color, preset, seed (advanced). Buttons Generate/New artistic variation/Export/Save. Debounce edits; auto-preview optional; explicit generation always works. Preview supports fit-page, zoom, pan, page navigation, selected glyph highlighting and source range. Missing glyphs list includes codepoint and add-to-profile action. Show digitally generated artwork disclosure. Export dialog: pages, SVG/PDF/PNG, DPI, output destination, preview size, overwrite confirmation. Cancellation leaves existing export unchanged. Multi-file exports stage and report per-file result.

## Glyph editor
Search by character/codepoint; filter missing/complete, script/category. Variant cards with thumbnails, source kind and context. Canvas coordinates and guides show baseline, x-height, ascender/descender, advance, ink bounds. Tools: select, pen, node edit, move/scale, pan, zoom. Freehand with mouse/tablet; capture pressure if available but do not invent pressure from scans. Undo/redo commands; preview at typical print size. Add duplicate/remove with confirmation; source original remains untouched. Mark unsupported imported features with actionable error. Save makes new profile revision.

## Import Studio
Template generator chooses alphabet/character set, number of samples and page format. Preview and print. Scanner import accepts local image, detects template markers, confirms orientation/ID, shows cell grid. Every cell has original crop and normalized vector preview, assigned symbol, accept/reject/edit. Explicit bulk commit; no irreversible auto-mapping. A missing marker triggers manual correction or reject. Source image retention opt-in.

## Responsiveness and accessibility
No heavy compute on UI thread. Worker jobs have progress/cancel; disable only dependent commands. On input changes, tag jobs with revision and ignore older result. Accessible roles, names, keyboard navigation and visible focus; scalable layout at 100/150/200% OS scaling. No critical action conveyed solely by color. Dialogs handle errors with path and cause, avoiding sensitive source content in logs. Dark/light via palette, tested contrast. Support reduced motion by default (no animation required).
