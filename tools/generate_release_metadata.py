#!/usr/bin/env python3
"""Generate a deterministic package-level SPDX inventory from a local vcpkg tree."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import sys
import tempfile
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path
from typing import Any


SPDX_VERSION = "SPDX-2.3"
TOOL_VERSION = "1.0"
NOASSERTION = "NOASSERTION"
APPLICATION_LICENSE = "GPL-3.0-or-later"
APPLICATION_COPYRIGHT = "Copyright (C) 2026 bocchisad"
QT_DISTRIBUTION_LICENSE = "LGPL-3.0-only"
QT_DECLARED_LICENSE = (
    "LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only"
)
QT_RUNTIME_COMPONENTS = (
    "Core", "Gui", "Widgets", "DBus", "QCocoaIntegrationPlugin",
    "QOffscreenIntegrationPlugin", "QMacStylePlugin", "QGifPlugin",
    "QICOPlugin", "QJpegPlugin",
)


class MetadataError(Exception):
    """Raised when the installed tree cannot support a complete inventory."""


@dataclass(frozen=True, slots=True)
class Package:
    name: str
    version: str
    license_concluded: str
    license_declared: str
    copyright_text: str
    source_path: str
    download_location: str = NOASSERTION
    homepage: str | None = None
    description: str | None = None
    external_refs: tuple[dict[str, str], ...] = ()


def _control_paragraphs(path: Path) -> list[dict[str, str]]:
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except OSError as error:
        raise MetadataError(f"cannot read vcpkg installed package status: {error}") from error
    except UnicodeError as error:
        raise MetadataError(f"vcpkg package status is not UTF-8: {path}") from error

    paragraphs: list[dict[str, str]] = []
    current: dict[str, str] = {}
    previous_field: str | None = None
    for line_number, line in enumerate(lines, 1):
        if not line:
            if current:
                paragraphs.append(current)
                current = {}
            previous_field = None
            continue
        if line[0].isspace():
            if previous_field is not None:
                current[previous_field] += " " + line.strip()
            continue
        if ":" not in line:
            raise MetadataError(f"invalid vcpkg status line {line_number}: expected field")
        field_name, field_value = line.split(":", 1)
        if field_name in current:
            raise MetadataError(f"duplicate vcpkg status field {field_name!r} on line {line_number}")
        current[field_name] = field_value.strip()
        previous_field = field_name
    if current:
        paragraphs.append(current)
    return paragraphs


def _installed_records(installed_root: Path) -> list[tuple[str, str]]:
    if not installed_root.is_dir():
        raise MetadataError(f"installed root does not exist or is not a directory: {installed_root}")
    status_path = installed_root.parent / "vcpkg" / "status"
    if not status_path.is_file():
        raise MetadataError(f"missing vcpkg installed status file: {status_path}")
    triplet = installed_root.name
    records: list[tuple[str, str]] = []
    seen_names: set[str] = set()
    for paragraph in _control_paragraphs(status_path):
        if paragraph.get("Status") != "install ok installed" or paragraph.get("Architecture") != triplet:
            continue
        name = paragraph.get("Package", "")
        version = paragraph.get("Version", "")
        if not name or not version:
            raise MetadataError("installed vcpkg status record is missing Package or Version")
        canonical_name = name.casefold()
        if canonical_name in seen_names:
            raise MetadataError(f"duplicate installed package name in vcpkg status: {name!r}")
        seen_names.add(canonical_name)
        records.append((name, version))
    if not records:
        raise MetadataError(f"no installed vcpkg packages found for triplet {triplet!r}")
    return sorted(records, key=lambda item: (item[0].casefold(), item[1]))


def _required_string(record: dict[str, Any], field: str, source_path: Path) -> str:
    value = record.get(field)
    if not isinstance(value, str) or not value.strip():
        raise MetadataError(f"{source_path}: SPDX port record has no valid {field}")
    return value


def _optional_string(record: dict[str, Any], field: str, source_path: Path) -> str | None:
    value = record.get(field)
    if value is None or value == NOASSERTION:
        return None
    if not isinstance(value, str):
        raise MetadataError(f"{source_path}: SPDX port record has invalid {field}")
    return value


def collect_installed_packages(installed_root: Path) -> list[Package]:
    installed_root = Path(installed_root)
    records = _installed_records(installed_root)
    packages: list[Package] = []
    seen_names: set[str] = set()
    for status_name, status_version in records:
        relative_source = Path("share") / status_name / "vcpkg.spdx.json"
        source_path = installed_root / relative_source
        if not source_path.is_file() or source_path.is_symlink():
            raise MetadataError(
                f"missing SPDX metadata for installed package '{status_name}': {relative_source.as_posix()}")
        try:
            fragment = json.loads(source_path.read_text(encoding="utf-8"))
        except (OSError, UnicodeError, json.JSONDecodeError) as error:
            raise MetadataError(f"cannot parse vcpkg SPDX metadata {relative_source.as_posix()}: {error}") from error
        if not isinstance(fragment, dict) or fragment.get("spdxVersion") != SPDX_VERSION:
            raise MetadataError(f"{relative_source.as_posix()}: expected an SPDX 2.3 document")
        fragment_packages = fragment.get("packages")
        if not isinstance(fragment_packages, list):
            raise MetadataError(f"{relative_source.as_posix()}: SPDX packages must be an array")
        port_records = [item for item in fragment_packages
                        if isinstance(item, dict) and item.get("SPDXID") == "SPDXRef-port"]
        if len(port_records) != 1:
            raise MetadataError(f"{relative_source.as_posix()}: expected exactly one SPDXRef-port record")
        port = port_records[0]
        name = _required_string(port, "name", source_path)
        version = _required_string(port, "versionInfo", source_path)
        if name.casefold() != status_name.casefold():
            raise MetadataError(
                f"{relative_source.as_posix()}: package name mismatch ({name!r} != {status_name!r})")
        if version != status_version:
            raise MetadataError(
                f"{relative_source.as_posix()}: version mismatch ({version!r} != {status_version!r})")
        canonical_name = name.casefold()
        if canonical_name in seen_names:
            raise MetadataError(f"duplicate package name in vcpkg SPDX metadata: {name!r}")
        seen_names.add(canonical_name)

        external_refs_raw = port.get("externalRefs", [])
        if not isinstance(external_refs_raw, list):
            raise MetadataError(f"{relative_source.as_posix()}: externalRefs must be an array")
        external_refs: list[dict[str, str]] = []
        for external_ref in external_refs_raw:
            if not isinstance(external_ref, dict):
                raise MetadataError(f"{relative_source.as_posix()}: externalRefs entries must be objects")
            if all(isinstance(external_ref.get(key), str)
                   for key in ("referenceCategory", "referenceType", "referenceLocator")):
                external_refs.append({
                    "referenceCategory": external_ref["referenceCategory"],
                    "referenceType": external_ref["referenceType"],
                    "referenceLocator": external_ref["referenceLocator"],
                })

        license_concluded = port.get("licenseConcluded", NOASSERTION)
        license_declared = port.get("licenseDeclared", NOASSERTION)
        copyright_text = port.get("copyrightText", NOASSERTION)
        download_location = port.get("downloadLocation", NOASSERTION)
        for field_name, value in (("licenseConcluded", license_concluded),
                                  ("licenseDeclared", license_declared),
                                  ("copyrightText", copyright_text),
                                  ("downloadLocation", download_location)):
            if not isinstance(value, str) or not value:
                raise MetadataError(f"{relative_source.as_posix()}: invalid {field_name}")

        packages.append(Package(
            name=name,
            version=version,
            license_concluded=license_concluded,
            license_declared=license_declared,
            copyright_text=copyright_text,
            source_path=relative_source.as_posix(),
            download_location=download_location,
            homepage=_optional_string(port, "homepage", source_path),
            description=_optional_string(port, "description", source_path),
            external_refs=tuple(external_refs),
        ))
    return packages


def _spdx_id(kind: str, name: str, version: str) -> str:
    slug = re.sub(r"[^A-Za-z0-9.-]+", "-", name).strip("-.")[:48] or "package"
    digest = hashlib.sha256(f"{kind}\0{name.casefold()}\0{version}".encode("utf-8")).hexdigest()[:12]
    return f"SPDXRef-{slug}-{digest}"


def _package_record(package: Package) -> dict[str, Any]:
    record: dict[str, Any] = {
        "name": package.name,
        "SPDXID": _spdx_id("vcpkg", package.name, package.version),
        "versionInfo": package.version,
        "downloadLocation": package.download_location,
        "filesAnalyzed": False,
        "licenseConcluded": package.license_concluded,
        "licenseDeclared": package.license_declared,
        "copyrightText": package.copyright_text,
        "comment": f"Installed vcpkg SPDX metadata source: {package.source_path}",
    }
    if package.homepage is not None:
        record["homepage"] = package.homepage
    if package.description is not None:
        record["summary"] = package.description
    if package.external_refs:
        record["externalRefs"] = [dict(reference) for reference in package.external_refs]
    return record


def validate_qt_sbom(qt_sbom_path: Path, qt_version: str) -> dict[str, Any]:
    qt_sbom_path = Path(qt_sbom_path)
    if not qt_sbom_path.is_file() or qt_sbom_path.is_symlink():
        raise MetadataError(f"Qt SDK SBOM does not exist as a regular file: {qt_sbom_path}")
    try:
        document = json.loads(qt_sbom_path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as error:
        raise MetadataError(f"cannot parse Qt SDK SBOM {qt_sbom_path}: {error}") from error
    if not isinstance(document, dict) or document.get("spdxVersion") != SPDX_VERSION:
        raise MetadataError("Qt SDK SBOM must be an SPDX 2.3 document")
    if document.get("name") != f"qtbase-{qt_version}":
        raise MetadataError(f"Qt SBOM version mismatch: expected qtbase-{qt_version}")
    packages = document.get("packages")
    if not isinstance(packages, list):
        raise MetadataError("Qt SDK SBOM packages must be an array")
    records = {item.get("name"): item for item in packages if isinstance(item, dict)}
    for component_name in QT_RUNTIME_COMPONENTS:
        component = records.get(component_name)
        if component is None:
            raise MetadataError(f"missing Qt runtime SBOM component {component_name!r}")
        if component.get("versionInfo") != qt_version:
            raise MetadataError(f"Qt SBOM component {component_name!r} has the wrong version")
        expression = component.get("licenseConcluded")
        if not isinstance(expression, str) or "LGPL-3.0-only" not in expression:
            raise MetadataError(
                f"Qt SBOM component {component_name!r} does not document the LGPL-3.0-only route")
    return document


def _qt_package(version: str, source_materials_included: bool) -> dict[str, Any]:
    if source_materials_included:
        package_comment = (
            "Selected LGPL-3.0-only route for dynamically linked QtCore, QtGui, QtWidgets, "
            "QtDBus and bundled Qt plugins. The matching Qt SDK SBOM and source license texts "
            f"are included under licenses/Qt; corresponding Qt source is in Source/qtbase-everywhere-src-{version}.tar.xz."
        )
    else:
        package_comment = (
            "Selected LGPL-3.0-only route for dynamically linked QtCore, QtGui, QtWidgets, "
            "QtDBus and bundled Qt plugins. The matching Qt SDK SBOM is included under "
            "licenses/Qt and the selected LGPL text is included in the app bundle, but corresponding Qt source "
            "and the complete third-party license-text set are not staged; "
            "this package is for local validation only."
        )
    return {
        "name": "Qt",
        "SPDXID": _spdx_id("library", "Qt", version),
        "versionInfo": version,
        "downloadLocation": NOASSERTION,
        "filesAnalyzed": False,
        "licenseConcluded": QT_DISTRIBUTION_LICENSE,
        "licenseDeclared": QT_DECLARED_LICENSE,
        "copyrightText": "The Qt Company Ltd. and other contributors",
        "primaryPackagePurpose": "LIBRARY",
        "comment": package_comment,
    }


def _application_package(version: str) -> dict[str, Any]:
    return {
        "name": "Handwriting Studio",
        "SPDXID": _spdx_id("application", "Handwriting Studio", version),
        "versionInfo": version,
        "downloadLocation": NOASSERTION,
        "filesAnalyzed": False,
        "licenseConcluded": APPLICATION_LICENSE,
        "licenseDeclared": APPLICATION_LICENSE,
        "copyrightText": APPLICATION_COPYRIGHT,
        "primaryPackagePurpose": "APPLICATION",
        "comment": "Application license and copyright are recorded in the root LICENSE file.",
    }


def _created_string(created: datetime | None) -> str:
    if created is None:
        source_date_epoch = os.environ.get("SOURCE_DATE_EPOCH")
        if source_date_epoch is not None:
            if not source_date_epoch.isdecimal():
                raise MetadataError("SOURCE_DATE_EPOCH must be a nonnegative integer")
            try:
                created = datetime.fromtimestamp(int(source_date_epoch), tz=timezone.utc)
            except (OverflowError, OSError, ValueError) as error:
                raise MetadataError("SOURCE_DATE_EPOCH is outside the supported timestamp range") from error
        else:
            created = datetime.now(timezone.utc)
    if created.tzinfo is None:
        raise MetadataError("SPDX creation time must include a timezone")
    return created.astimezone(timezone.utc).replace(microsecond=0).strftime("%Y-%m-%dT%H:%M:%SZ")


def build_spdx_document(packages: list[Package], app_version: str, qt_version: str,
                        created: datetime | None = None,
                        source_materials_included: bool = False) -> dict[str, Any]:
    if not app_version or not qt_version:
        raise MetadataError("application and Qt versions must be nonempty")
    created_text = _created_string(created)
    package_records = [
        _application_package(app_version),
        _qt_package(qt_version, source_materials_included),
        *(_package_record(package) for package in sorted(
            packages, key=lambda item: (item.name.casefold(), item.version)))
    ]
    ids = [record["SPDXID"] for record in package_records]
    if len(ids) != len(set(ids)):
        raise MetadataError("duplicate SPDX package identifiers")
    described_ids = sorted(ids, key=str.casefold)
    relationships = [
        {
            "spdxElementId": "SPDXRef-DOCUMENT",
            "relationshipType": "DESCRIBES",
            "relatedSpdxElement": package_id,
        }
        for package_id in described_ids
    ]
    namespace_input = {
        "created": created_text,
        "packages": package_records,
        "relationships": relationships,
        "spdxVersion": SPDX_VERSION,
    }
    canonical_input = json.dumps(namespace_input, ensure_ascii=False,
                                 sort_keys=True, separators=(",", ":"))
    digest = hashlib.sha256(canonical_input.encode("utf-8")).hexdigest()
    document = {
        "$schema": "https://raw.githubusercontent.com/spdx/spdx-spec/v2.3/schemas/spdx-schema.json",
        "spdxVersion": SPDX_VERSION,
        "dataLicense": "CC0-1.0",
        "SPDXID": "SPDXRef-DOCUMENT",
        "name": f"Handwriting Studio {app_version} local macOS dependency inventory",
        "documentNamespace": f"https://spdx.org/spdxdocs/handwriting-studio-{app_version}-{digest}",
        "creationInfo": {
            "creators": [f"Tool: HandwritingStudio-release-metadata-{TOOL_VERSION}"],
            "created": created_text,
        },
        "packages": package_records,
        "relationships": relationships,
    }
    validate_spdx_document(document)
    return document


def validate_spdx_document(document: dict[str, Any]) -> None:
    required_document_fields = (
        "$schema", "spdxVersion", "dataLicense", "SPDXID", "name",
        "documentNamespace", "creationInfo", "packages", "relationships",
    )
    if any(field not in document for field in required_document_fields):
        raise MetadataError("generated SPDX document is missing a required SPDX 2.3 field")
    if document["spdxVersion"] != SPDX_VERSION or document["SPDXID"] != "SPDXRef-DOCUMENT":
        raise MetadataError("generated SPDX document has an unsupported version or document ID")
    creation = document["creationInfo"]
    if not isinstance(creation, dict) or not creation.get("creators") or not creation.get("created"):
        raise MetadataError("generated SPDX creationInfo is missing creators or created time")
    try:
        datetime.strptime(creation["created"], "%Y-%m-%dT%H:%M:%SZ")
    except (TypeError, ValueError) as error:
        raise MetadataError("generated SPDX created time must use UTC RFC 3339 seconds") from error
    packages = document["packages"]
    if not isinstance(packages, list) or not packages:
        raise MetadataError("generated SPDX packages must be a nonempty array")
    valid_ids = {document["SPDXID"]}
    required_package_fields = (
        "name", "SPDXID", "versionInfo", "downloadLocation", "filesAnalyzed",
        "licenseConcluded", "licenseDeclared", "copyrightText",
    )
    for package in packages:
        if not isinstance(package, dict) or any(field not in package for field in required_package_fields):
            raise MetadataError("generated SPDX package is missing a required package field")
        if package["SPDXID"] in valid_ids:
            raise MetadataError(f"duplicate SPDX identifier: {package['SPDXID']}")
        valid_ids.add(package["SPDXID"])
        if package["filesAnalyzed"] is not False:
            raise MetadataError("generated package entries must set filesAnalyzed to false")
        for field in ("name", "SPDXID", "versionInfo", "downloadLocation", "licenseConcluded",
                      "licenseDeclared", "copyrightText"):
            if not isinstance(package[field], str) or not package[field]:
                raise MetadataError(f"generated SPDX package field {field} must be a nonempty string")
    relationships = document["relationships"]
    if not isinstance(relationships, list) or not relationships:
        raise MetadataError("generated SPDX relationships must be a nonempty array")
    for relationship in relationships:
        if not isinstance(relationship, dict) or relationship.get("spdxElementId") not in valid_ids or \
                relationship.get("relatedSpdxElement") not in valid_ids:
            raise MetadataError("generated SPDX relationship references an unknown element")


def render_notices(packages: list[Package], app_version: str, qt_version: str,
                   created: datetime | None = None,
                   source_materials_included: bool = False) -> str:
    created_text = _created_string(created)
    ordered_packages = sorted(packages, key=lambda item: (item.name.casefold(), item.version))
    lines = [
        "# Third-party notices",
        "",
        f"Generated (UTC): `{created_text}`",
        "",
        "## Project components",
        "",
        f"- **Handwriting Studio {app_version}** — License: `{APPLICATION_LICENSE}`; "
        f"Copyright: `{APPLICATION_COPYRIGHT}`; see the root `LICENSE` file.",
        f"- **Qt {qt_version}** — selected license: `{QT_DISTRIBUTION_LICENSE}` for dynamically linked "
        "QtCore, QtGui, QtWidgets, QtDBus, and the bundled Cocoa, offscreen, macOS style, GIF, ICO, "
        "and JPEG plugins. Qt's published module pages offer LGPLv3 or GPLv2 for these modules.",
        "  - Qt's SDK SBOM is included at `licenses/Qt/qtbase-" + qt_version + ".spdx.json`; it lists bundled QtBase components, third-party attributions, and license declarations.",
        ("  - Qt license texts are included at `licenses/Qt/LICENSES/`.\n"
         "  - Qt corresponding source: `Source/qtbase-everywhere-src-" + qt_version + ".tar.xz`.\n"
         "  - Rebuild/relink instructions: `Source/RELINKING.md`.\n"
         "- Application and Qt source materials, plus the complete Qt third-party license-text set, are included with this package."
         if source_materials_included else
         "  - The complete Qt third-party license-text set and corresponding source are not staged in this local validation package.\n"
         "- This package is not for distribution."),
        "",
        "## Installed vcpkg packages",
        "",
        "This inventory includes every installed package recorded for the selected vcpkg triplet. "
        "It is a package-tree inventory, not a linker-derived runtime dependency trace.",
        "",
    ]
    for package in ordered_packages:
        lines.extend([
            f"### {package.name} {package.version}",
            "",
            f"- Concluded license: `{package.license_concluded}`",
            f"- Declared license: `{package.license_declared}`",
            f"- SPDX metadata source: `{package.source_path}`",
            f"- Installed copyright file: `licenses/{_spdx_id('vcpkg', package.name, package.version)}/copyright`",
            "",
        ])
    lines.extend([
        "## Generation and scope",
        "",
        "Package records are copied from the installed port records in each local `share/<port>/vcpkg.spdx.json` file. "
        "Unknown license data remains `NOASSERTION`; this tool does not infer a license from a package name.",
        "The document timestamp uses `SOURCE_DATE_EPOCH` when set; otherwise it records the UTC generation time. "
        "The SPDX namespace and package identifiers are content-derived and stable for the same inputs and timestamp.",
        "",
    ])
    return "\n".join(lines)


def _copy_copyright_files(installed_root: Path, packages: list[Package], output_dir: Path) -> None:
    for package in packages:
        source = installed_root / Path(package.source_path).parent / "copyright"
        if not source.is_file() or source.is_symlink():
            raise MetadataError(f"missing regular installed copyright file for package {package.name!r}")
        destination = output_dir / "licenses" / _spdx_id("vcpkg", package.name, package.version) / "copyright"
        destination.parent.mkdir(parents=True, exist_ok=True)
        try:
            shutil.copyfile(source, destination)
        except OSError as error:
            raise MetadataError(f"cannot copy copyright file for package {package.name!r}: {error}") from error


def _write_text_atomically(path: Path, contents: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary_path: Path | None = None
    try:
        with tempfile.NamedTemporaryFile("w", encoding="utf-8", newline="\n",
                                         dir=path.parent, prefix=f".{path.name}.",
                                         suffix=".tmp", delete=False) as temporary:
            temporary_path = Path(temporary.name)
            temporary.write(contents)
            temporary.flush()
            os.fsync(temporary.fileno())
        os.replace(temporary_path, path)
    except OSError as error:
        if temporary_path is not None:
            temporary_path.unlink(missing_ok=True)
        raise MetadataError(f"cannot write {path.name}: {error}") from error


def _copy_qt_sbom(qt_sbom_path: Path, qt_version: str, output_dir: Path) -> None:
    validate_qt_sbom(qt_sbom_path, qt_version)
    destination = output_dir / "licenses" / "Qt" / f"qtbase-{qt_version}.spdx.json"
    destination.parent.mkdir(parents=True, exist_ok=True)
    try:
        shutil.copyfile(qt_sbom_path, destination)
    except OSError as error:
        raise MetadataError(f"cannot copy Qt SDK SBOM: {error}") from error


def generate(installed_root: Path, qt_version: str, output_dir: Path,
             app_version: str, created: datetime | None = None,
             qt_sbom_path: Path | None = None,
             source_materials_included: bool = False) -> tuple[Path, Path]:
    installed_root = Path(installed_root)
    output_dir = Path(output_dir)
    if qt_sbom_path is None:
        raise MetadataError("the exact Qt SDK SBOM is required")
    packages = collect_installed_packages(installed_root)
    _copy_qt_sbom(qt_sbom_path, qt_version, output_dir)
    document = build_spdx_document(packages, app_version, qt_version, created,
                                   source_materials_included)
    notices = render_notices(packages, app_version, qt_version, created,
                             source_materials_included)
    _copy_copyright_files(installed_root, packages, output_dir)
    sbom_path = output_dir / "sbom.spdx.json"
    notices_path = output_dir / "THIRD_PARTY_NOTICES.md"
    _write_text_atomically(sbom_path, json.dumps(document, ensure_ascii=False, indent=2, sort_keys=True) + "\n")
    _write_text_atomically(notices_path, notices)
    return sbom_path, notices_path


def _project_version(repository_root: Path) -> str:
    try:
        cmake_contents = (repository_root / "CMakeLists.txt").read_text(encoding="utf-8")
    except (OSError, UnicodeError) as error:
        raise MetadataError(f"cannot read application version from CMakeLists.txt: {error}") from error
    match = re.search(r"^project\(HandwritingStudio\s+VERSION\s+([^\s)]+)",
                      cmake_contents, flags=re.MULTILINE)
    if match is None:
        raise MetadataError("cannot determine application version from CMakeLists.txt")
    return match.group(1)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--installed-root", required=True, type=Path,
                        help="vcpkg installed triplet root, for example out/build/macos-package/vcpkg_installed/arm64-osx")
    parser.add_argument("--qt-version", required=True, help="installed Qt SDK version")
    parser.add_argument("--qt-sbom", required=True, type=Path,
                        help="matching SPDX 2.3 SBOM shipped by the Qt SDK")
    parser.add_argument("--source-materials-included", action="store_true",
                        help="the package build stages exact application and Qt source archives")
    parser.add_argument("--output-dir", required=True, type=Path, help="directory for SPDX, notices and copied copyright files")
    arguments = parser.parse_args(argv)
    repository_root = Path(__file__).resolve().parent.parent
    try:
        sbom_path, notices_path = generate(
            arguments.installed_root, arguments.qt_version, arguments.output_dir,
            _project_version(repository_root), qt_sbom_path=arguments.qt_sbom,
            source_materials_included=arguments.source_materials_included)
    except MetadataError as error:
        print(f"release metadata error: {error}", file=sys.stderr)
        return 2
    print(f"wrote {sbom_path}")
    print(f"wrote {notices_path}")
    print(f"copied upstream copyright files to {arguments.output_dir / 'licenses'}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
