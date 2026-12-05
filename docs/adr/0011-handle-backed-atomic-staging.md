# ADR 0011: Handle-backed atomic staging writes

- Status: accepted as a security follow-up
- Date: 2026-12-05

## Context

The M9 security review found that archive and byte writers exclusively created a staging path, closed the returned handle, and later reopened the path for output. A process able to change the destination directory could replace that name between those operations, redirecting a write through a symlink.

Both `write_zip_archive_atomically` and `write_bytes_atomically` used this pattern. Project backups also rely on the byte writer, so fixing only ZIP output would leave the same boundary exposed.

## Decision

- A move-only RAII staging file keeps the exclusive-create native handle open until the write is flushed and atomically published. POSIX uses `open` with `O_CREAT | O_EXCL` and positional reads/writes; Windows uses `CreateFileW(..., CREATE_NEW, ...)` and handle-based I/O.
- ZIP output uses a libzip writable source callback through `zip_open_from_source`. The callback reads and writes only through the retained handle, enforces `max_compressed_bytes` during output, and flushes at libzip commit. It never reopens the staging name.
- Byte output writes through the retained handle. Before publication, both paths verify that the staging name still identifies the reserved regular file; if it was replaced, the operation fails and the destination is left untouched.
- Deterministic symlink-swap hooks are private to `hw_io`, compiled only when `HW_BUILD_TESTS` is enabled, and exercised by regression tests for ZIP and byte output.

## Alternatives considered

- Reopen the path and reject symlinks immediately before writing: rejected because the check and open would still be separated by a race.
- Build the full ZIP archive in memory, then copy it to the handle: rejected because it adds up to the configured compressed archive limit in peak memory. libzip already supports a writable custom source.
- Keep libzip's path-based writer and fix only byte writes: rejected because it leaves the report's ZIP staging boundary unchanged.

## Consequences and validation

- Staging data cannot be redirected to a replacement symlink between reservation and output. If the staging name changes during writing, the writer reports an I/O error instead of publishing it.
- ZIP writing now depends on libzip's documented writable-source callback contract. The callback implements seek, tell, read, write, commit, rollback, remove, stat, and error commands and catches exceptions at the C callback boundary.
- Tests first reproduced the byte-writer symlink overwrite on the prior implementation. After the change, both replacement tests confirm the victim and destination remain unchanged and that output reached the originally reserved file.
- Verification: full core CTest passed 166/166 in dev and 166/166 in the ASan/UBSan preset. Hosted run [47536368545](https://github.com/bocchisad/handwriting-studio/actions/runs/47536368545) passed all configured Ubuntu 24.04, macOS 15, and Windows 2025 jobs after the follow-up ZIP size-limit error mapping fix.

## References

- [libzip writable source callback documentation](https://libzip.org/documentation/zip_source_function/)
- [libzip archive open-from-source documentation](https://libzip.org/documentation/zip_open/)
