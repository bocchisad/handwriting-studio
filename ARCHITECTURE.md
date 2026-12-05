# Architecture

## Principle
Modular monolith with static/internal libraries. Domain data and computational pipeline are Qt-free; rendering, SVG/XML adapter, UI, OS I/O and print are boundary layers. No services or IPC by default.

## Proposed tree and CMake targets
```
CMakeLists.txt / CMakePresets.json / vcpkg.json
cmake/ / resources/ / translations/ / docs/ / examples/
include/hw/{domain,geometry,profile,engine,io,application}/
src/
  domain/       # hw_domain: IDs, value types, validation, Result
  geometry/     # hw_geometry: paths, bounds, affine transforms
  profile/      # hw_profile: immutable glyph/profile snapshots composed from domain + geometry
  unicode/      # hw_unicode: UTF-8, NFC, source mapping, Unicode properties
  engine/       # hw_engine: selection, typesetting, scene generation
  io/           # hw_io: formats, safe archive, SVG/JSON adapters
  index/        # hw_index: SQLite cache, optional
  rendering/    # hw_render_qt: scene -> QPainter, SVG/PDF/PNG
  application/  # hw_application: commands, snapshots, job control
  import/       # hw_import: optional scan/vectorization
  ui/           # hw_widgets: Qt Widgets, editor, view models
  app/          # handwriting-studio executable, composition root
  cli/          # hw_cli: command-line adapters; hwcli is the thin executable
 tests/{unit,integration,visual,fixtures,security}/
 benchmarks/ / packaging/ / .github/workflows/
```

Dependency direction (A -> B means A may depend on B): geometry -> domain; profile -> geometry/domain; unicode -> domain/utf8proc; engine -> unicode/profile/geometry/domain; io -> unicode/profile/geometry/domain; index -> domain; render_qt -> domain/geometry/Qt; import -> io/profile/geometry/domain/OpenCV (optional); application -> engine/io/index/import (Qt-free); widgets -> application + Qt; app -> concrete adapters. CLI -> application and relevant adapters. Domain/geometry/profile/unicode/engine never link Qt; engine never links `hw_io`. Avoid circular dependencies. Prefer standard types and explicit ports over generic service locator.

The core targets are `hw_domain`, `hw_unicode`, `hw_geometry`, `hw_profile`, `hw_engine`, `hw_io`, `hw_application`, and `hw_cli`, plus `hwcli`. `hw_unicode` owns the utf8proc adapter, `hw_io` uses it for profile keys, and `hw_engine` uses it without depending on file I/O. JSON stays at the `hw_io` and application/CLI boundaries. M4's `hw_application` is available in core-only builds and owns the shared strict `hwscene` codec plus the `.hwproject` snapshot store; it has no Qt types. `hwcli validate-profile <path>` exercises the profile loader; `hwcli generate <profile> --text <utf8> --seed <uint64>` uses the same scene codec as project persistence.

M3 adds `hw_render_qt` (shared scene painter plus bounded/atomic SVG, PDF, and PNG adapters), `hw_widgets` (Widgets composition and bounded job coordinators), and `handwriting-studio`. `HW_BUILD_GUI=OFF` remains the default, so core builds discover no Qt package. The engine accepts an optional `std::stop_token`; worker scheduling, revisions, cancellation, and stale-result rejection are in the Widgets boundary. Rendering consumes the existing immutable scene and never loads profiles or calls generation.

M5 keeps profile editing model changes in the Qt-free `hw_application::ProfileEditSession`; it validates each candidate snapshot before replacing the draft, including the aggregate path-command bound per glyph. `hw_io` owns canonical profile serialization, bounded reload validation, and atomic revision writes. `hw_widgets` adapts validated value changes to `QUndoStack` commands and paints the active variant on `GlyphCanvas`. Updating the active profile never mutates the committed scene: project snapshots may embed the newer profile while retaining the older scene hash, and only explicit Generate replaces that scene. Empty pending variants stay outside the serializable profile and block generation/project saves until drawn or discarded.

M7 adds the strict Qt-free `.hwtemplate` v1 model to `hw_io` and the opt-in `hw_import` target. `hw_import` owns bounded image decoding, QR/ArUco registration, perspective correction, segmentation, and deterministic stroke/outline vectorizers. OpenCV 4.14.0 is an optional vcpkg `scan-import` feature; a default core configure does not discover or link it. Default cell crops use the manifest em rectangle, excluding printed keys and cell IDs. `hw_application::ScanImportSession` stages reviewed candidates in one working profile copy, enforces a 250,000-command aggregate import bound alongside the existing per-glyph bound, and validates the complete batch once before exposing it. In scan-enabled GUI builds, `ScanImportCoordinator` receives manifest and image paths, reads the manifest and scans on one `QThreadPool` worker, and registers pages; only queued completion on the GUI thread touches widgets or profile state. Cancellation is cooperative between bounded stages. Per-cell vectorization is limited to 1,000,000 pixels. Custom page dimensions are entered in millimeters in the template dialog. Repeated imports append variants with collision-free IDs. The review dialog must be resolved before the existing profile-save flow writes a revision; importing never silently overwrites an existing variant.

M8 places `DocumentAppearance` in the Qt-free application/project snapshot and advances `.hwproject` writes to v2 while retaining the v1 white/blank reader. The shared `hw_render_qt` page painter applies page fill and ruled/grid lines to preview, SVG, PNG, and PDF. `hw_cli_export_qt` is built only when `HW_BUILD_GUI=ON`; it loads the profile, generates the ordinary immutable scene, and calls the same renderer. The core `hw_cli` remains Qt-free, and core-only `hwcli` retains validate/generate commands without linking Qt. GUI `hwcli export` creates an offscreen `QGuiApplication` only for that verb, reports page progress on stderr, observes SIGINT/SIGTERM cooperatively, and uses atomic renderer writes plus explicit overwrite reservation. Language choice remains UI settings, takes effect on next launch, and does not enter the project format. SQLite remains deferred absent a catalog benchmark.

M9 keeps macOS packaging at the application boundary. In a developer build, sample profiles remain adjacent to the executable; in the macOS bundle they install under `Contents/Resources/profiles` and `hw::ui::bundled_profile_directory` selects that location when no adjacent developer directory exists. The package preset is arm64/macOS 14.4 and does not alter profile formats or the Qt-free core. Qt deployment restores the selected SDK's original signed frameworks/plugins after the deployment helper; no Developer ID signing or notarization is performed, and the outer app bundle has no resource seal. The executable contains Xcode's ad-hoc linker signature. The package is local-only. The bundle includes the app's GPL-3.0-or-later license, a generated SPDX inventory, and third-party notices; Qt module distribution terms remain to be reviewed.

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
