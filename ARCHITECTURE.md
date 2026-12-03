# Architecture

## Principle
Modular monolith with static/internal libraries. Domain data and computational pipeline are Qt-free; rendering, SVG/XML adapter, UI, OS I/O and print are boundary layers. No services or IPC by default.

## Proposed tree and CMake targets
```
CMakeLists.txt / CMakePresets.json / vcpkg.json
cmake/ / resources/ / translations/ / docs/ / examples/
include/hw/{domain,geometry,engine,io,application}/
src/
  domain/       # hw_domain: IDs, value types, validation, Result
  geometry/     # hw_geometry: paths, bounds, affine transforms
  engine/       # hw_engine: selection, typesetting, scene generation
  io/           # hw_io: formats, safe archive, SVG/JSON adapters
  index/        # hw_index: SQLite cache, optional
  rendering/    # hw_render_qt: scene -> QPainter, SVG/PDF/PNG
  application/  # hw_application: commands, snapshots, job control
  import/       # hw_import: optional scan/vectorization
  ui/           # hw_widgets: Qt Widgets, editor, view models
  app/          # handwriting-studio executable, composition root
  cli/          # hwcli executable
 tests/{unit,integration,visual,fixtures,security}/
 benchmarks/ / packaging/ / .github/workflows/
```

Dependency direction (A -> B means A may depend on B): geometry -> domain; engine -> geometry/domain; io -> geometry/domain; index -> domain; render_qt -> domain/geometry/Qt; import -> io/geometry/domain; application -> engine/io/index and render/import via interfaces; widgets -> application + Qt; app -> concrete adapters. CLI -> application + relevant adapters. Domain/geometry/engine never link Qt. Avoid circular dependencies. Prefer standard types and explicit ports over generic service locator.

## Key models
- GlyphKey: NFC sequence of Unicode scalars (nonempty); distinguish variant ID from glyph ID. Stable persisted identifiers independent of file ordering.
- Path: explicit Move/Line/Quadratic/Cubic/Close commands, subpaths and fill rule, stroke style where applicable. Immutable validated normalized artwork; finite double coordinates.
- GlyphVariant: id, key, canonical geometry, baseline, advance, bounds, side bearings derived or stored, allowed contexts, source type, optional artistic join anchors; no source path mutation.
- ProfileSnapshot: id, revision/content hash, metrics, read-only map key -> variants, optional ligature data. Compile/import once and cache.
- GenerationSettings: preset version, explicit values/units, seed as uint64, algorithm version, profile hash. Validate before jobs.
- DocumentInput: UTF-8 text, page/paragraph styles, profile snapshot reference, settings, manual overrides.
- Scene: ordered pages with physical dimensions (mm), immutable draw items, placement IDs, transformed geometry, paint styles, source mapping, bounding boxes, disclosure overlay. No QWidget/QObject pointers.
- GenerationResult: scene + diagnostics (severity, code, source range, localized mapping at UI boundary).

## Interfaces (conceptual, not mandatory exact names)
```
Result<ProfileSnapshot> load_profile(FileSource, Limits);
Result<Scene> generate(const DocumentInput&, const ProfileSnapshot&, StopToken);
Result<ProjectSnapshot> load_project(FileSource, Limits);
Result<void> save_project(const ProjectSnapshot&, FileDestination);
Result<void> export_scene(const Scene&, ExportSettings, FileDestination, StopToken);
```
Use C++23 std::expected where available and tested; otherwise document compatibility solution. Errors structured, no throw across GUI callbacks. Serialization and resource loaders are ports; inject fakes in tests.

## Concurrency and cache
Qt UI thread owns UI; QThreadPool/QtConcurrent or std::jthread worker computes on immutable snapshots, never widgets. Cancel via cooperative token; result tagged with project revision, stale result discarded. One bounded scheduler, no nested parallelism. Export captures committed scene snapshot. Cache keyed by profile hash/variant ID and engine schema; bounded memory, never authoritative. No reparsing SVG during painting. Render visible pages only, use spatial index for hit testing if benchmark warrants it.

## Ownership and extensibility
Use value objects, shared_ptr<const ProfileSnapshot> only for immutable cross-job ownership, RAII for files/SQLite. Keep public file formats versioned, internal APIs unstable until v1. Extension seams are explicit interfaces; no native third-party plugin execution in v1. Record material deviations as ADRs.
