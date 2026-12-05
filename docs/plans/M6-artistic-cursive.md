# M6 — Artistic cursive layout

## Purpose and user outcome

Allow the user to author contextual glyph variants, multi-key ligatures, bounded entry/exit anchors, and named cursive presets. Generate repeatable scenes with a discrete fallback, then select and move scene placements with exact undo/redo and `.hwproject` persistence. Preview and SVG/PDF/PNG export must use the same edited immutable scene and retain generated-artwork disclosure.

## Current repository facts and assumptions

- The project uses C++23, Qt 6 Widgets, CMake/Ninja and vcpkg; toolchain versions and dependency baseline are recorded in [`../adr/0001-toolchain-and-build.md`](../adr/0001-toolchain-and-build.md) and `docs/BUILD.md`.
- `hw_profile`, `hw_io`, `hw_engine`, `hw_application`, `hw_render_qt` and `hw_widgets` form the enforced dependency layers. Domain/geometry/profile/Unicode/engine/application stay Qt-free.
- Canonical source data remains profile JSON plus constrained static SVG. The `.hwproject` stores an embedded profile and the frozen materialized scene; loading never regenerates it.
- M1–M5 are complete. M6 is not accepted until its clean five-preset build/test matrix and the roadmap criteria pass.
- All illustrations and tests use the synthetic `examples/m6-cursive-profile`; test saves target temporary directories. The source fixture is read-only.

## Scope and non-goals

In scope: `.hwprofile` v2 context/anchor/ligature/preset data with a v1 reader; deterministic context resolution, longest safe ligature matching, bounded anchor joins and persistent placement IDs; `hwscene` v2 with a v1 reader; Qt-free scene edit transactions; context/anchor/ligature authoring; document preset selection; page-space placement dragging and exact undo/redo; scene/project/export round trips; visual QA and documentation.

Out of scope: proximity-inferred joins, inferred pen motion, crossing whitespace or line boundaries, automatic handwriting-authenticity claims, schema changes to `.hwproject` v1, full RTL shaping, M7 scan import, and committing/pushing without an explicit workflow request.

## Relevant files and boundaries

| Layer | Responsibilities |
|---|---|
| `hw_profile`, `hw_io` | Profile values, validation, canonical `.hwprofile` v2, bounded SVG/member loading |
| `hw_engine` | Context and ligature resolution, deterministic variant selection, bounded anchor correction, scene IDs |
| `hw_application` | `hwscene` v2 codec, `.hwproject` compatibility, copy-on-edit `SceneEditSession` |
| `hw_widgets` | Glyph/ligature authoring, preset UI, placement mode, QUndoCommand adapter |
| Tests and docs | Synthetic fixtures, engine/storage/widget/render coverage, ADR 0007 and status evidence |

Primary implementation paths include `include/hw/profile/`, `src/profile/`, `src/io/`, `include/hw/engine/`, `src/engine/`, `include/hw/application/`, `src/application/`, `include/hw/ui/`, `src/ui/`, and `tests/{unit,integration,visual}/`.

## Data and behavior decisions

- Context categories are `isolated`, `initial`, `medial`, and `final`. Prefer a context match, then unrestricted variants; if unavailable, use all authored variants as the compatibility fallback rather than omitting a glyph.
- Ligatures have stable IDs and 2–32 ordered keys. NFC-normalized longest matches cannot cross whitespace, hard breaks, missing keys, or soft wraps. A fitting ligature is an atomic wrap unit; an overwide ligature expands to discrete keys before splitting.
- Source ranges remain byte offsets into original UTF-8, including multibyte and combining forms.
- Entry/exit anchor correction is available only with a selected preset, within one unbroken word, with both anchors present and within the preset's maximum correction. Otherwise preserve discrete geometry.
- Empty preset selection uses the visible numeric controls and disables anchor correction. Preset selection stores a stable ID in generation settings.
- Scene edits operate on a validated immutable-scene copy in page millimeters. A completed drag becomes one undo command storing exact before/after item snapshots. Reject invalid/out-of-page geometry; preserve ID/source fields and recalculate bounds.
- Write `.hwprofile` v2 and `hwscene` v2; continue reading profile/scene v1. Retain `.hwproject` v1 and its existing frozen-scene behavior.

## Ordered tasks and checkpoints

1. Add profile types, complete-snapshot validation, strict `.hwprofile` v2 writer/reader, transactional `ProfileEditSession`, and immutable synthetic fixture.
2. Add deterministic contexts, ligature matching/width fallback, bounded anchor joins, source mapping, persistent IDs, engine and CLI coverage.
3. Version the scene codec and preserve old projects/settings without regeneration.
4. Add a Qt-free `SceneEditSession` for validated translation and exact snapshot restore.
5. Add glyph context/anchor controls and ligature authoring with explicit save and undo/redo.
6. Add stable-ID preset selection, explicit placement-adjust mode, hit testing, page-mm drag, exact undo/redo, project persistence and exports from the edited scene.
7. Create and inspect the deterministic comparison artifact; write ADR 0007; update user, format, engine and QA docs; run the clean build matrix; record truthful M6 acceptance in `STATUS.md`.

Each task is test-first: add or change a focused regression, observe its failure, implement, then pass the targeted gate before advancing. The current SDD task ledger is `.superpowers/sdd/2026-12-04-m6-artistic-cursive/progress.md`.

## Validation commands

Focused Task 6 gate:

```sh
cmake --build --preset gui-dev --target hw_widgets_tests hw_render_tests hw_project_store_tests --parallel 4
ctest --preset gui-dev -R 'WidgetsTests|RenderTests|ProjectStoreTests' --output-on-failure
```

Visual QA:

```sh
cmake --build --preset gui-dev --target hw_m6_visual_qa --parallel 4
QT_QPA_PLATFORM=offscreen out/build/gui-dev/hw_m6_visual_qa examples/m6-cursive-profile out/qa/m6-cursive-comparison.png
```

Final matrix (Qt variables are required for GUI presets on this host):

```sh
export VCPKG_ROOT="$HOME/.cache/handwriting-studio/vcpkg"
export HW_QT_ROOT="$HOME/.cache/handwriting-studio/qt/6.12.0/macos"
cmake --fresh --preset dev
cmake --build --preset dev --parallel 4
ctest --preset dev
cmake --fresh --preset release
cmake --build --preset release --parallel 4
ctest --preset release
cmake --fresh --preset sanitize
cmake --build --preset sanitize --parallel 4
ctest --preset sanitize
cmake --fresh --preset gui-dev
cmake --build --preset gui-dev --parallel 4
ctest --preset gui-dev
cmake --fresh --preset gui-release
cmake --build --preset gui-release --parallel 4
ctest --preset gui-release
git diff --check
otool -L out/build/dev/hw_engine_tests
```

Record the exact test totals and skips for each preset. Compare fixture hashes before and after the matrix. Do not claim cross-platform GUI evidence from this macOS run.

## Failure and rollback handling

- Profile or scene edits happen on validated candidate copies; failed edits preserve the prior snapshot.
- Invalid archive members, paths, unknown schema fields, malformed SVG, non-finite values and resource-limit violations fail closed.
- The test fixture is never a save target. Atomic archive writes preserve a prior valid destination when staging or validation fails.
- A failed clean-matrix leg means M6 remains partial and M7 stays not started. Record the observed failure in `STATUS.md`; do not weaken the acceptance gate.

## Open questions

None. The builder review resolved overwide ligature behavior and page-edge movement bounds before implementation.

## Decision log

- Use explicit authored ligature sequences and anchors rather than inferred joins.
- Keep profile/scene/renderer boundaries and immutable scene ownership.
- Use v2 profile and scene writers with v1 readers; retain the project container version.
- Use stable placement IDs and exact item snapshots for repeatable manual-edit undo/redo.
- Do not commit or push without an explicit repository workflow request.

## Progress and evidence

- Tasks 1–5 completed with focused profile, engine, codec, application, editor, and writer gates.
- Task 6 completed. `ctest --preset gui-dev -R 'WidgetsTests|RenderTests|ProjectStoreTests' --output-on-failure` passed 47/47 tests. Coverage includes preset ID persistence, ID-based item selection, page-space drag, exact scene JSON before/after undo/redo, `.hwproject` save/open with stable ID and moved position, and SVG/PDF/PNG disclosure after edits.
- Task 7 visual QA completed: `out/qa/m6-cursive-comparison.png` is a 1848 × 336 triptych. Its fixed-seed generator confirms two discrete items, one authored ligature item, and a 2.52 mm bounded anchor shift. The image was inspected; all panels show the disclosure. Exact command and observation are in `docs/QA.md`.
- Final matrix complete after independent review fixes: clean dev/release/sanitize each passed 151/151; clean gui-dev/gui-release each passed 193/193 with no skips. The first clean dev test run failed because an older CLI assertion still expected scene schema 1; after changing it to schema 2 plus placement-ID checks, the full dev run passed. Final review then added regressions for v1 contexts, item/page bound consistency, physical-page containment, and placement-edit eligibility; GUI Debug and Release were cleanly rebuilt and retested after the final UI fix.
- Final checks complete: `git diff --check` passed; `otool -L out/build/dev/hw_engine_tests` contains no Qt library; all 11 synthetic M6 fixture files matched their pre-matrix SHA-256 values. `STATUS.md` now records the evidence and the GUI smoke limitations inherited from M5.

## Final acceptance

M6 is accepted only when the roadmap requirements are covered, the visual artifact has been inspected, all five clean matrix legs pass with actual totals recorded, `git diff --check` passes, `hw_engine_tests` links no Qt libraries, the synthetic fixture is unchanged, and `STATUS.md` records evidence and known limits. M7 must remain not started until every gate passes.
