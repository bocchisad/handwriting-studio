# M1 Profile and Geometry Design

## Intent

M1 turns the synthetic profile format into validated, immutable C++ data and provides the Qt-free geometry and import primitives needed by later generation and editing milestones. The user-facing result is a `hwcli validate-profile <path>` command that checks the bundled directory fixture or a `.hwprofile` archive and reports clear structured failures.

## Goals

- Load the v1 JSON profile, glyph metadata, and constrained SVG artwork into an immutable profile snapshot.
- Normalize and validate UTF-8 glyph keys as NFC without modifying source files.
- Provide finite path geometry, exact centerline bounds for line/quadratic/cubic segments, affine transforms, baseline mapping, and unit conversion.
- Reject malformed, unsupported, unsafe, duplicate, oversized, or inconsistent inputs with stable error codes and actionable diagnostics.
- Keep domain, profile, and geometry targets free of Qt. Do not extract archive entries to disk.
- Verify a `.hwprofile` archive without trusting entry paths or declared uncompressed sizes; enforce the documented input limits while reading.
- Make the real profile validation path available to tests and a small CLI.

## Non-goals

- Generation/layout, GUI, drawing/editing, thumbnail rendering, scans/OCR, project archives, profile authoring, storage mutation, or M2/M3 work.
- Arbitrary SVG, XML entity processing, external resources, raster images, scripts, animation, transforms, or inferred pen motion.
- General Unicode shaping or bidirectional layout.

## Approaches considered

1. Put every model and parser in `hw_domain`. This is compact, but makes the domain depend on XML, JSON, Unicode, ZIP, and geometry concerns and violates the documented target boundaries.
2. Put `ProfileSnapshot` in `hw_io`. This keeps dependencies simple initially but forces the future engine to consume a file-I/O layer just to read immutable profile values.
3. Add a small `hw_profile` core model above `hw_domain` and `hw_geometry`, with `hw_io` as the only parsing boundary. This keeps domain values dependency-light, lets geometry remain a domain-dependent algorithm layer, and gives both the CLI and later engine one validated snapshot type. **Selected** because it matches the documented dependency direction and scales to M2 without coupling the engine to files.

The boundary will use the repository-selected vcpkg libraries: nlohmann/json 3.12.0 port revision 2 for JSON, utf8proc 2.12.0 for UTF-8/NFC, pugixml 1.16 for XML structure, and libzip 1.11.4 for in-memory bounded archive reads. OpenSSL 3.5.10 (Apache-2.0) will supply SHA-256 through EVP for snapshot identity and optional manifest entry hashes; no handwritten cryptography or platform-specific hash adapter will be added. These versions and target metadata were confirmed against the pinned vcpkg baseline and local port files.

## Architecture and interfaces

- `hw_domain`: stable `ErrorCode`, `Error`, and `Result<T>`; no third-party dependency.
- `hw_geometry`: finite `Point`, `Bounds`, affine transform, path command and paint value types, plus validation, extrema, conservative stroke bounds, glyph-baseline mapping and glyph-unit-to-mm conversion; depends on `hw_domain` only.
- `hw_profile`: metrics, glyph/context/variant values, and `ProfileSnapshot`; snapshot owns sorted glyph data and a lowercase SHA-256 content identity, and is returned to consumers as `shared_ptr<const ProfileSnapshot>`; depends on domain and geometry.
- `hw_io`: directory/ZIP source reader, bounded JSON and SVG readers, Unicode normalization, profile construction and hash verification; depends on domain/profile/geometry and the four selected parser libraries plus OpenSSL.
- `hwcli`: `validate-profile <path>` prints the profile id, revision, glyph/variant counts, and content hash on success. It returns 0 for success, 2 for invalid command syntax, and 1 for an input/validation failure. It never rewrites the input.

Public C++ entry point: `hw::io::load_profile(const std::filesystem::path&, const hw::io::LoadLimits&) -> hw::domain::Result<std::shared_ptr<const hw::profile::ProfileSnapshot>>`.

Paths are sequences of Move, Line, Quadratic, Cubic, and Close commands. Bounds include analytic quadratic/cubic extrema; stroke expansion is conservative and documented. Affine point transforms use `x'=a*x+c*y+e`, `y'=b*x+d*y+f`; composition is outer-after-inner. Transforming a styled path scales stroke width by `sqrt(abs(det(linear_part)))`, rejecting singular/non-finite transforms. SVG accepts a static root SVG with the standard namespace and a valid `viewBox`, containing only path elements. Path data accepts absolute and relative M/L/Q/C/Z commands; all other commands and elements fail as `UNSUPPORTED_SVG`. Only an explicit allow-list of fill/stroke presentation attributes is accepted. DOCTYPE/entity declarations, unknown namespaces, event/style attributes, transforms, external URLs, and malformed/trailing path data fail before artwork enters the snapshot.

The source may be a profile directory or a ZIP archive. ZIP entries are read directly through libzip and never extracted. Both source forms reject symlinks, unsafe/absolute/traversal names, duplicate and case-fold-colliding names, invalid UTF-8 names, inconsistent metadata, and resource-limit violations. Initial limits follow `docs/FORMATS.md`: compressed archive 128 MiB, expanded content 512 MiB, 25,000 entries, 32 MiB per entry, 1 MiB per SVG, 50,000 path commands per glyph, absolute coordinates 1e6, JSON/XML nesting depth 64, and at most 100,000 XML nodes per SVG. Declared compressed/expanded sizes are checked before reading, and actual bytes are counted while streaming; short, overlong, or over-limit entries fail. Manifest `entry_hashes`, when present, are lowercase SHA-256 of exact uncompressed entry bytes. The snapshot content hash covers sorted normalized relative names and exact bytes with length-prefix framing, so equivalent directory and archive contents have the same identity.

Glyph keys must be valid UTF-8, nonempty, NFC, and valid Unicode scalar sequences; the loader normalizes incoming keys and rejects collisions after normalization. Profile and manifest IDs must match. `units_per_em` is an integer in [1, 1,000,000]; `baseline` is in [0, units_per_em]; `ascender` and `x_height` are positive, `ascender <= baseline`, and `x_height <= ascender`; `descender` is in [0, units_per_em - baseline]. Every metric is finite. Variant baseline and advance are in [0, 1,000,000], weight is in (0, 1,000,000], and all are finite. Zero advance is allowed only when every Unicode scalar in the key has Unicode category Mn, Mc, or Me; otherwise advance is positive. Glyph keys are unique after NFC normalization and variant IDs are unique within each glyph. Each metadata SVG filename is one valid UTF-8 safe relative filename and is resolved only beneath its glyph directory/archive prefix.

## Constraints and anti-goals

- Keep the current M0 `hw_domain` tests and Qt-free link property intact.
- Do not silently discard unsupported SVG features or silently skip unknown required profile files.
- Never mutate a directory fixture or archive during validation. No SVG is rendered or executed.
- Do not add unpinned libraries, app-wide licensing decisions, or machine-specific paths.
- Treat M1 limits as enforced defaults; any change must be reflected in tests and `docs/FORMATS.md`.

## Verification

Unit tests cover structured errors, finite geometry, exact curve bounds, transform composition, baseline/unit conversions, UTF-8/NFC keys, metrics and duplicate identifiers. Parser and loader tests cover the sample directory and archive, malformed XML/JSON, invalid geometry, unsupported SVG, traversal, symlinks, case-fold collisions, duplicate IDs, oversized archive/entry/SVG/path/depth limits, bad hashes, and source-file immutability. CLI integration tests verify success output and nonzero failure codes. All domain/geometry/profile tests link no Qt. M1 passes only after the dev, release and sanitizer presets build and CTest passes on the available host; CI must also run the hosted Ubuntu/macOS matrix before claiming hosted coverage.

## Decisions owned by this implementation

- Introduce `hw_profile` to preserve the intended direction `geometry -> domain` while allowing a profile variant to contain canonical geometry.
- Use OpenSSL EVP SHA-256 because the format and architecture already rely on stable profile/content hashes; cost if wrong is one additional portable dependency and its Apache-2.0 notice.
- Reject SVG transforms in M1 rather than flattening them. Cost if wrong is that otherwise simple transformed artwork must be normalized by its author before import; this avoids hidden coordinate changes in the first importer.
- Hash exact source-entry bytes and frame the snapshot stream with lengths. This favors reproducible identity of stored sources over equivalence of semantically identical JSON formatting.
