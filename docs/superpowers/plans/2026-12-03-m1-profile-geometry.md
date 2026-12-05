# M1 Profile and Geometry Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Load and validate v1 handwriting profiles into immutable C++ snapshots, provide Qt-free canonical geometry, and expose validation through `hwcli`.

**Architecture:** `hw_domain` owns structured errors; `hw_geometry` implements path math over core values; `hw_profile` composes immutable profile values from domain and geometry; `hw_io` is the only file/XML/JSON/ZIP boundary; `hwcli` calls `hw_io` and never changes input. Domain, geometry, and profile remain independent of Qt.

**Tech Stack:** C++23, CMake/Ninja, manifest-mode vcpkg, GoogleTest, nlohmann/json 3.12.0 port revision 2, utf8proc 2.12.0, pugixml 1.16, libzip 1.11.4 with optional features disabled, OpenSSL 3.5.10 EVP SHA-256.

**Spec:** `docs/superpowers/specs/2026-12-03-m1-profile-geometry-design.md`; gates in `ROADMAP.md` M1 and formats in `docs/FORMATS.md`.

## Global Constraints

- C++23, standard library ownership, RAII, stable `ErrorCode` names, and no unsafe/silent fallback.
- `hw_domain`, `hw_geometry`, and `hw_profile` must not link Qt or parser libraries.
- Static SVG allow-list: path commands M/L/Q/C/Z only; no DTD/entities, transforms, external resources, scripts, or unsupported nodes.
- Read ZIP entries in bounded streams; never extract untrusted entries; check declared and actual bytes.
- Resource limits: archive 128 MiB compressed / 512 MiB expanded; 25,000 entries; 32 MiB per entry; SVG 1 MiB; 50,000 path commands per glyph; coordinates 1e6; JSON/XML depth 64; XML nodes 100,000 per SVG.
- Preserve source files byte-for-byte. Use only synthetic fixtures. Do not commit unless the user requests it.
- Do not begin M2 until all M1 acceptance criteria pass.

## Review Focus

1. ZIP path traversal, absolute paths, symlinks, duplicate and case-fold-colliding names; test each rejection without extraction.
2. ZIP declared sizes differing from bytes actually read; test truncated/CRC-failing input and small injected limits.
3. XML DTD/entities, non-UTF-8 input, external URLs, unsupported SVG nodes/attributes/path commands; each must return a stable explicit error.
4. Unicode keys that normalize to the same NFC value and isolated combining marks; test collision rejection and the documented zero-advance rule.
5. Non-finite/extreme path values, malformed curves, zero/negative metric ranges, and curve extrema; test bounds and rejection before snapshot publication.

---

## File Structure

- Modify `CMakeLists.txt`: add geometry/profile/io libraries, CLI, and focused GTest targets; keep GUI disabled.
- Modify `vcpkg.json`: pin M1 dependencies and disable unneeded libzip default features.
- Create `include/hw/geometry/*.hpp`, `src/geometry/*.cpp`: path commands, paint, bounds, affine math, validation, baseline/unit conversions.
- Create `include/hw/profile/profile.hpp`, `src/profile/profile.cpp`: metrics, variants, immutable snapshot validation.
- Create `include/hw/io/{svg_reader,profile_loader}.hpp`, `src/io/*.cpp`: allow-listed SVG parsing, safe directory/ZIP entry reading, JSON/NFC/hash profile loading.
- Create `include/hw/cli/validate_profile.hpp`, `src/cli/*.cpp`, `src/app/hwcli_main.cpp`: argument/result boundary and `hwcli` executable.
- Create focused tests in `tests/unit/geometry_tests.cpp`, `tests/unit/profile_tests.cpp`, `tests/unit/svg_reader_tests.cpp`, `tests/integration/profile_loader_tests.cpp`, and `tests/integration/cli_tests.cpp`; fixtures remain synthetic.
- Update `ARCHITECTURE.md`, `docs/FORMATS.md`, `docs/BUILD.md`, a new `docs/adr/0003-m1-profile-geometry-and-import.md`, `README.md`, and `STATUS.md` with actual M1 decisions/evidence.

## Tasks

### Task 1: Canonical geometry and physical mapping

**Interfaces:** `Point`, `Bounds`, `PathCommand` (`MoveTo`, `LineTo`, `QuadraticTo`, `CubicTo`, `Close`), `Path`, `AffineTransform`, `Paint`, and `StyledPath` live in `hw_geometry`. Public functions: `validate_path(const Path&, const GeometryLimits&) -> Result<void>`, `path_bounds(const Path&) -> Result<Bounds>`, `styled_path_bounds(const StyledPath&) -> Result<Bounds>`, `transform_path(const Path&, const AffineTransform&) -> Result<Path>`, `transform_styled_path(const StyledPath&, const AffineTransform&) -> Result<StyledPath>`, `compose(const AffineTransform&, const AffineTransform&)`, `map_glyph_point(Point, double baseline, uint32_t units_per_em, double em_size_mm, Point origin_mm) -> Result<Point>`.

**Files:** Create geometry headers/sources and `tests/unit/geometry_tests.cpp`; modify `CMakeLists.txt`.

- [x] Write tests for finite/path-state validation, line bounds, quadratic and cubic interior extrema, conservative stroke bounds, affine composition order, stroke scaling, baseline mapping, and glyph-unit-to-mm scaling.
- [x] Run the geometry test target and confirm the missing API causes the expected build failure.
- [x] Implement the smallest geometry API that passes those tests; reject non-finite inputs and coordinates beyond `GeometryLimits`.
- [x] Run `cmake --preset dev`, `cmake --build --preset dev`, and `ctest --preset dev --output-on-failure`; 14/14 tests passed after Task 1.

### Task 2: Profile value model and metric validation

**Consumes:** Task 1 geometry types.

**Produces:** `hw::profile::ProfileMetrics`, `GlyphVariant`, `ProfileSnapshot`, `validate_snapshot(const ProfileSnapshot&) -> Result<void>`. A loaded snapshot is exposed as `std::shared_ptr<const ProfileSnapshot>`; keys are NFC UTF-8 strings and variants are stably ordered by key then id.

**Files:** Create profile headers/sources and `tests/unit/profile_tests.cpp`; modify `CMakeLists.txt`.

- [x] Write failing tests for valid sample metrics, out-of-range/non-finite metrics, duplicate variant IDs within one glyph, invalid advance/weight/baseline, and malformed path values. NFC collisions are tested at the loader boundary where input keys are available before map insertion.
- [x] Run the profile test target and verify it fails because the profile API is absent.
- [x] Implement profile values and validation. Require `units_per_em` 1..1e6; baseline 0..units_per_em; ascender and x-height positive with ascender <= baseline and x-height <= ascender; descender 0..units_per_em-baseline. Variant baseline/advance 0..1e6 and weight (0,1e6]. Zero advance is permitted only when all scalars have Unicode category Mn, Mc, or Me.
- [x] Re-run focused and complete dev CTest; 21/21 tests pass; `hw_profile` links only `hw_domain` and `hw_geometry`.

### Task 3: Constrained SVG reader

**Consumes:** Task 1 canonical paths and structured errors.

**Produces:** `hw::io::read_svg(std::span<const std::byte>, const SvgLimits&) -> Result<SvgDocument>` with a viewBox and ordered styled paths. Supports only the design's static root/path allow-list and M/L/Q/C/Z absolute/relative path commands.

**Files:** Create SVG reader header/source and `tests/unit/svg_reader_tests.cpp`; modify `vcpkg.json` and `CMakeLists.txt` for pugixml.

- [x] Write tests for the bundled SVG, multiple subpaths, relative coordinates, fill/stroke parsing, malformed numbers, trailing path data, invalid geometry, and path-command limits.
- [x] Write rejection tests for malformed XML, DTD/entity declarations, wrong namespace, non-UTF-8 declarations, external-reference/event/style attributes, nested elements, transforms, arcs, and unsupported shapes; assert stable error codes and source locations.
- [x] Run tests and confirm they fail for missing reader behavior.
- [x] Add pinned pugixml 1.16, implement bounded XML parsing plus a complete tokenizer for the allowed path grammar, and reject every unsupported construct explicitly.
- [x] Run focused SVG tests, the full dev suite, and verify Qt is absent from the target link graph.

### Task 4: Bounded profile sources and immutable loader

**Consumes:** Geometry, profile validation, SVG reader.

**Produces:** `LoadLimits`, `load_profile(const std::filesystem::path&, const LoadLimits&) -> Result<std::shared_ptr<const ProfileSnapshot>>`, and a common directory/ZIP source abstraction that streams one entry at a time.

**Files:** Create profile loader headers/sources and `tests/integration/profile_loader_tests.cpp`; modify `vcpkg.json`, `CMakeLists.txt`, and `docs/FORMATS.md`.

- [x] Write tests that load the sample directory and `.hwprofile` archive, preserve source file hashes, normalize decomposed UTF-8 keys, reject NFC collisions, and validate profile/manifest IDs and required entries.
- [x] Write tests for malformed/deep JSON, duplicate IDs/entries, traversal, absolute/drive/UNC names, directory and archive symlinks, case-fold collisions, invalid UTF-8 names, bad entry hashes, and small injected compressed/expanded/per-entry limits. Include CRC/truncation coverage; compare declared sizes with actual streamed bytes.
- [x] Run loader tests and verify the missing loader produces the expected failure.
- [x] Add pinned nlohmann/json, utf8proc, libzip (features disabled), and OpenSSL dependencies; confirm CMake targets and licenses from the installed packages.
- [x] Implement one-entry-at-a-time reads with preflight declared-size checks and actual-byte counters; parse only bounded JSON/SVG, normalize with utf8proc, verify optional raw-entry SHA-256 values with OpenSSL EVP, and frame the sorted snapshot digest.
- [x] Run directory and archive integration tests plus full dev CTest; verify source files are unchanged and the published snapshot is const.

### Task 5: `hwcli validate-profile` and milestone evidence

**Consumes:** Task 4 profile loader.

**Produces:** `hwcli validate-profile <path>`; exit 0 on success, 2 on command syntax errors, 1 on invalid input. Success prints ID, revision, glyph/variant totals, and SHA-256; errors print stable code and input context.

**Files:** Create CLI source and `tests/integration/cli_tests.cpp`; modify CMake, README/build docs, ADR, architecture, and STATUS.

- [x] Write failing unit/integration tests for command parsing, sample directory and archive success, missing argument (exit 2), and invalid-profile reporting (exit 1).
- [x] Run CLI tests and confirm missing command behavior is detected.
- [x] Implement the CLI adapter over `load_profile`; do not duplicate parsing or mutate profile inputs.
- [x] Run CLI tests and all CTest tests under dev, release, and sanitizer presets.
- [x] Run the exact M1 acceptance matrix: sample directory/archive load; malformed XML; invalid geometry; duplicate IDs; traversal; oversized resources; unsupported SVG diagnostic; source immutability; geometry baseline/physical-unit cases; Qt-free domain/geometry/profile targets.
- [x] Update `STATUS.md` with exact host/tool versions, commands, test counts, CI evidence available on this branch, and any unverified platform/GUI concerns. Update docs and ADR with actual decisions; leave M2 not started until every M1 gate passes.

## M1 Completion Contract

M1 is complete only when every roadmap acceptance case has a real regression test, `hwcli validate-profile` handles both sample forms, the sample and adversarial fixtures produce the expected results, source input is unchanged, core target linkage stays Qt-free, dev/release/sanitizer builds pass, and `STATUS.md` records actual results. Do not proceed to M2 if any case is skipped, failed, or represented by a stub.

## Review Notes

- A builder review found no implementation blockers. It highlighted three details that are now fixed in the design/format: exact-byte hash semantics, declared plus actual ZIP byte accounting, and explicit metric/combining-mark bounds.
- No commits are planned because `AGENTS.md` says not to commit unless requested.
