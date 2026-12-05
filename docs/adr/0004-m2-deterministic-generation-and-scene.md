# ADR 0004: M2 deterministic generation and scene model

- Status: accepted for M2
- Date: 2026-12-04

## Context

M2 consumes immutable M1 profile snapshots and produces reproducible vector pages. Text handling must normalize to NFC while retaining original UTF-8 byte ranges. The engine cannot depend on file-loading adapters or Qt, and standard-library hash/distribution behavior cannot define persisted output.

## Decisions

- Introduce a small Qt-free `hw_unicode` target over the already pinned utf8proc 2.12.0 dependency. It owns UTF-8 decoding, grapheme-aware NFC/source mapping, Unicode whitespace, bidi, control, and case-fold primitives shared by `hw_io` and `hw_engine`; neither consumer depends on the other.
- Add `hw_engine`, depending on `hw_unicode`, `hw_profile`, `hw_geometry`, and `hw_domain`. The engine returns immutable scene values with physical millimeter coordinates, source ranges, page bounds, diagnostics, and a digital-artwork disclosure. It does not read files or serialize JSON.
- Use explicit algorithm version 1 and PCG-XSH-RR 64/32 with a documented fixed transition, plus rejection sampling for bounded integer selection. Do not rely on `std::hash`, `std::uniform_int_distribution`, global RNG, or worker ordering.
- Choose authored variants by their positive profile weights. Apply only validated scale, shear, and tracking ranges; preserve the source paths and include transformed geometry and transformed advances in the scene.
- Treat whitespace as layout, support LTR only, and report RTL, unsupported controls, missing glyphs, overlong-word splits, and page overflow with stable structured diagnostics and source ranges. Never substitute system-font outlines.
- Keep scene JSON output at `hw_cli`; `hwcli generate <profile> --text <utf8> --seed <uint64>` writes a versioned scene document to stdout. Persistent scene/project formats remain M4.
- Add an opt-in in-memory synthetic benchmark for 2,000 glyphs and 10 variants per key. Report actual measurements without turning QA hypotheses into unverified pass/fail claims.

## Alternatives considered

- Make `hw_engine` depend on `hw_io` for Unicode and loading: rejected because it couples generation to storage and reverses the intended architecture.
- Keep duplicate private utf8proc wrappers in engine and I/O: rejected because NFC, category, and source mapping behavior should have one implementation and one regression suite.
- Use `std::mt19937` with standard distributions: rejected because distribution and mapping details are not a stable persisted format contract.
- Serialize JSON inside the engine: rejected because the computation layer should own typed scenes, not a storage/CLI schema.
- Silently drop unsupported or missing characters: rejected because the source text and preview must make every omission visible.

## Consequences and validation

- The dependency graph gains `hw_unicode` and `hw_engine`; both are Qt-free, and neither links to `hw_io`.
- utf8proc becomes a private dependency of `hw_unicode` instead of a direct private dependency of the M1 loader; external CMake target remains `utf8proc::utf8proc`.
- Scene identity is defined by source/profile/seed/version/settings and ordered page items; engine version changes explicitly when generation semantics change.
- Unit and integration tests must cover Unicode/source mapping, fixed RNG vectors, repeatability, seed variation, missing data, line/page layout, and CLI JSON. A Release benchmark is recorded with machine/toolchain/input details; no performance target is claimed without repeated measurements.
