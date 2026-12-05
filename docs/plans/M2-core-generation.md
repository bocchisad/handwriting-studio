# M2 Core Generation — Execution Plan

## Purpose and user-visible outcome

Turn a validated profile and UTF-8 text into an immutable, repeatable, measured multi-page vector scene. A user can invoke `hwcli generate` with an explicit seed and receive scene JSON with source ranges, diagnostics, page geometry, and a digital-artwork disclosure. Missing glyphs remain visible in the result as explicit placeholders and prevent export eligibility.

## Current repository facts and assumptions

- M1 is accepted locally on `codex/m1-profile-geometry`: dev, Release, and ASan/UBSan each pass 48/48 tests.
- `hw_profile` exposes immutable validated snapshots. `hw_geometry` contains canonical paths, affine transforms, path/stroke bounds, and glyph-unit conversion.
- `hw_io` currently owns profile directory/ZIP loading. The engine must not depend on `hw_io` or Qt.
- `utf8proc` 2.12.0 is pinned and installed through vcpkg. Text generation needs its NFC, grapheme, category, and bidi data without introducing an engine-to-I/O dependency.
- M2 remains LTR-only. RTL and unsupported control characters produce structured diagnostics. No shaping, inferred pen motion, or authored ligatures are introduced here.
- All artwork and benchmark inputs are synthetic; the sample profile remains unchanged.

## Scope

- Add `hw_unicode` to share bounded UTF-8/NFC and Unicode classification between the loader and engine without making the engine depend on `hw_io`.
- Add `hw_engine` with stable tokenization/source ranges, longest authored-key matching, weighted variant choice, bounded affine variation, measured word wrapping, page creation, missing-glyph placeholders, overflow diagnostics, and immutable scene values.
- Add deterministic scene JSON output for `hwcli generate <profile> --text <utf8> --seed <uint64>`.
- Add a separate synthetic generation profile with enough Latin glyphs and punctuation to exercise complete phrases and variants.
- Add an opt-in benchmark executable and record an actual Release baseline for a fixed 2,000-glyph / 10-variant workload.
- Update build, engine, format, architecture, ADR, README, plan, and STATUS documentation.

## Non-goals

- Qt UI/rendering, PDF/SVG/PNG export, project persistence, editor behavior, scan import, cursive joining, ligatures, RTL shaping, system-font fallback, and background workers.
- Cross-version or cross-architecture pixel identity. The scene model is stable within engine algorithm version 1 on the tested build; the seed algorithm and serialization are explicit.
- Unbounded or forensic “handwriting simulation.” Variation is limited to authored glyph selection and documented scale/shear/tracking ranges, and output always carries a digital-artwork disclosure.

## Proposed interfaces and data

- `hw::unicode::decode_utf8`, `normalize_nfc`, `case_fold`, and grapheme-aware normalization return `Result` values with source byte ranges. Invalid UTF-8 is rejected before scene construction.
- `hw::engine::GenerationSettings`: page size/margins in mm, em size, line height, space width, tab columns, bounded scale/shear/tracking ranges, seed, algorithm version, and maximum page count.
- `hw::engine::generate(text, const ProfileSnapshot&, settings) -> Result<GenerationResult>`.
- `GenerationResult` contains an immutable `Scene`, structured diagnostics, and `export_allowed`; diagnostics include stable code/severity and original UTF-8 byte ranges.
- `Scene` contains source text, profile ID/hash, seed/version, physical pages, ordered page-space styled paths, per-item bounds/advance/source ranges, explicit missing-glyph items, and a disclosure string.
- RNG is fixed PCG-XSH-RR 64/32 with a documented state transition, unbiased integer range selection, and a test vector. No `std::hash` or standard-library distribution is persisted.
- CLI JSON uses the pinned nlohmann/json library at the command boundary; the core engine does not serialize or depend on JSON.

## Ordered tasks and checkpoints

### Checkpoint 1 — Unicode primitives and generation model

- [x] Write failing tests for UTF-8 decoding, NFC, grapheme source mapping, whitespace classification, bidi/control classification, path bounds, and invalid settings.
- [x] Add `hw_unicode` and `hw_engine` target skeletons; demonstrate the tests fail because the new APIs are absent.
- [x] Implement the shared Unicode API and immutable engine/scene values; make `hw_io` consume the shared NFC/case-fold helpers instead of duplicating utf8proc calls.
- [x] Build and run focused Unicode/profile-loader tests. Ensure `hw_engine` does not link `hw_io` or Qt.

### Checkpoint 2 — Tokenization and deterministic placement

- [x] Add tests for empty text, spaces/tabs, CRLF, punctuation, longest multi-scalar glyph keys, decomposed source ranges, unsupported RTL/controls, and missing glyph diagnostics.
- [x] Add a PCG-XSH-RR test vector and tests for weighted authored variant choice, fixed seed repeatability, and different-seed scene variation.
- [x] Implement tokenization, source mapping, weighted selection, baseline-anchored transforms, and explicit missing placeholders; do not omit unsupported text silently.

### Checkpoint 3 — Measurement, wrapping, pages, and CLI

- [x] Add tests for measured advances, whole-word wrapping, overlong-word split diagnostics, tabs, explicit line breaks, multiple pages, page overflow, max-page limits, and finite output geometry.
- [x] Implement bounded page layout and immutable scene generation using only `hw_profile`, `hw_geometry`, `hw_domain`, and `hw_unicode`.
- [x] Add a synthetic phrase profile, versioned scene JSON serialization at the CLI boundary, and `hwcli generate` with required text and seed arguments.
- [x] Test CLI syntax and output, parse its JSON in tests, verify disclosure/source ranges/diagnostics, and confirm generation leaves profile sources unchanged.

### Checkpoint 4 — Benchmark and milestone evidence

- [x] Add an opt-in `hw_engine_bench` target using an in-memory synthetic profile with 10 variants per key and a 2,000-glyph one-page workload.
- [x] Build/run the benchmark in Release; record host, toolchain, compiler flags, input, warmup/iteration count, median, p95, and observed page count. Do not claim QA target performance unless measured.
- [x] Run full dev, Release, and ASan/UBSan configure/build/CTest; run the benchmark; inspect Qt-free engine/unicode link graph and run `git diff --check`.
- [x] Update `STATUS.md`, `docs/ENGINE.md`, `docs/QA.md`, `docs/BUILD.md`, README, ADR, and this plan with actual results and remaining limits.
- [x] Do not begin M3 until the M2 roadmap gate passes.

## Validation commands

```sh
cmake --fresh --preset dev
cmake --build --preset dev
ctest --preset dev --output-on-failure
cmake --preset release
cmake --build --preset release
ctest --preset release --output-on-failure
cmake --preset sanitize
cmake --build --preset sanitize
ctest --preset sanitize --output-on-failure
cmake --preset release -DHW_BUILD_BENCHMARKS=ON
cmake --build --preset release --target hw_engine_bench
out/build/release/hw_engine_bench
```

Expected outcomes are successful configure/build, all registered tests passing, repeatable JSON for fixed input/seed/version, and a benchmark report generated from actual run output. No test count or performance number is assumed in advance.

## Failure and rollback handling

- Keep changes on the existing M1 work branch. If the Unicode refactor changes loader behavior, revert only the refactor or keep a compatibility wrapper while preserving the passing M1 loader suite.
- If a scene transform or layout violates geometry limits, return a structured error/diagnostic and do not silently clamp or substitute artwork.
- If a benchmark exposes a regression or exceeds a QA hypothesis, report the measurement and profile it; do not weaken correctness bounds or fabricate a passing result.
- Do not modify original M1 sample artwork. The new generation fixture is synthetic and separate.

## Open questions resolved for M2

- Long words wider than the page are split between authored glyph keys with a `WORD_SPLIT` warning; any individual overflowing glyph receives a `PAGE_OVERFLOW` error diagnostic and stays represented in the scene.
- Missing glyphs get geometry-free placeholder items with their normalized key and source range; no system font or alternate profile is used.
- Whitespace is layout; CRLF is one line break, tabs advance to the next configured tab stop, and supported Unicode space separators use configured word spacing.
- `hwcli generate` writes scene JSON to stdout. File output, batch processing, and export are deferred to M8.

## Decision log

- M1 already pinned utf8proc; factor common operations into `hw_unicode` so geometry/profile/engine ownership remains independent of `hw_io`.
- Use PCG-XSH-RR 64/32 with explicit seed/algorithm version; custom rejection sampling avoids unspecified `std::uniform_int_distribution` behavior.
- Materialize transformed path points in millimeters in the scene. Preview/export later consume the same resolved geometry.
- Keep the scene JSON serializer in `hw_cli` for M2. Persistent canonical `.hwproject`/scene serialization belongs to M4.

## Progress and acceptance

- [x] Checkpoint 1 complete.
- [x] Checkpoint 2 complete.
- [x] Checkpoint 3 complete.
- [x] Checkpoint 4 complete.
- [x] M2 acceptance matrix passes and `STATUS.md` records actual evidence.

M2 is complete only after the roadmap acceptance cases pass, fixed-seed scene output is stable, alternate seeds can alter authored variation, page/source diagnostics are explicit, a real Release benchmark baseline is recorded, and dev/Release/ASan-UBSan suites pass. M3 stays not started if any gate remains unmet.
