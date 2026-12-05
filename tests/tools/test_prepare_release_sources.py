import hashlib
import io
import subprocess
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

REPOSITORY_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPOSITORY_ROOT / "tools"))

import prepare_release_sources as release_sources


class ReleaseSourcePreparationTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.root = Path(self.temporary.name)
        self.repository = self.root / "repository"
        self.repository.mkdir()
        self.qt_archive = self.root / "qtbase-everywhere-src-6.12.0.tar.xz"
        self.output_root = self.root / "stage"
        self.write_git_repository()
        self.write_qt_archive()

    def tearDown(self):
        self.temporary.cleanup()

    def run_git(self, *arguments):
        return subprocess.run(
            ["git", "-C", str(self.repository), *arguments],
            check=True, capture_output=True, text=True)

    def write_git_repository(self):
        (self.repository / "CMakeLists.txt").write_text(
            "project(HandwritingStudio VERSION 0.1.0 LANGUAGES CXX)\n", encoding="utf-8")
        (self.repository / "src").mkdir()
        (self.repository / "src" / "main.cpp").write_text(
            "int main() { return 0; }\n", encoding="utf-8")
        (self.repository / "docs").mkdir()
        (self.repository / "docs" / "RELINKING.md").write_text(
            "Fixture relinking instructions.\n", encoding="utf-8")
        self.run_git("init", "--quiet")
        self.run_git("config", "user.name", "Release test")
        self.run_git("config", "user.email", "release-test@example.invalid")
        self.run_git("add", "CMakeLists.txt", "src/main.cpp", "docs/RELINKING.md")
        self.run_git("commit", "--quiet", "-m", "fixture")
        self.commit = self.run_git("rev-parse", "HEAD").stdout.strip()

    def write_qt_archive(self):
        contents = {
            "qtbase-everywhere-src-6.12.0/LICENSES/LGPL-3.0-only.txt":
                b"Qt LGPL 3 license test fixture\n",
            "qtbase-everywhere-src-6.12.0/src/corelib/global/qglobal.h":
                b"Qt source test fixture\n",
        }
        with tarfile.open(self.qt_archive, "w:xz") as archive:
            for name, data in contents.items():
                info = tarfile.TarInfo(name)
                info.size = len(data)
                archive.addfile(info, io.BytesIO(data))

    def test_stages_exact_app_and_qt_sources_license_and_checksums(self):
        archive_hash = hashlib.sha256(self.qt_archive.read_bytes()).hexdigest()
        with patch.object(release_sources, "QT_SOURCE_SHA256", archive_hash):
            release_sources.prepare_release_sources(
                self.repository, self.commit, "0.1.0", self.qt_archive, self.output_root)

        source_archive = self.output_root / "Source" / "HandwritingStudio-0.1.0-source.tar.gz"
        with tarfile.open(source_archive, "r:gz") as archive:
            names = archive.getnames()
        self.assertIn("HandwritingStudio-0.1.0/CMakeLists.txt", names)
        self.assertIn("HandwritingStudio-0.1.0/src/main.cpp", names)
        staged_qt = self.output_root / "Source" / self.qt_archive.name
        self.assertEqual(staged_qt.read_bytes(), self.qt_archive.read_bytes())
        copied_license = self.output_root / "licenses" / "Qt" / "LICENSES" / "LGPL-3.0-only.txt"
        self.assertEqual(copied_license.read_bytes(), b"Qt LGPL 3 license test fixture\n")
        app_license = self.output_root / "handwriting-studio.app" / "Contents" / "Resources" / "licenses" / "Qt" / "LICENSES" / "LGPL-3.0-only.txt"
        self.assertEqual(app_license.read_bytes(), b"Qt LGPL 3 license test fixture\n")
        self.assertTrue((self.output_root / "handwriting-studio.app" / "Contents" / "Resources" / "RELINKING.md").is_file())
        checksums = (self.output_root / "Source" / "SHA256SUMS").read_text(encoding="utf-8")
        self.assertIn(archive_hash, checksums)
        self.assertIn(self.commit, (self.output_root / "Source" / "SOURCE-MATERIALS.md").read_text(
            encoding="utf-8"))

    def test_rejects_modified_source_tree(self):
        (self.repository / "src" / "main.cpp").write_text("modified\n", encoding="utf-8")
        archive_hash = hashlib.sha256(self.qt_archive.read_bytes()).hexdigest()

        with patch.object(release_sources, "QT_SOURCE_SHA256", archive_hash):
            with self.assertRaisesRegex(release_sources.ReleaseSourceError,
                                        "source tree is not clean"):
                release_sources.prepare_release_sources(
                    self.repository, self.commit, "0.1.0", self.qt_archive, self.output_root)

    def test_rejects_qt_archive_with_unexpected_hash(self):
        with self.assertRaisesRegex(release_sources.ReleaseSourceError, "SHA-256 mismatch"):
            release_sources.prepare_release_sources(
                self.repository, self.commit, "0.1.0", self.qt_archive, self.output_root)

    @unittest.skipIf(sys.platform == "win32", "symlink creation is not guaranteed on Windows runners")
    def test_rejects_symlink_to_qt_source_archive(self):
        linked_archive = self.root / "linked" / self.qt_archive.name
        linked_archive.parent.mkdir()
        linked_archive.symlink_to(self.qt_archive)

        with self.assertRaisesRegex(release_sources.ReleaseSourceError, "regular, non-symlink"):
            release_sources.prepare_release_sources(
                self.repository, self.commit, "0.1.0", linked_archive, self.output_root)

    def test_rechecks_qt_source_hash_after_copy(self):
        archive_hash = hashlib.sha256(self.qt_archive.read_bytes()).hexdigest()
        build_app_archive = release_sources._application_source_archive

        def mutate_source_after_license_read(source_root, commit, version):
            app_archive = build_app_archive(source_root, commit, version)
            self.qt_archive.write_bytes(b"changed after initial source verification")
            return app_archive

        with patch.object(release_sources, "QT_SOURCE_SHA256", archive_hash):
            with patch.object(release_sources, "_application_source_archive",
                              side_effect=mutate_source_after_license_read):
                with self.assertRaisesRegex(release_sources.ReleaseSourceError,
                                            "staged Qt source archive SHA-256 mismatch"):
                    release_sources.prepare_release_sources(
                        self.repository, self.commit, "0.1.0", self.qt_archive, self.output_root)


if __name__ == "__main__":
    unittest.main()
