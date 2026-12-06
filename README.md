<div align="center">
  <img src="docs/assets/logo.svg" width="88" height="88" alt="Handwriting Studio logo">
  <h1>Handwriting Studio</h1>
  <p><strong>Personal writing. Native performance. Vector precision.</strong></p>
  <p>A native desktop studio for SVG handwriting profiles, generative typography, and editable documents.</p>
  <p>
    <a href="https://en.cppreference.com/w/cpp/23"><img alt="C++23" src="https://img.shields.io/badge/C%2B%2B-23-00599C.svg?style=flat-square&logo=cplusplus&logoColor=white"></a>
    <a href="https://www.qt.io/"><img alt="Qt 6 Widgets" src="https://img.shields.io/badge/Qt-6%20Widgets-41CD52.svg?style=flat-square&logo=qt&logoColor=white"></a>
    <a href="https://cmake.org/"><img alt="CMake" src="https://img.shields.io/badge/CMake-3.28%2B-064F8C.svg?style=flat-square&logo=cmake&logoColor=white"></a>
    <a href="https://opencv.org/"><img alt="OpenCV optional" src="https://img.shields.io/badge/OpenCV-optional-5C3EE8.svg?style=flat-square&logo=opencv&logoColor=white"></a>
    <a href="LICENSE"><img alt="GPL-3.0-or-later" src="https://img.shields.io/badge/license-GPL--3.0--or--later-6f42c1.svg?style=flat-square"></a>
    <a href="https://github.com/bocchisad/handwriting-studio/actions/workflows/ci.yml"><img alt="CI on Ubuntu, macOS, and Windows" src="https://github.com/bocchisad/handwriting-studio/actions/workflows/ci.yml/badge.svg?branch=codex%2Fm1-profile-geometry"></a>
    <img alt="Offline-first" src="https://img.shields.io/badge/runtime-offline--first-39796B.svg?style=flat-square">
    <a href="docs/BUILD.md#ci"><img alt="Core CI matrix: Ubuntu, macOS, Windows" src="https://img.shields.io/badge/core%20CI-Ubuntu%20%7C%20macOS%20%7C%20Windows-475569.svg?style=flat-square"></a>
  </p>
  <p>
    <a href="#features">Features</a> ·
    <a href="#screenshots">Screenshots</a> ·
    <a href="#getting-started">Getting started</a> ·
    <a href="#usage">Usage</a> ·
    <a href="#file-formats">File formats</a> ·
    <a href="#architecture">Architecture</a> ·
    <a href="CONTRIBUTING.md">Contributing</a>
  </p>
</div>

---

Handwriting Studio turns authored SVG glyphs into configurable, multi-page digital artwork. Build a profile from vector symbols and variants, enter text, adjust a page, and generate a repeatable composition that stays editable and can be exported as SVG, PDF, or PNG.

Unlike a conventional font workflow, glyphs remain profile-owned vector paths that can be inspected and edited in the application. A C++23 engine resolves those paths and composes the document; the Qt 6 Widgets interface provides the native editor and preview. Profiles, projects, generation, and export work locally without a runtime network service.

Generated pages are labeled as digital artwork. The application does not verify authorship or identify a writer.

## Features

### Handwriting engine

- Generates from validated SVG glyphs and optional authored ligatures.
- Selects variants deterministically from a seed and supports contextual forms.
- Applies bounded scale, shear, tracking, and join adjustments.
- Lays out left-to-right text over one or more pages and reports missing profile glyphs.

### Vector glyph editor and profiles

- Draws and edits SVG paths, nodes, advance metrics, baseline, stroke style, and variant weight.
- Searches glyph coverage by symbol or Unicode code point; supports profile variants and undo/redo.
- Saves revisions as portable `.hwprofile` archives. Bundled examples are read-only.

### Document studio

- Edits multiline text and page size, margins, line spacing, background, and ink color.
- Previews and adjusts individual placements in a generated scene.
- Saves a self-contained `.hwproject` snapshot that can be reopened without its source profile.

### Scan import

- Optional OpenCV support creates a print template and imports reviewed PNG, JPEG, or single-page TIFF scans.
- Cell mapping, crops, and proposed vector paths are reviewed before they enter a profile.
- This workflow does not perform OCR or identify an author.

### Export and offline use

- Exports a selected page to SVG or PNG, or all same-size pages to PDF.
- PNG export supports 72–600 DPI in the desktop workflow.
- Generated artwork disclosure is retained in exported documents.
- No account, cloud service, or runtime network connection is needed.

### Current text-layout limits

Text runs left to right and supports Latin, Cyrillic, digits, and punctuation covered by the selected profile. Full right-to-left layout and complex Unicode shaping are not implemented.

## Screenshots

The screens below are genuine captures of the Qt application. They use a temporary synthetic SVG profile created for this README demonstration; the glyphs are editable vector artwork, not a person's handwriting.

<p align="center">
  <img src="docs/assets/screenshots/document-studio.png" alt="Document Studio preview with an authored SVG sample profile and ruled page" width="100%">
</p>
<p align="center"><em>Document Studio — generated page, profile selector, layout settings, and export controls.</em></p>

<p align="center">
  <img src="docs/assets/screenshots/glyph-editor.png" alt="Glyph Editor showing a vector glyph, Bézier nodes, profile coverage, and glyph metrics" width="100%">
</p>
<p align="center"><em>Glyph Editor — path nodes, profile coverage, variant list, and metric guides.</em></p>

## How generation works

```mermaid
flowchart LR
    A[UTF-8 text] --> B[Normalize and map source ranges]
    C[Validated SVG profile] --> D[Resolve glyphs, contexts, and ligatures]
    B --> D
    D --> E[Seeded style variation]
    E --> F[Line and page layout]
    F --> G[Immutable scene]
    G --> H[Qt preview]
    G --> I[SVG, PDF, or PNG export]
```

The preview and exporters consume the same validated scene. Missing glyphs and blocking layout issues remain visible in diagnostics instead of being silently replaced.

## Architecture

| Layer | Responsibility |
| --- | --- |
| C++23 core | Domain types, Unicode processing, profile validation, geometry, deterministic generation, and document use cases |
| Storage and formats | Bounded SVG/JSON parsing, `.hwprofile` and `.hwproject` ZIP archives, templates, and scene serialization |
| Qt rendering | Shared scene painter for preview, PDF, and PNG; constrained SVG path export |
| Qt Widgets | Document Studio, glyph editor, profile controls, diagnostics, and native file dialogs |
| CLI | Profile validation and scene generation in core builds; document export in GUI-enabled builds |

The engine and document model do not depend on Qt. GUI, rendering, import, and storage are connected through separate adapters. See [Architecture](ARCHITECTURE.md) and the [engine notes](docs/ENGINE.md) for the boundaries and data flow.

## Performance

Local Release measurements on an Apple M2, arm64 macOS 27, and Apple Clang 21. The engine workload used a synthetic profile; timings are not a cross-machine guarantee.

| Workload | Input | Median | P95 |
| --- | --- | ---: | ---: |
| In-memory generation | One page, 2,000 synthetic glyphs; 5 processes × 30 measured calls | 0.923 ms | 0.969 ms |
| PDF export | 100 pages from 1,800 newline-separated synthetic glyphs (3,600 UTF-8 bytes), 5 process runs | 0.279 s | 0.280 s |

For generation, the table shows the median of the five per-process medians and the median of the five per-process P95 values. The PDF P95 is the nearest-rank P95 across its five process durations. Those runs reached a maximum measured peak RSS of 47,874,048 bytes. See the [full benchmark report](docs/benchmarks/M9-release-profile.md) for compiler flags, workload details, and per-run data. These figures describe the measured engine and CLI workloads, not interactive GUI responsiveness.

## Getting started

There is no published binary release yet. The repository's hosted CI matrix builds and tests the Qt-free core on Ubuntu 24.04, macOS 15, and Windows 2025. The Qt desktop workflow has been exercised locally on arm64 macOS; this does not establish GUI support on every CI platform.

### Requirements

- C++23 compiler, CMake 3.28 or newer, Ninja, and manifest-mode vcpkg at the repository's pinned baseline.
- Qt 6.12.0 for desktop builds.
- OpenCV 4.14.0 only for the optional scan-import feature.

See [Build Instructions](docs/BUILD.md) for compiler notes, dependency setup, and all available presets.

### Build the desktop application

After installing vcpkg and Qt as described in the build guide, set the paths for your machine:

```sh
export VCPKG_ROOT="$HOME/.cache/handwriting-studio/vcpkg"
export HW_QT_ROOT="$HOME/.cache/handwriting-studio/qt/6.12.0/macos"

cmake --fresh --preset gui-dev
cmake --build --preset gui-dev --parallel 4
ctest --preset gui-dev --output-on-failure
env -u QT_QPA_PLATFORM out/build/gui-dev/handwriting-studio
```

The `gui-dev` test preset uses Qt's offscreen platform; the final command starts the native desktop window. For a core-only build, use the `dev` preset and omit the Qt path. The test and sanitizer presets are listed in [Build Instructions](docs/BUILD.md).

## Usage

1. Open the Glyph Editor and draw or import SVG paths for a glyph.
2. Add variants and set their metrics and stroke style.
3. Switch to Document, select a profile, and enter text it covers.
4. Choose the page, margins, seed, and writing style.
5. Generate the preview; review diagnostics and adjust placements if needed.
6. Save an offline `.hwproject` or export SVG, PDF, or PNG.

The core CLI can validate a profile and write a generated scene as JSON:

```sh
out/build/dev/hwcli validate-profile examples/profile
out/build/dev/hwcli generate examples/synthetic-generation-profile \
  --text "hello, world!" --seed 42
```

A GUI-enabled build also supports `hwcli export`; see [Build Instructions](docs/BUILD.md#cmake-and-ctest-workflow) and [User Guide](docs/USER_GUIDE.md).

## File formats

| Format | Purpose |
| --- | --- |
| `.hwprofile` | Versioned ZIP archive of glyph paths, variants, metrics, and optional ligatures or presets |
| `.hwproject` | Self-contained ZIP snapshot of document settings, an embedded profile, and a frozen scene |
| `.hwtemplate` | JSON manifest for the reviewed scan-import workflow |
| `.hwpreset` | JSON generation settings preset |
| SVG | Constrained vector glyph input and single-page vector export |
| PDF / PNG | Multi-page PDF or selected-page raster export |

See [File Formats](docs/FORMATS.md) for schemas, limits, and validation rules.

## Technology

- **Language:** C++23
- **Desktop UI:** Qt 6.12 Widgets
- **Build:** CMake, Ninja, manifest-mode vcpkg
- **Vector data:** constrained SVG paths and JSON
- **Optional scan import:** OpenCV 4.14
- **License:** GNU GPL v3 or any later version

## Documentation

- [Architecture](ARCHITECTURE.md)
- [Build Instructions](docs/BUILD.md)
- [File Formats](docs/FORMATS.md)
- [Engine and Rendering](docs/ENGINE.md)
- [Testing and Quality Assurance](docs/QA.md)
- [User Guide](docs/USER_GUIDE.md)
- [Roadmap](ROADMAP.md)
- [Contributing](CONTRIBUTING.md)
- [Security](SECURITY.md)

## Contributing

Contributions are welcome. Read [CONTRIBUTING.md](CONTRIBUTING.md) for the local build and review workflow. Please include focused changes, relevant tests, and documentation updates when behavior or file formats change.

## License

Handwriting Studio is available under the [GNU General Public License v3.0 or later](LICENSE). Third-party libraries and Qt have separate license terms; see [Third-Party Notices](docs/THIRD_PARTY_NOTICES.md).

<p align="center"><sub>Built for editable vector writing, from glyph to page.</sub></p>
