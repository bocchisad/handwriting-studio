# ADR 0006: Self-contained `.hwproject` archive

- Status: Accepted for M4 implementation.
- Date: 2026-12-04.

## Context

M4 requires projects to reopen after the original profile is moved or deleted, keep the resolved scene frozen, and use atomic replacement and separate recovery data. The accepted format already defines `.hwproject` as a ZIP with `manifest.json`, `project.json`, `profile/`, `scene.json`, and optional assets. `hw_io` already depends on pinned libzip and validates bounded `.hwprofile` archives. Domain, geometry, profile, Unicode, and engine targets must remain Qt-free.

## Decision

Implement version-1 projects as bounded ZIP snapshots. Store a strict project manifest with ID, revision and SHA-256 digests for every other entry; store source text and the full validated generation settings in `project.json`; store the resolved M2 `hwscene` result unchanged in `scene.json`; and embed a canonical `.hwprofile` structure below `profile/`. Project loading uses the existing profile validation and restricted SVG path rules. It reconstructs a snapshot but never runs generation. Regeneration remains an explicit UI action using the embedded profile.

The project service remains Qt-free in `hw_application` and uses the existing `hw_io` archive/profile boundary. The M2 `hwscene` encoder moves from the CLI into a shared application codec so CLI output and persisted scenes use one schema implementation; the same codec strictly decodes frozen scenes. The application target is available in the core-only build. Atomic save stages in the destination directory, flushes and validates the completed archive, then uses a platform replace adapter. Any failure before replace removes the staging file and leaves an existing destination readable. Autosave uses one distinct app-data recovery path. Recent projects use a bounded `QSettings` list; SQLite is deferred until catalog measurements justify it.

Project metadata retains the source profile hash used to create the frozen scene separately from the canonical embedded profile's recomputed archive hash. Canonical serialization can change archive bytes while preserving the validated profile model; conflating these hashes would prevent an offline-loaded project from being saved again without falsely relabeling its scene.

## Alternatives considered

- Referencing an external profile was rejected because it cannot reopen offline.
- SQLite as the project format was rejected because it is unnecessary for a single-file portable snapshot; recent-file metadata is small and local.
- A ZIP snapshot was selected because it matches `docs/FORMATS.md`, reuses the pinned archive dependency, and keeps the project self-contained. The costs are strict archive validation and a canonical serializer, both covered by M4 tests.

## Consequences

- The project format is versioned and strict; unsupported versions or unknown version-1 fields fail with diagnostics.
- An embedded profile is a self-contained snapshot and is not silently refreshed from a later profile revision.
- The saved scene is authoritative for reopen and export even if the embedded profile would generate a different scene under a future engine version.
- Autosave and named-project save are separate destinations; recovery requires a user choice before restore or discard.
- No SQLite dependency or index migration is introduced in M4.

## Validation

The implementation plan is [`docs/plans/M4-project-storage.md`](../plans/M4-project-storage.md). The M4 gate requires real archive round trips, profile-source removal, frozen-scene/settings preservation, explicit regeneration, malformed archive rejection, deterministic failed replacement preserving the old project, separate recovery, and widget-level Save/Open/recent/recovery checks. Build and CTest evidence will be added to `STATUS.md` only after commands run.
