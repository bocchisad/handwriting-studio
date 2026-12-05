import json
import sys
import tempfile
import unittest
from datetime import datetime, timezone
from pathlib import Path

REPOSITORY_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPOSITORY_ROOT / "tools"))

import generate_release_metadata as metadata


class ReleaseMetadataTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.root = Path(self.temporary.name) / "arm64-osx"
        self.share = self.root / "share"
        self.share.mkdir(parents=True)
        self.status = self.root.parent / "vcpkg" / "status"
        self.status.parent.mkdir(parents=True)
        self.created = datetime(2026, 12, 4, 12, 0, tzinfo=timezone.utc)

    def tearDown(self):
        self.temporary.cleanup()

    def write_package(self, directory_name, name, version, license_concluded,
                      license_declared="NOASSERTION", copyright_text="NOASSERTION"):
        package_directory = self.share / directory_name
        package_directory.mkdir(parents=True)
        (package_directory / "copyright").write_text(
            f"Synthetic copyright fixture for {name}.\n", encoding="utf-8")
        fragment = {
            "spdxVersion": "SPDX-2.3",
            "packages": [
                {
                    "SPDXID": "SPDXRef-port",
                    "name": name,
                    "versionInfo": version,
                    "downloadLocation": "NOASSERTION",
                    "licenseConcluded": license_concluded,
                    "licenseDeclared": license_declared,
                    "copyrightText": copyright_text,
                    "externalRefs": [],
                },
                {
                    "SPDXID": "SPDXRef-binary",
                    "name": name + ":arm64-osx",
                    "versionInfo": "fixture-abi",
                },
            ],
        }
        (package_directory / "vcpkg.spdx.json").write_text(
            json.dumps(fragment), encoding="utf-8")

    def write_status(self, *records):
        paragraphs = []
        for name, version, architecture in records:
            paragraphs.append(
                f"Package: {name}\nVersion: {version}\nArchitecture: {architecture}\n"
                "Status: install ok installed\n")
        self.status.write_text("\n".join(paragraphs), encoding="utf-8")

    def test_collects_port_version_and_spdx_license_without_inference(self):
        self.write_package("alpha", "alpha", "1.2.3", "MIT")
        self.write_status(("alpha", "1.2.3", "arm64-osx"))

        packages = metadata.collect_installed_packages(self.root)

        self.assertEqual(len(packages), 1)
        package = packages[0]
        self.assertEqual(package.name, "alpha")
        self.assertEqual(package.version, "1.2.3")
        self.assertEqual(package.license_concluded, "MIT")
        self.assertEqual(package.license_declared, "NOASSERTION")
        self.assertEqual(package.source_path, "share/alpha/vcpkg.spdx.json")

    def test_unknown_license_remains_noassertion_in_spdx_and_notices(self):
        self.write_package("unknown", "unknown", "4.5", "NOASSERTION")
        self.write_status(("unknown", "4.5", "arm64-osx"))
        packages = metadata.collect_installed_packages(self.root)

        document = metadata.build_spdx_document(packages, "0.1.0", "6.12.0", self.created)
        package_record = next(item for item in document["packages"] if item["name"] == "unknown")
        notices = metadata.render_notices(packages, "0.1.0", "6.12.0", self.created)

        self.assertEqual(package_record["licenseConcluded"], "NOASSERTION")
        self.assertEqual(package_record["licenseDeclared"], "NOASSERTION")
        self.assertIn("License: `NOASSERTION`", notices)

    def test_duplicate_package_names_fail_closed(self):
        self.write_package("alpha", "alpha", "1.0", "MIT")
        self.write_status(("alpha", "1.0", "arm64-osx"), ("alpha", "1.0", "arm64-osx"))

        with self.assertRaisesRegex(metadata.MetadataError, "duplicate installed package name"):
            metadata.collect_installed_packages(self.root)

    def test_missing_installed_package_spdx_metadata_is_fatal(self):
        self.write_status(("present", "1.0", "arm64-osx"),
                          ("missing", "2.0", "arm64-osx"))
        self.write_package("present", "present", "1.0", "MIT")

        with self.assertRaisesRegex(metadata.MetadataError,
                                    "missing SPDX metadata for installed package 'missing'"):
            metadata.collect_installed_packages(self.root)

    def test_status_and_spdx_versions_must_match(self):
        self.write_package("alpha", "alpha", "1.2.3", "MIT")
        self.write_status(("alpha", "1.2.4", "arm64-osx"))

        with self.assertRaisesRegex(metadata.MetadataError, "version mismatch"):
            metadata.collect_installed_packages(self.root)

    def test_output_is_stable_and_contains_valid_spdx_relationships(self):
        self.write_package("zlib", "zlib", "1.4", "Zlib")
        self.write_package("libzip", "libzip", "1.11.4", "BSD-3-Clause")
        self.write_status(("zlib", "1.4", "arm64-osx"),
                          ("libzip", "1.11.4", "arm64-osx"))
        packages = metadata.collect_installed_packages(self.root)

        first = metadata.build_spdx_document(packages, "0.1.0", "6.12.0", self.created)
        second = metadata.build_spdx_document(list(reversed(packages)), "0.1.0", "6.12.0", self.created)
        encoded_first = json.dumps(first, ensure_ascii=False, sort_keys=True, separators=(",", ":"))
        encoded_second = json.dumps(second, ensure_ascii=False, sort_keys=True, separators=(",", ":"))
        metadata.validate_spdx_document(first)
        notices_first = metadata.render_notices(packages, "0.1.0", "6.12.0", self.created)
        notices_second = metadata.render_notices(list(reversed(packages)), "0.1.0", "6.12.0", self.created)

        self.assertEqual(encoded_first, encoded_second)
        self.assertEqual(notices_first, notices_second)
        self.assertEqual(first["spdxVersion"], "SPDX-2.3")
        self.assertEqual(first["creationInfo"]["created"], "2026-12-04T12:00:00Z")
        self.assertEqual(len(first["packages"]), 4)
        ids = {first["SPDXID"]} | {item["SPDXID"] for item in first["packages"]}
        self.assertIn("SPDXRef-DOCUMENT", ids)
        self.assertTrue(all(relation["relatedSpdxElement"] in ids
                            for relation in first["relationships"]))
        app = next(item for item in first["packages"] if item["name"] == "Handwriting Studio")
        qt = next(item for item in first["packages"] if item["name"] == "Qt")
        self.assertEqual(app["licenseConcluded"], "GPL-3.0-or-later")
        self.assertEqual(app["licenseDeclared"], "GPL-3.0-or-later")
        self.assertEqual(app["copyrightText"], "Copyright (C) 2026 bocchisad")
        self.assertIn("License: `GPL-3.0-or-later`", notices_first)
        self.assertIn("Copyright (C) 2026 bocchisad", notices_first)
        self.assertEqual(qt["versionInfo"], "6.12.0")
        self.assertEqual(qt["licenseConcluded"], "NOASSERTION")
        self.assertEqual(qt["licenseDeclared"], "NOASSERTION")

    def test_generate_copies_upstream_copyright_files(self):
        self.write_package("alpha", "alpha", "1.2.3", "MIT")
        self.write_status(("alpha", "1.2.3", "arm64-osx"))
        output = Path(self.temporary.name) / "output"

        sbom_path, notices_path = metadata.generate(
            self.root, "6.12.0", output, "0.1.0", self.created)

        self.assertTrue(sbom_path.is_file())
        self.assertTrue(notices_path.is_file())
        package_id = metadata._spdx_id("vcpkg", "alpha", "1.2.3")
        copied = output / "licenses" / package_id / "copyright"
        self.assertEqual(copied.read_text(encoding="utf-8"),
                         "Synthetic copyright fixture for alpha.\n")


if __name__ == "__main__":
    unittest.main()
