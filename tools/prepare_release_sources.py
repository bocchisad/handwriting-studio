#!/usr/bin/env python3
"""Stage exact Handwriting Studio and Qt sources for a macOS distribution package."""

from __future__ import annotations

import argparse
import gzip
import hashlib
import io
import os
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path, PurePosixPath


QT_VERSION = "6.12.0"
QT_SOURCE_NAME = f"qtbase-everywhere-src-{QT_VERSION}.tar.xz"
QT_SOURCE_SHA256 = "a951bd163c7b80fc6b8c88d7668fb56abf91c152373e13c10666763238131307"


class ReleaseSourceError(Exception):
    """Raised when the release source materials cannot be proven complete and exact."""


def _sha256(path: Path) -> str:
    digest = hashlib.sha256()
    try:
        with path.open("rb") as source:
            for chunk in iter(lambda: source.read(1024 * 1024), b""):
                digest.update(chunk)
    except OSError as error:
        raise ReleaseSourceError(f"cannot read {path}: {error}") from error
    return digest.hexdigest()


def _git(source_root: Path, *arguments: str) -> bytes:
    try:
        result = subprocess.run(
            ["git", "-C", str(source_root), *arguments],
            check=True, capture_output=True)
    except (OSError, subprocess.CalledProcessError) as error:
        raise ReleaseSourceError(f"git {' '.join(arguments)} failed in {source_root}") from error
    return result.stdout


def _qt_license_files(archive_path: Path) -> list[tuple[str, bytes]]:
    prefix = f"qtbase-everywhere-src-{QT_VERSION}/LICENSES/"
    licenses: list[tuple[str, bytes]] = []
    try:
        with tarfile.open(archive_path, "r:xz") as archive:
            for member in archive.getmembers():
                if not member.name.startswith(prefix) or not member.isfile():
                    continue
                relative = PurePosixPath(member.name).relative_to(prefix)
                if len(relative.parts) != 1 or relative.name in ("", ".", ".."):
                    continue
                stream = archive.extractfile(member)
                if stream is None:
                    raise ReleaseSourceError(f"cannot read Qt license file {member.name}")
                licenses.append((relative.name, stream.read()))
    except (OSError, tarfile.TarError) as error:
        raise ReleaseSourceError(f"cannot inspect Qt source archive: {error}") from error
    if not licenses:
        raise ReleaseSourceError("Qt source archive contains no top-level LICENSES files")
    if not any(name == "LGPL-3.0-only.txt" and contents for name, contents in licenses):
        raise ReleaseSourceError("Qt source archive is missing LICENSES/LGPL-3.0-only.txt")
    return sorted(licenses, key=lambda item: item[0].casefold())


def _write_bytes(path: Path, contents: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary_path: Path | None = None
    try:
        with tempfile.NamedTemporaryFile("wb", dir=path.parent,
                                         prefix=f".{path.name}.", suffix=".tmp",
                                         delete=False) as temporary:
            temporary_path = Path(temporary.name)
            temporary.write(contents)
            temporary.flush()
            os.fsync(temporary.fileno())
        os.replace(temporary_path, path)
    except OSError as error:
        if temporary_path is not None:
            temporary_path.unlink(missing_ok=True)
        raise ReleaseSourceError(f"cannot write {path}: {error}") from error


def _copy_verified_qt_archive(source_path: Path, destination_path: Path) -> str:
    destination_path.parent.mkdir(parents=True, exist_ok=True)
    source_fd: int | None = None
    temporary_path: Path | None = None
    try:
        source_flags = os.O_RDONLY | getattr(os, "O_NOFOLLOW", 0)
        source_fd = os.open(source_path, source_flags)
        if not stat.S_ISREG(os.fstat(source_fd).st_mode):
            raise ReleaseSourceError("Qt source archive must be a regular, non-symlink file")
        digest = hashlib.sha256()
        with os.fdopen(source_fd, "rb") as source:
            source_fd = None
            with tempfile.NamedTemporaryFile("wb", dir=destination_path.parent,
                                             prefix=f".{destination_path.name}.", suffix=".tmp",
                                             delete=False) as temporary:
                temporary_path = Path(temporary.name)
                for chunk in iter(lambda: source.read(1024 * 1024), b""):
                    digest.update(chunk)
                    temporary.write(chunk)
                temporary.flush()
                os.fsync(temporary.fileno())
        actual_hash = digest.hexdigest()
        if actual_hash != QT_SOURCE_SHA256:
            raise ReleaseSourceError("staged Qt source archive SHA-256 mismatch")
        os.replace(temporary_path, destination_path)
        temporary_path = None
        return actual_hash
    except ReleaseSourceError:
        raise
    except OSError as error:
        raise ReleaseSourceError(f"cannot stage Qt source archive: {error}") from error
    finally:
        if source_fd is not None:
            os.close(source_fd)
        if temporary_path is not None:
            temporary_path.unlink(missing_ok=True)


def _application_source_archive(source_root: Path, commit: str, version: str) -> bytes:
    archive = _git(source_root, "archive", "--format=tar",
                   f"--prefix=HandwritingStudio-{version}/", commit)
    output = io.BytesIO()
    with gzip.GzipFile(fileobj=output, mode="wb", filename="", mtime=0, compresslevel=9) as compressed:
        compressed.write(archive)
    return output.getvalue()


def prepare_release_sources(source_root: Path, commit: str, version: str,
                            qt_source_archive: Path, output_root: Path) -> tuple[Path, Path]:
    source_root = Path(source_root).resolve()
    qt_source_archive = Path(qt_source_archive)
    if qt_source_archive.is_symlink():
        raise ReleaseSourceError("Qt source archive must be a regular, non-symlink file")
    if not qt_source_archive.is_file():
        raise ReleaseSourceError("Qt source archive must be a regular, non-symlink file")
    qt_source_archive = qt_source_archive.resolve()
    output_root = Path(output_root).resolve()
    if not re.fullmatch(r"[0-9a-f]{40}", commit):
        raise ReleaseSourceError("application source revision must be a full 40-character commit SHA")
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version):
        raise ReleaseSourceError("application version must use MAJOR.MINOR.PATCH")
    if not qt_source_archive.is_file() or qt_source_archive.is_symlink():
        raise ReleaseSourceError("Qt source archive must be a regular, non-symlink file")
    if qt_source_archive.name != QT_SOURCE_NAME:
        raise ReleaseSourceError(f"Qt source archive must be named {QT_SOURCE_NAME}")
    if _sha256(qt_source_archive) != QT_SOURCE_SHA256:
        raise ReleaseSourceError("Qt source archive SHA-256 mismatch")

    head = _git(source_root, "rev-parse", "HEAD").decode("ascii").strip()
    if head != commit:
        raise ReleaseSourceError("source tree HEAD changed after package configuration")
    status = _git(source_root, "status", "--porcelain=v1", "--untracked-files=all")
    if status:
        raise ReleaseSourceError("source tree is not clean; commit all release inputs before packaging")
    relinking_source = source_root / "docs" / "RELINKING.md"
    if not relinking_source.is_file() or relinking_source.is_symlink():
        raise ReleaseSourceError("docs/RELINKING.md must be present in the packaged source revision")
    licenses = _qt_license_files(qt_source_archive)
    app_archive = _application_source_archive(source_root, commit, version)

    source_directory = output_root / "Source"
    app_source_path = source_directory / f"HandwritingStudio-{version}-source.tar.gz"
    qt_source_path = source_directory / QT_SOURCE_NAME
    _write_bytes(app_source_path, app_archive)
    source_directory.mkdir(parents=True, exist_ok=True)
    _copy_verified_qt_archive(qt_source_archive, qt_source_path)

    license_directory = output_root / "licenses" / "Qt" / "LICENSES"
    app_license_directory = (
        output_root / "handwriting-studio.app" / "Contents" / "Resources" / "licenses" / "Qt" / "LICENSES"
    )
    for name, contents in licenses:
        _write_bytes(license_directory / name, contents)
        _write_bytes(app_license_directory / name, contents)

    app_hash = _sha256(app_source_path)
    qt_hash = _sha256(qt_source_path)
    sums = f"{app_hash}  {app_source_path.name}\n{qt_hash}  {qt_source_path.name}\n"
    _write_bytes(source_directory / "SHA256SUMS", sums.encode("ascii"))
    source_note = (
        "# Corresponding source materials\n\n"
        f"- Handwriting Studio version: `{version}`\n"
        f"- Handwriting Studio source revision: `{commit}`\n"
        f"- Handwriting Studio source archive: `{app_source_path.name}`\n"
        f"- Qt version: `{QT_VERSION}`\n"
        f"- Qt source archive: `{qt_source_path.name}`\n"
        f"- Qt source SHA-256: `{qt_hash}` (official Qt release archive SHA-256: `{QT_SOURCE_SHA256}`)\n"
        "- Qt license texts: `../licenses/Qt/LICENSES/`\n"
        "- Build and relink instructions: `RELINKING.md`\n"
        "\nThe application and Qt source archives are included with this package.\n"
    )
    _write_bytes(source_directory / "SOURCE-MATERIALS.md", source_note.encode("utf-8"))
    try:
        shutil.copyfile(relinking_source, source_directory / "RELINKING.md")
        shutil.copyfile(relinking_source,
                        output_root / "handwriting-studio.app" / "Contents" / "Resources" / "RELINKING.md")
    except OSError as error:
        raise ReleaseSourceError(f"cannot stage relinking instructions: {error}") from error
    return app_source_path, qt_source_path


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-root", required=True, type=Path)
    parser.add_argument("--commit", required=True)
    parser.add_argument("--version", required=True)
    parser.add_argument("--qt-source-archive", required=True, type=Path)
    parser.add_argument("--output-root", required=True, type=Path)
    arguments = parser.parse_args(argv)
    try:
        app_archive, qt_archive = prepare_release_sources(
            arguments.source_root, arguments.commit, arguments.version,
            arguments.qt_source_archive, arguments.output_root)
    except ReleaseSourceError as error:
        print(f"release source error: {error}", file=sys.stderr)
        return 2
    print(f"staged application source: {app_archive}")
    print(f"staged Qt source: {qt_archive}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
