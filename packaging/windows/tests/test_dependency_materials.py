"""Regression checks for notice/source delivery failure cases."""
import importlib.util
import hashlib
import json
import xml.etree.ElementTree as ET
from pathlib import Path
import tempfile
import unittest
import zipfile
import argparse
from unittest import mock

SCRIPT = Path(__file__).resolve().parents[1] / "prepare-dependency-materials.py"
spec = importlib.util.spec_from_file_location("dependency_materials", SCRIPT)
materials = importlib.util.module_from_spec(spec)
spec.loader.exec_module(materials)


class DependencyMaterialsTests(unittest.TestCase):
    def test_runtime_only_keeps_application_and_installer_out(self):
        with tempfile.TemporaryDirectory() as temp:
            repo = Path(temp)
            (repo / "build").mkdir()
            (repo / "vcpkg.json").write_bytes((materials.REPO / "vcpkg.json").read_bytes())
            args = argparse.Namespace(runtime_only=True, qt_root=repo, ffmpeg_runtime=repo,
                                      output=repo / "build/materials", cache=repo / "build/cache")
            def stub_fetch(record, cache):
                self.assertFalse(record["name"].startswith("wix-"))
                path = cache / record["name"]
                if path.suffix == ".zip":
                    materials.zip_files(path, {"build.cmake": b"port"})
                return path
            with mock.patch.object(materials, "REPO", repo), \
                    mock.patch.object(materials, "fetch", side_effect=stub_fetch), \
                    mock.patch.object(materials, "qt_materials") as qt, \
                    mock.patch.object(materials, "ffmpeg_materials") as ffmpeg, \
                    mock.patch.object(materials.subprocess, "check_output") as git:
                materials.prepare(args)
                git.assert_not_called()
                self.assertEqual(qt.call_count, 3)
                ffmpeg.assert_called_once()
            files = {p.name for p in args.output.rglob("*") if p.is_file()}
            self.assertIn("vcpkg-build-source.zip", files)
            self.assertNotIn("ATK-Player-source.zip", files)
            self.assertFalse(any("wix" in name.lower() for name in files))
            sums = (args.output / "SHA256SUMS.txt").read_text().splitlines()
            self.assertEqual(len(sums), len(files) - 1)
            for record in sums:
                digest, name = record.split("  ", 1)
                self.assertEqual(digest, materials.sha256(args.output / name))

    def test_embedded_qt_translation_requires_matching_bsd_inventory(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            for name in ("translations", "sbom", "out"):
                (root / name).mkdir()
            catalog = root / "translations/qtbase_ja.qm"
            catalog.write_bytes(b"Japanese catalog fixture")
            entry = {"fileName": "./translations/qtbase_ja.qm",
                     "copyrightText": "Copyright (C) The Qt Company Ltd. and other contributors.",
                     "licenseConcluded": "LicenseRef-Qt-Commercial OR BSD-3-Clause",
                     "checksums": [{"algorithm": "SHA1", "checksumValue": hashlib.sha1(catalog.read_bytes()).hexdigest()}]}
            sbom = root / "sbom/qttranslations-6.12.1.spdx.json"
            sbom.write_text(json.dumps({"files": [entry]}), encoding="utf-8")
            materials.qt_translation_materials(root, root / "out")
            self.assertEqual((root / "out" / sbom.name).read_bytes(), sbom.read_bytes())
            entry["licenseConcluded"] = "LicenseRef-Qt-Commercial"
            sbom.write_text(json.dumps({"files": [entry]}), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "license"):
                materials.qt_translation_materials(root, root / "out")
            catalog.write_bytes(b"different catalog")
            with self.assertRaisesRegex(ValueError, "inventory"):
                materials.qt_translation_materials(root, root / "out")

    def test_installer_snapshot_includes_reviewed_jp_inputs_only(self):
        with tempfile.TemporaryDirectory() as temp:
            repo = Path(temp)
            (repo / "translations").mkdir()
            (repo / "LICENSE").write_bytes(b"tracked")
            (repo / "translations/atk_ja.ts").write_bytes(b"reviewed")
            (repo / "translations/private.ts").write_bytes(b"private")
            with mock.patch.object(materials, "REPO", repo), \
                    mock.patch.object(materials.subprocess, "check_output", return_value=b"LICENSE\0"):
                self.assertEqual(materials.application_sources(),
                                 {"LICENSE": b"tracked", "translations/atk_ja.ts": b"reviewed"})

    def test_jp_edition_credits_and_upgrade_identity(self):
        package = ET.parse(materials.HERE / "Package.wxs").getroot().find("{*}Package")
        self.assertEqual(package.get("Name"), "ATK Player JP")
        self.assertEqual(package.get("Manufacturer"), "stechdrive")
        self.assertNotEqual(package.get("UpgradeCode"), "{6E41AAE8-13C4-4D46-AB5B-7F04E92E9B76}")
        verifier = (materials.HERE / "verify-installer.ps1").read_text(encoding="utf-8")
        self.assertIn(package.get("UpgradeCode"), verifier)
        keys = {e.get("Key") for e in package.iterfind(".//{*}RegistryValue")}
        self.assertNotIn(".atkproj", keys)
        self.assertIn(r".atkproj\OpenWithProgids", keys)
        for path in [materials.REPO / "LICENSE", materials.HERE / "assets/License.rtf",
                     materials.HERE / "THIRD_PARTY_NOTICES.txt"]:
            text = path.read_text(encoding="utf-8")
            self.assertIn("Copyright (c) 2026 David Shepstone", text)
            self.assertIn("Copyright (c) 2026 stechdrive (ATK Player JP modifications)", text)

    def test_regeneration_removes_stale_materials(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            output = root / "build/materials"
            output.mkdir(parents=True)
            (output / "removed-version.zip").write_bytes(b"stale")
            args = argparse.Namespace(output=output, cache=root / "build/downloads")
            def generate(fresh_args):
                self.assertFalse((fresh_args.output / "removed-version.zip").exists())
                (fresh_args.output / "current.txt").write_bytes(b"current")
            with mock.patch.object(materials, "REPO", root), mock.patch.object(materials, "prepare_contents", side_effect=generate):
                materials.prepare(args)
            self.assertEqual([p.name for p in output.iterdir()], ["current.txt"])

    def test_failed_regeneration_preserves_previous_materials(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            output = root / "build/materials"
            output.mkdir(parents=True)
            (output / "previous.txt").write_bytes(b"previous")
            args = argparse.Namespace(output=output, cache=root / "build/downloads")
            with mock.patch.object(materials, "REPO", root), mock.patch.object(materials, "prepare_contents", side_effect=ValueError("failed preparation")):
                with self.assertRaisesRegex(ValueError, "failed preparation"):
                    materials.prepare(args)
            self.assertEqual((output / "previous.txt").read_bytes(), b"previous")

    def test_output_cannot_replace_build_root_or_download_cache(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            with mock.patch.object(materials, "REPO", root):
                for output, cache in [(root / "build", root / "build/downloads"), (root / "build/materials", root / "build/materials/downloads")]:
                    with self.assertRaisesRegex(ValueError, "dedicated directory"):
                        materials.prepare(argparse.Namespace(output=output, cache=cache))

    def test_cached_archive_mismatch_is_rejected_without_download(self):
        with tempfile.TemporaryDirectory() as temp:
            cache = Path(temp)
            (cache / "source.zip").write_bytes(b"corrupted archive")
            record = {"name": "source.zip", "sha256": "0" * 64, "url": "https://invalid.example/unused"}
            with self.assertRaisesRegex(ValueError, "checksum mismatch"):
                materials.fetch(record, cache)

    def test_archive_path_traversal_is_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            with self.assertRaisesRegex(ValueError, "basename"):
                materials.fetch({"name": "../source.zip"}, Path(temp))

    def test_source_zip_preserves_bytes_and_is_deterministic(self):
        with tempfile.TemporaryDirectory() as temp:
            first, second = Path(temp) / "first.zip", Path(temp) / "second.zip"
            files = {"src/test.cpp": b"// exact source\r\n", "LICENSE": b"copyright\n"}
            materials.zip_files(first, files)
            materials.zip_files(second, dict(reversed(list(files.items()))))
            self.assertEqual(first.read_bytes(), second.read_bytes())
            with zipfile.ZipFile(first) as archive:
                self.assertEqual({n: archive.read(n) for n in archive.namelist()}, files)

    def test_comment_notice_retains_terms_and_origin(self):
        text = materials.license_headers({"src/codec.c": b"/* Copyright Example.\nPermission is hereby granted.\n*/\nint main() {}"})
        self.assertIn("src/codec.c", text)
        self.assertIn("Permission is hereby granted.", text)
        self.assertNotIn("int main", text)

    def test_source_only_repack_excludes_binaries_and_records_every_omission(self):
        files = {"src/customaction.cpp": b"source", "test/Microsoft.dll": b"binary", "font.ttf": b"font", "test.pfx": b"key", "LICENSE": b"license"}
        exclusions = {}
        actual = materials.source_only(files, exclusions, "source.zip")
        self.assertEqual(actual, {"src/customaction.cpp": b"source", "LICENSE": b"license"})
        self.assertEqual(exclusions["source.zip"], ["font.ttf", "test.pfx", "test/Microsoft.dll"])

    def test_xml_build_template_with_lib_suffix_is_preserved(self):
        files = {"mkspecs/Info.plist.lib": b"<?xml version='1.0'?><plist/>"}
        exclusions = {}
        self.assertEqual(materials.source_only(files, exclusions, "source.zip"), files)
        self.assertEqual(exclusions["source.zip"], [])


if __name__ == "__main__":
    unittest.main()
