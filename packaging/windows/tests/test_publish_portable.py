"""Offline regression tests for the JP ZIP and latest-only release policy."""
from contextlib import ExitStack
from datetime import date
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import zipfile

SCRIPT = Path(__file__).resolve().parents[1] / "publish_portable.py"
spec = importlib.util.spec_from_file_location("portable", SCRIPT)
p = importlib.util.module_from_spec(spec)
spec.loader.exec_module(p)
TAG = "0.6.1-jp.7"
SHA = "b" * 40
HASHES = {p.ZIP: "c" * 64, p.SUM: "d" * 64}


def release(tag=TAG, rid=7, draft=False):
    return {"id": rid, "tag_name": tag, "target_commitish": SHA, "updated_at": "before",
            "draft": draft, "prerelease": False, "name": p.title(tag), "body": "notes",
            "assets": [{"id": aid, "name": name, "state": "uploaded", "digest": "sha256:" + value}
                       for aid, (name, value) in enumerate(HASHES.items(), rid * 10)]}


class ArchiveTests(unittest.TestCase):
    def test_both_windows_encodings_and_neutral_build(self):
        for encoding in ("utf-8", "utf-16le"):
            with self.subTest(encoding=encoding):
                p.check_local("codec.dll", r"R:\vcpkg\buildtrees\lib\codec.pdb".encode(encoding))
                with self.assertRaises(ValueError):
                    p.check_local("codec.dll", b"prefix\0" + r"X:\private\studio\codec.pdb".encode(encoding))
                p.check_local("player", "logo\0:/icons/logo.png".encode(encoding))
                with patch.dict(p.os.environ, {"COMPUTERNAME": "host-example"}), self.assertRaises(ValueError):
                    p.check_local("player", "HOST-EXAMPLE".encode(encoding))

    def test_zip_inventory_and_checksum(self):
        with tempfile.TemporaryDirectory() as folder, patch.object(
                p, "approved_files", side_effect=lambda: {"data/": p.digest(b"")}):
            path = Path(folder) / p.ZIP
            config = {name: {"configuration": "--enable-shared --disable-network", "license": "LGPL version 2.1 or later",
                             "sha256": p.digest(b"codec")} for name in p.FFMPEG}
            entries = {"data/": b"", "libz.dll": b"zlib", "ATKPlayer.exe": (TAG + "\0").encode("utf-16le")}
            entries.update({name: b"codec" for name in p.FFMPEG})
            entries[p.CONFIG] = json.dumps(config).encode()
            entries[p.DEPS + "SHA256SUMS.txt"] = (
                p.digest(entries[p.CONFIG]) + "  FFmpeg-BUILD-CONFIGURATION.json\n").encode()

            def write(extra):
                with zipfile.ZipFile(path, "w") as archive:
                    for name, data in {**entries, **extra}.items():
                        archive.writestr(f"ATK-Player-JP-{TAG}-Windows-x64/{name}", data)
                value = p.digest(path.read_bytes())
                (path.parent / p.SUM).write_bytes(f"{value}  {p.ZIP}\r\n".encode())
                return value

            expected = write({})
            self.assertEqual(p.audit(TAG, path)[p.ZIP], expected)
            (path.parent / p.SUM).write_bytes(b"unexpected")
            with self.assertRaisesRegex(ValueError, "Checksum"):
                p.audit(TAG, path)
            for name in ("data/reviews.json", "local.mov", "AGENTS.md", "../outside", "tool.dll", "info.pdb"):
                with self.subTest(name=name), self.assertRaisesRegex(ValueError, "inventory"):
                    write({name: b"private"})
                    p.audit(TAG, path)
            with self.assertRaisesRegex(ValueError, "mismatch"):
                write({"avutil-61.dll": b"changed"})
                p.audit(TAG, path)

    def test_notes_link_to_this_exact_version(self):
        notes = p.release_notes(TAG, HASHES[p.ZIP])
        download = f"**[ZIP をダウンロード]({p.URL}/releases/download/{TAG}/{p.ZIP})**"
        self.assertIn(f"{download}\n\nZIP を右クリックして", notes)
        self.assertNotIn("releases/latest", notes)
        for keyword in ("すべて展開", "ATKPlayer.exe", "F1", "SmartScreen", "詳細情報", "［実行］"):
            self.assertIn(keyword, notes)

    def test_notes_show_version_and_japanese_date_without_changelog(self):
        for tag in ("0.6.1-jp.8", "0.6.1-jp.9", "0.6.1-jp.10"):
            notes = p.release_notes(tag, HASHES[p.ZIP], date(2026, 12, 21))
            self.assertIn(f"バージョン {tag}", notes)
            self.assertIn("リリース日 2026年12月21日（日本時間）", notes)
            for term in ("未署名", "ライセンス", "SmartScreen"):
                self.assertIn(term, notes)
            for term in ("非公式", "範囲指定", "ブラシの太さ", "尺マーカー", "EDL", "変更内容"):
                self.assertNotIn(term, notes)

    def test_notes_keep_checksum_folded_and_startup_instructions_short(self):
        notes = p.release_notes("0.6.1-jp.8", HASHES[p.ZIP])
        before, details = notes.split("<details>")
        folded, after = details.split("</details>")
        self.assertIn(HASHES[p.ZIP], folded)
        self.assertNotIn("SHA-256", before + after)
        self.assertNotIn(HASHES[p.ZIP], before + after)
        for keyword in ("PowerShell", "Get-FileHash", "64文字", "照合値", "中止", "会社の制限", "ウイルス", "旧版", "履歴"):
            self.assertNotIn(keyword.lower(), notes.lower())


class PublishTests(unittest.TestCase):
    def setUp(self):
        self.old = release("0.6.1-jp.6", 6)
        self.older = [self.old]
        self.current = release()
        stack = ExitStack()
        self.addCleanup(stack.close)
        self.invoke = stack.enter_context(patch.object(p, "run", side_effect=["", SHA, "feature/test"]))
        self.download = stack.enter_context(patch.object(p, "download_hash", side_effect=HASHES.__getitem__))
        self.api = stack.enter_context(patch.object(p, "api", side_effect=self.respond))
        stack.enter_context(patch.object(p.time, "sleep"))
        stack.enter_context(patch("builtins.print"))
        self.deleted = []

    def respond(self, resource="", *args):
        if not resource:
            return {"full_name": p.REPO, "visibility": "public", "fork": False}
        if resource.startswith("/git/ref/"):
            self.assertFalse(args, "Tag and branch references must be read-only")
            return {"object": {"type": "commit", "sha": SHA}}
        if resource.startswith("/releases?"):
            return [[self.current], [item for item in self.older if item["id"] not in self.deleted]]
        if resource == "/releases/latest":
            return self.current
        for item in self.older:
            if resource != f"/releases/{item['id']}":
                continue
            if args:
                self.assertEqual(args, ("--method", "DELETE"))
                self.assertEqual(self.download.call_count, 2)
                self.deleted.append(item["id"])
            return item
        self.fail(f"Unexpected API call: {resource}")

    def test_first_publication_uses_a_draft_then_verifies_downloads(self):
        self.invoke.side_effect = ["", SHA, "feature/test", "draft"]
        calls = []

        def first(resource="", *args):
            if resource.startswith("/releases?"):
                if not calls:
                    calls.append("draft")
                    return [[]]
                return [[release(draft=len(calls) == 1)]]
            if resource.startswith("/tags?"):
                return [[]]
            if resource == "/releases/7":
                self.assertEqual(args, ("--method", "PATCH", "-F", "draft=false", "-f", "make_latest=true"))
                calls.append("published")
                return self.current
            return self.respond(resource, *args)

        self.api.side_effect = first
        p.publish(TAG, Path(p.ZIP), HASHES, "notes")
        self.assertIn("--draft", self.invoke.call_args.args)
        self.assertIn(SHA, self.invoke.call_args.args)
        self.assertEqual(calls, ["draft", "published"])
        self.assertEqual(self.download.call_count, 2)
        self.assertFalse(self.deleted)

    def test_prune_all_older_releases_after_both_public_downloads_and_keep_tags(self):
        self.older.append(release("0.6.1-jp.5", 5))
        p.publish(TAG, Path(p.ZIP), HASHES, "notes")
        self.assertCountEqual(self.deleted, [6, 5])
        self.assertEqual(p.releases(), [self.current])
        # Repeating a completed publish must leave the latest release alone.
        self.invoke.side_effect = ["", SHA, "feature/test"]
        p.publish(TAG, Path(p.ZIP), HASHES, "notes")
        self.assertCountEqual(self.deleted, [6, 5])

    def test_download_mismatch_keeps_old_release(self):
        self.download.side_effect = lambda name: "bad"
        with self.assertRaisesRegex(ValueError, "Public download"):
            p.publish(TAG, Path(p.ZIP), HASHES, "notes")
        self.assertFalse(self.deleted)

    def test_bad_draft_never_published(self):
        self.current["draft"] = True
        self.current["assets"][0]["digest"] = "changed"
        with self.assertRaisesRegex(ValueError, "checksum"):
            p.publish(TAG, Path(p.ZIP), HASHES, "notes")
        self.assertFalse(self.deleted)
        self.download.assert_not_called()

    def test_no_foreign_draft_or_downgrade(self):
        for item in (release("v1.0.0"), release("0.6.1-jp.6", 6, True), release("0.6.1-jp.10"),
                     dict(self.old, prerelease=True), dict(self.old, assets=[]), dict(self.old, name="other")):
            with self.subTest(tag=item["tag_name"]), self.assertRaises(ValueError):
                p.classify([item], TAG)

    def test_concurrent_edit_stops_deletion(self):
        with self.assertRaisesRegex(ValueError, "changed"):
            p.prune(TAG, 7, [dict(self.old, updated_at="earlier")])
        self.assertFalse(self.deleted)

    def test_replacing_an_asset_under_the_same_name_stops_deletion(self):
        before = release("0.6.1-jp.6", 6)
        self.old["assets"][0]["id"] += 100
        with self.assertRaisesRegex(ValueError, "changed"):
            p.prune(TAG, 7, [before])
        self.assertFalse(self.deleted)


if __name__ == "__main__":
    unittest.main()
