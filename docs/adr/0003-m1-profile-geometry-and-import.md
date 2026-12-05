# ADR 0003: M1 profile, geometry, and import boundaries

- Status: accepted for M1
- Date: 2026-12-03

## Context

M1 must load the synthetic profile, validate metrics and variants, parse editable static SVG paths, normalize glyph keys, and reject unsafe or oversized profile archives. The existing architecture requires geometry to depend on domain, and keeps the engine independent of file I/O. A profile variant must combine metadata with canonical geometry, so placing that model directly in `hw_domain` would reverse the dependency direction.

## Decisions

- Add `hw_profile`, depending only on `hw_domain` and `hw_geometry`, to hold immutable `ProfileSnapshot`, metrics, glyph keys, and variants. `hw_io` constructs snapshots and depends on profile/domain/geometry; later `hw_engine` can consume snapshots without depending on file readers.
- Keep `hw_domain` free of Qt and third-party parser dependencies. Add M1-only vcpkg dependencies at the verified baseline: nlohmann/json 3.12.0 port revision 2 (MIT), utf8proc 2.12.0 (MIT plus Unicode data terms), pugixml 1.16 (MIT), libzip 1.11.4 (BSD-3-Clause), and OpenSSL 3.5.10 (Apache-2.0). Link the documented CMake targets after confirming the installed package configs.
- Use pugixml only to parse bounded XML structure; implement a strict allow-list and a small, complete SVG path-data tokenizer for absolute/relative M/L/Q/C/Z commands. Reject transforms, arcs, CSS, nested containers, external references, DTDs/entities, and unsupported elements with a stable diagnostic. Do not render or execute SVG.
- Read profile directories and ZIP archives through a common bounded source abstraction. Never extract archive contents. Validate declared and actual entry sizes, cumulative bytes, names, duplicates/case-fold collisions, symlinks, UTF-8/NFC, and hashes.
- Keep v1 parsing strict for unsupported fields: return an explicit `UNSUPPORTED_FEATURE` diagnostic rather than discarding data. The M1 loader reserves `ligatures/` for M6 and rejects it until the profile model can preserve authored ligature sequences and geometry.
- Preserve geometry values in `hw_geometry`; profile values compose from `hw_domain` and geometry. Return loaded snapshots as `shared_ptr<const ProfileSnapshot>`.
- Use OpenSSL EVP SHA-256 for optional per-entry hashes and stable snapshot content identity. Entry hashes cover exact uncompressed bytes, excluding the manifest itself. The snapshot digest frames each sorted normalized entry path and exact content with fixed-width lengths.
- Enforce the initial `docs/FORMATS.md` limits: archive 128 MiB compressed / 512 MiB expanded, 25,000 entries, 32 MiB per entry, SVG 1 MiB, 50,000 path commands per glyph, coordinate magnitude 1e6, and JSON/XML depth 64. Count actual bytes as they are read and fail on short, overlong, or over-limit input.
- Add `hwcli validate-profile <path>` for a directory or `.hwprofile` archive; validation is read-only and reports the error code and entry/path context.

## Alternatives considered

- Put models and file parsing in `hw_domain`: rejected because it couples core domain values to parser libraries and archive I/O.
- Put the snapshot model in `hw_io`: rejected because future generation would then depend on the file boundary to consume a profile.
- Use Qt SVG classes to parse artwork: rejected because M1 must remain Qt-free and Qt's renderer does not expose a canonical editable path model.
- Write a custom XML parser or cryptographic digest: rejected because maintained parser/crypto libraries are already pinned and validated in the project baseline.
- Extract ZIP files to a temporary directory: rejected because parsing can be done directly from bounded streams and extraction adds traversal, symlink, cleanup, and race hazards.

## Consequences and validation

- The CMake graph gains `hw_geometry`, `hw_profile`, `hw_io`, and `hwcli`; domain/geometry/profile remain Qt-free.
- OpenSSL adds one portable runtime/build dependency for stable hashes; its license is Apache-2.0. The third-party notice process remains a release task.
- M1 does not flatten SVG transforms. Authors must provide already-normalized paths; this avoids accepting hidden coordinate changes in the first importer.
- `docs/FORMATS.md` defines optional manifest entry hashes as lowercase SHA-256 of exact uncompressed entry bytes. The loader verifies them and tests reject mismatches.
- Unit, integration, and CLI tests cover sample directory/archive loading, geometry and metrics, UTF-8/NFC, invalid XML/JSON/paths, duplicate IDs, traversal, symlinks, case-fold collisions, resource limits, unsupported SVG, hashes, and source immutability. The full dev/release/sanitizer presets and hosted CI are required before M1 can be marked complete.
