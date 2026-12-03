# Quality plan

## Automated coverage
- Domain: UTF-8/NFC, unique keys/IDs, version checks, finite/range validation, errors.
- Geometry: known line/quadratic/cubic bounds (include stroke), affine composition, closed subpaths, baseline mapping, negative coordinates, unit conversions, no NaN/Inf; property tests with fixed seeds.
- Engine: empty and whitespace text, punctuation, CRLF/tabs, missing glyph, unsupported RTL, long words, multi-page wrap, stable seed/version, source map, no original mutation. Same version scene canonical comparison; cross-platform tolerance documented.
- Render: visual fixtures at fixed DPI and theme; compare tolerance and structure, not exact antialiasing across OS. Export SVG path validity, PDF vector/physical page inspection, PNG dimensions, cancellation and errors. Ensure disclosure present.
- Persistence: roundtrip, old/unsupported versions, offline profile removal, invalid archives, interrupted save, recovery, low disk space simulation. No loss of previous committed file.
- UI: Qt Test for model/commands, input and selection, undo/redo, worker staleness, cancellation; smoke on actual OS and tablet where available. Use synthetic samples only.
- Import: rotated, warped, uneven illumination, missing marker, blank cell, mixed symbols, malformed images; ensure review and no silent misassignment.
- Security: archive traversal, symlink, duplicate names, excessive decompression, XML DTD/entities, URLs, script, deeply nested JSON, oversized images, non-finite numbers, malformed UTF-8 and paths. Fuzz parser boundary with bounded resources and ASan/UBSan. No execution of SVG content.

## Performance targets (hypotheses; not measured)
Benchmark Release build, record OS, CPU/RAM, compiler, dependency versions, warm/cold, input bytes, pages and number of path segments. Define standard fixture 2,000 glyphs/page, 10 variants per key, typical 10–30 segments per glyph; include 10,000 variant library and 100 pages. Report median, p95, peak RSS, allocations if practical. Measure generation separately from render/export and disk.
| Metric | Initial target |
|---|---|
| Core generation, one standard page warm | p95 <=100 ms |
| Preview first visible page after generation | p95 <=150 ms |
| Interaction on visible page | target 60 FPS, measure frame time |
| 100-page generation excluding export | <=10 s |
| Cold start to usable window | <=3 s |
| Memory idle with empty project | <=150 MiB |
These are goals, not gates until reference hardware agreed. If missed, profile and record cause; do not replace with fabricated numbers. Keep baseline in benchmark report, flag regressions >15% on same runner with repeated measurements. Raster 600+ DPI may need more memory; enforce budget and one-page processing.

## Definition of done
Build and tests genuinely pass on claimed environment; new tests exercise changed behavior; no unrelated changes; warnings/errors handled; no unresolved critical data-loss/security bugs; docs and STATUS updated; screenshot or steps for GUI changes; exact commands/results recorded, skipped tests justified. Code review checks RAII, thread ownership, input validation, deterministic scene, no silent fallback, accessibility, export safety and scope.
