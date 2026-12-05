# ADR 0002: Boundary libraries and licensing record

- Status: selected for future milestones; not linked in M0
- Date: 2026-12-03

## Context

`docs/FORMATS.md` requires constrained static SVG plus canonical JSON, NFC Unicode keys, and bounded ZIP containers. M0 must choose candidate libraries and record their licenses before those boundaries are implemented. The vcpkg baseline is `259647f0608545963fa235c5829cfd4db3d28acf`; package versions below are read from that commit's registry metadata. Only GoogleTest is in the M0 manifest.

## Decisions

| Responsibility | Package and pinned registry version | License recorded by upstream port | Planned use |
|---|---|---|---|
| JSON | `nlohmann-json` 3.12.0 (port revision 2) | MIT | M1 profile/settings and later project data |
| UTF-8 normalization and Unicode properties | `utf8proc` 2.12.0 | MIT in the port; upstream also identifies Unicode data license terms | M1 NFC normalization and Unicode processing |
| XML document parsing for constrained SVG | `pugixml` 1.16 | MIT | M1 XML structure parsing only; SVG allow-list validation and a separately tested path-data parser remain application responsibilities |
| ZIP containers | `libzip` 1.11.4 | BSD-3-Clause | M1/M4 bounded archive reading/writing; never extract untrusted entry paths directly to disk |
| C++ tests | `gtest` 1.18.0 | BSD-3-Clause | M0 and later test targets; not a runtime dependency |

These selections are versioned by the vcpkg baseline but are not fetched, built, or linked until the milestone that uses them. Before adding each package to the manifest, verify the exact port feature set, transitive dependencies, license texts, and target names at that baseline.

## SVG safety boundary

`pugixml` is an XML parser, not an SVG sanitizer or a path implementation. M1 must reject DTDs/entities, external resources, scripts, unknown elements/namespaces, unsupported SVG features, malformed numbers, excessive nesting, oversized documents, and path segment/coordinate limits. Parse only bounded in-memory bytes; do not use `QSvgRenderer` as a validation or editable-DOM substitute. The supported canonical SVG subset and all failure diagnostics remain governed by `docs/FORMATS.md` and `docs/QA.md`.

## Archive safety boundary

`libzip` will be used through in-memory/streaming entry access with cumulative compressed/expanded/entry limits from `docs/FORMATS.md`. The application must reject traversal, absolute/drive/UNC names, symlinks, duplicate names including case-fold collisions, and archive bombs. No archive entry is written to an arbitrary path. Optional compression/encryption features are not enabled without a later requirement and review.

## License recommendation (owner decision pending)

For a community desktop application whose source is intended to remain open, the suggested application license is **GPL-3.0-or-later**. It permits redistribution and paid distribution, while requiring source and the same license for distributed modified versions. If permissive reuse or closed-source forks are a priority, MIT is an alternative for this project's code, but it does not change Qt's separate terms.

Qt documents LGPLv3 and GPLv3 as open-source licensing routes for Qt applications, with licenses varying by module. Before packaging, verify the exact Qt modules and third-party components shipped, choose an allowed Qt route, and include required notices and source or relinking materials. This is a project recommendation only: no application license is assigned until the owner accepts it, and no `LICENSE` file is added by this ADR.

The open-source license field in a vcpkg port is not a complete distribution review. Preserve upstream license and copyright notices, produce third-party notices/SBOM before release, and confirm transitive dependencies when packages enter the manifest.

## Alternatives considered

- ICU instead of utf8proc: not selected because the current scope needs UTF-8 normalization and Unicode properties, while utf8proc is a smaller single-purpose dependency under permissive terms. Revisit if shaping/script requirements exceed its capabilities.
- Treat Qt's SVG renderer as the SVG importer: rejected because rendering does not provide the editable normalized path model or safety validation required by the architecture.
- Hand-write XML parsing: rejected in favor of a maintained XML parser plus an explicit application-level allow-list and limits.
- Extract ZIP entries to a temporary tree: rejected because canonical input can be streamed and path traversal risk is unnecessary.

## Sources

- vcpkg port metadata at the pinned baseline: `ports/{gtest,nlohmann-json,utf8proc,pugixml,libzip}/vcpkg.json` and `versions/baseline.json`.
- utf8proc license and Unicode data note: https://github.com/JuliaStrings/utf8proc
- pugixml license: https://github.com/zeux/pugixml/blob/master/LICENSE.md
- libzip license/use: https://github.com/nih-at/libzip
- nlohmann/json license: https://github.com/nlohmann/json
- Qt licensing: https://doc.qt.io/qt-6/licensing.html
- GNU GPL version 3: https://www.gnu.org/licenses/gpl-3.0.en.html
