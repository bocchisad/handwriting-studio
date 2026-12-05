# ADR 0009: Document appearance and Qt-backed CLI export

**Status:** Accepted

## Context

M8 adds page color and blank/ruled/grid backgrounds, custom physical dimensions, language preference, and command-line output. Page appearance must reopen with the document and render identically in preview and export. The existing core CLI is Qt-free, while the production PDF, PNG, and SVG paths are implemented in `hw_render_qt`.

## Decision

- Define a Qt-free `application::DocumentAppearance` value with `PageBackgroundStyle` (`blank`, `ruled`, `grid`) and RGBA page color.
- Persist appearance in `.hwproject` format version 2. Continue to read version 1 and assign white/blank appearance. Continue strict rejection of unknown fields.
- Pass appearance to the existing Qt renderer and paint pattern geometry in the shared page renderer/serializer.
- Build a Qt-backed `hw_cli_export_qt` adapter only when `HW_BUILD_GUI=ON`; leave core-only `hwcli` validate/generate functionality available.
- RU/EN preference is stored in application settings and applied on next launch.
- Keep recent project paths in the existing bounded settings list and glyph filtering in the profile editor; defer SQLite until benchmark evidence warrants it.

## Alternatives considered

- Put page background values in `GenerationSettings`: rejected because it mixes document composition into engine generation.
- Store appearance in user settings: rejected because it does not travel with a project.
- Implement CLI exporters separately: rejected because it would create two rendering paths.
- Require Qt for all CLI builds: rejected because it would remove core-only use and CI coverage.
- Rebuild the entire UI on language change: rejected because it risks unsaved state and requires a second full widget construction path.

## Consequences

Project format v2 writes the appearance value; v1 projects remain readable with the historical white page. Qt-enabled command-line exports share the established renderer and disclosure path. Core-only builds continue to build without Qt. Language selection requires restarting the application. No dependency is added.

## Validation

Project-store tests cover v2 round-trip, malformed/unknown appearance values, and v1 migration. Renderer tests compare shared background output across SVG/PDF/PNG and exercise cancellation. GUI tests cover custom page dimensions, persistence, language selection, accessibility, keyboard actions, and scale factors. CLI tests cover PDF multi-page export, SVG/PNG page selection, overwrite behavior, progress, cancellation, and shared-scene disclosure. M8 finishes only after the documented nine-preset local matrix and offline source audit pass.
