# M4 Persistent Projects Design

## Intent

M4 gives the document window a self-contained `.hwproject` file. A project must reopen without the original profile path, preserve its last resolved scene and the input/settings used to create it, and require an explicit Generate action before replacing that frozen scene. Recovery data must live at a separate local path so startup recovery cannot overwrite the named project.

## Goals

- Save and open a versioned, validated `.hwproject` archive.
- Embed a canonical profile snapshot and the complete resolved scene, including diagnostics and disclosure.
- Preserve UTF-8 source text, all generation settings, profile identity/hash, project ID, and monotonically increasing project revision.
- Replace a saved file atomically; a failed save leaves the old file readable.
- Autosave to a dedicated recovery file and ask before restoring or discarding recovery data.
- Keep a bounded local list of recent project paths without introducing SQLite before a measured need.
- Exercise persistence with synthetic profiles and scenes only.

## Non-goals

- No profile editing or profile revision authoring (M5).
- No page backgrounds/assets, presets, or manual scene adjustments in this milestone.
- No database index, cloud sync, arbitrary ZIP extraction, or network access.
- No automatic regeneration while opening a project.

## Constraints

- Follow the `.hwproject` structure in `docs/FORMATS.md`; unknown format versions and unknown v1 fields fail explicitly.
- Apply the archive limits, path traversal/duplicate-name checks, finite-number checks, and UTF-8 validation from the project rules.
- Keep `hw_domain`, `hw_geometry`, `hw_profile`, `hw_unicode`, and `hw_engine` Qt-free. Persistence and the shared `hwscene` codec live in the core-only Qt-free application/I/O layer; dialogs, recent-file preferences, and recovery prompts stay in Widgets.
- Continue rendering/exporting only the immutable scene already used by M3.
- Profile data in the archive is embedded under `profile/`, never referenced by a source path.

## Approaches considered

1. **External profile reference plus scene file.** Small and easy to inspect, but fails the required offline reopen when the profile is renamed or deleted.
2. **SQLite project database.** Good for indexing and migrations, but adds a dependency and does not provide the portable single-file project format already specified. Recent paths do not justify this now.
3. **Bounded ZIP snapshot with canonical JSON and embedded profile/scene (selected).** Matches the specified `.hwproject`, reuses pinned libzip and the existing profile format, is portable as one file, and can validate all members before publishing a snapshot. It needs explicit archive limits and a careful serializer, which become testable interfaces rather than reasons to weaken the format.

The project owner asked to continue the complete roadmap without stopping for routine decisions, so option 3 is the implementation decision for M4.

## Data and runtime behavior

- `manifest.json` identifies `hwproject` version 1 and carries project ID, project revision, and hashes for every other archive member.
- `project.json` stores source text and validated `GenerationSettings`, including the seed as a decimal string, engine algorithm version, and the identity/hash of the profile used for the frozen scene.
- `profile/` stores the same canonical manifest/profile/metadata/SVG structure as `.hwprofile`, with paths relative to that prefix.
- `scene.json` stores the resolved `hwscene` version-1 data, including ordered pages/items/path commands, diagnostics, `export_allowed`, and disclosure. Loading restores this exact scene and never calls the generator.
- CLI output and project persistence use one application-level `hwscene` codec, so persisted JSON cannot silently diverge from the M2 inspection contract.
- The embedded profile is decoded through the same profile validation and SVG subset pipeline as an external `.hwprofile`.
- Saving writes a staging archive in the destination directory, closes and verifies it, then performs a platform atomic replacement. Temporary files are removed on every failure path.
- Recovery uses a distinct file under the operating system application-data directory. Startup offers Recover or Discard; restoring recovery leaves the original project path untouched and the next ordinary Save uses Save As until the user chooses a destination.
- Recent paths use a bounded `QSettings` list. SQLite is deferred until a catalog benchmark shows a need.

## Failure behavior

- Missing required entries, path traversal, duplicate/case-fold-colliding names, excessive compressed/expanded data, unsupported versions, unknown v1 fields, digest mismatch, malformed JSON/SVG, non-finite geometry, inconsistent profile/scene IDs, or invalid source ranges return a structured error and publish no partial snapshot.
- Cancellation or a failed staging write cannot replace an existing project.
- Recovery is never committed to the named project automatically.
- A saved frozen scene remains exportable according to its stored diagnostics; Generate explicitly creates a new scene from the embedded profile and saved/current settings.

## Validation

Use unit/integration tests with real synthetic profiles, real archive files, and the real engine. Required cases include round-trip equality for settings and frozen scene; reopen after the source profile is renamed/deleted; explicit generation from the embedded profile; malformed and traversal archives; unsupported schema; corrupted digest; staged-write failure preserving the old file; recovery saved separately from the original; and widget-driven Save/Open/recovery/recent-project behavior. Run core and GUI Debug/Release test presets and ASan/UBSan where applicable before the M4 gate.
