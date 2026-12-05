# ADR 0005: Qt SDK and shared-scene rendering for M3

- Status: Accepted and implemented; native smoke and the M3 gate are complete.
- Date: 2026-12-04.

## Context

M3 introduces the first GUI and render/export boundary. M0 selected the official Qt 6.12.0 LTS SDK for later GUI use. No Qt installation was found on the arm64 macOS 27 host. M2 already produces immutable page scenes whose geometry is expressed in millimeters, so preview and all exports can share one source of truth. The engine currently cannot be cooperatively stopped.

## Decision

Use Qt 6.12.0 from the official Qt SDK repository and keep it in a task-specific user cache, not in vcpkg and not in a system prefix. Pin CMake discovery to that installation when `HW_BUILD_GUI=ON`; the default core configuration remains Qt-free. The Qt SDK is a build/runtime dependency only and is not packaged by M3. CMake copies the synthetic and basic sample profiles to `profiles/` beside the desktop executable; runtime lookup uses `QCoreApplication::applicationDirPath()` and does not depend on the source checkout or the process working directory.

Create a Qt render adapter that paints an immutable engine scene. Reuse its page painter for the preview and PDF/PNG outputs. Emit SVG through a narrow serializer that accepts only validated scene paths and writes physical millimeter dimensions, viewBox, a visible generic-font disclosure label, and an accessible title. Do not embed source profiles or font files, or emit scripts, links, or external resources. Generic font use is limited to the disclosure label; authored glyphs remain paths.

Add a `std::stop_token` parameter to the engine generation API, defaulting to an empty token for existing callers. The UI owns one active job and one stop source. Newer requests cancel older work and receive a strictly increasing revision; only the current revision may update UI state. Workers receive values/immutable snapshots and never touch Qt widgets.

## Alternatives considered

- **Qt through vcpkg:** rejected because project policy selected the official SDK and installing a second Qt distribution risks mixing headers, plugins, and runtime libraries.
- **Homebrew Qt formula:** rejected for the application build because it is a package-manager distribution that may update independently and the existing decision explicitly calls for the official SDK.
- **QSvgGenerator for every SVG:** rejected in favor of a restricted serializer so the project can guarantee only path geometry and disclosure are emitted, with explicit millimeter page dimensions and no external references.
- **Independent rendering implementations for preview and each export:** rejected because output drift would violate the shared-scene rendering requirement.
- **Non-cancellable background jobs:** rejected because cancellation is an explicit M3 gate; stale-result suppression alone does not release resources promptly.

## Consequences and risks

- The SDK consumes user-cache storage and may be retrieved with a third-party transport client; verify the downloaded package comes from the official Qt online repository and confirm installed Qt version/targets.
- Qt 6.12 documents macOS 14.4 or newer including macOS 26, and notes Apple's forward-compatibility expectation. This host runs macOS 27. Native generation, preview/disclosure, missing-glyph blocking, and SVG export have been inspected; PDF and PNG export buttons and files pass widget integration tests. A temporary app-bundle launch with adjacent profile resources completed startup and registered a Cocoa window. Native PDF/PNG Cocoa panels were not individually operated, a narrow residual rather than a Roadmap gate.
- The application has not selected distribution licensing. Qt component use must be reviewed before packaging.
- SVG serialization is intentionally narrow and must use finite, validated geometry plus correct XML escaping and atomic output. The disclosure label uses a generic viewer font; glyph artwork is authored vector path data.
- Cooperative cancellation adds a public optional engine parameter; tests must prove pre-requested cancellation and in-flight cancellation return without publishing partial scenes.

## Validation

The decision will be validated by an official SDK CMake package/version check, Qt offscreen startup and test, link-graph inspection proving engine/domain/geometry remain Qt-free, shared-renderer exporter tests, a regression test for app-adjacent profiles, and a native M3 smoke. Any unavailable or failed check will be marked explicitly in `STATUS.md`.
