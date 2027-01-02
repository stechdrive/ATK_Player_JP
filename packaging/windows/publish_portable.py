"""Check a JP portable ZIP locally. Only --publish changes GitHub Releases."""
import argparse
from datetime import date, datetime, timedelta, timezone
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time
import urllib.request
import zipfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
REPO = "stechdrive/ATK_Player_JP"
URL = f"https://github.com/{REPO}"
ZIP = "ATK-Player-JP-Windows-x64.zip"
SUM = ZIP + ".sha256"
DEPS = "licenses/dependencies/"
CONFIG = DEPS + "FFmpeg-BUILD-CONFIGURATION.json"
FFMPEG = {"avcodec-63.dll", "avformat-63.dll", "avutil-61.dll", "swresample-7.dll", "swscale-10.dll"}
LOCAL = FFMPEG | {"libz.dll", "ATKPlayer.exe", CONFIG}
VERSION = re.compile(r"(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)-jp\.([1-9]\d*)", re.ASCII)


def require(condition, message):
    if not condition:
        raise ValueError(message)


def version_key(tag):
    match = VERSION.fullmatch(tag)
    require(match, "Expected a version such as 0.6.1-jp.7")
    return tuple(map(int, match.groups()))


def digest(data):
    return hashlib.sha256(data).hexdigest()


def approved_files():
    # Pin the signed DLLs and the audited third-party sources, licenses and build records.
    hashes = {}
    for line in (HERE / "portable-vendor.sha256").read_text(encoding="utf-8").splitlines():
        checksum, path = line.split("  ", 1)
        require(path not in hashes and re.fullmatch("[0-9a-f]{64}", checksum), "Invalid vendor list")
        hashes[path] = checksum
    files = {
        "ATK_Player_Icon.ico": ROOT / "assets/icons/ATK_Icon_Pack/ATK_Player_Icon.ico",
        "はじめに.txt": HERE / "portable-ja.txt",
        "操作マニュアル.html": ROOT / "docs/USER_GUIDE_JA.html",
        "licenses/ATK-Player-MIT.txt": ROOT / "LICENSE",
        "licenses/Lucide-ISC.txt": ROOT / "assets/icons/lucide/LICENSE",
        "licenses/THIRD_PARTY_NOTICES.txt": HERE / "THIRD_PARTY_NOTICES.txt",
    }
    for name in ("Qt-LGPL-3.0", "GPL-3.0", "Qt-BSD-3-Clause", "FFmpeg-LGPL-2.1", "zlib"):
        files[f"licenses/{name}.txt"] = HERE / "licenses" / (name + ".txt")
    hashes.update({name: digest(path.read_bytes()) for name, path in files.items()})
    hashes["qt.conf"] = digest(b"[Paths]\r\nPrefix=.\r\nPlugins=plugins\r\nBinaries=.\r\n")
    hashes["portable.flag"] = digest(b"ATK Player JP\r\n")
    hashes["data/"] = digest(b"")
    return hashes


def check_local(name, data):
    # Locally compiled code may record paths in UTF-8 or UTF-16LE. Only the
    # neutral build aliases are expected. Vendor DLLs are checked by hash.
    # Keep string boundaries so Qt resource URLs (:/icons/...) cannot join
    # the final letter of an unrelated string to look like a drive name.
    raw = data.lower().replace(b"\\\\", b"/").replace(b"\\", b"/")
    neutral = raw
    for prefix in ("r:/vcpkg/", "r:/deps/"):
        neutral = neutral.replace(prefix.encode(), b"").replace(prefix.encode("utf-16le"), b"")
    require(not re.search(rb"(?<![a-z])[a-z]:/(?!/)[\w. \x80-\xff-]+/|"
                          rb"[a-z]\x00:\x00/\x00(?:[^/\x00].)+?/\x00", neutral),
            f"Unexpected build path in {name}")
    paths = raw.replace(b"\x00", b"")
    for key in ("USERPROFILE", "COMPUTERNAME", "USERNAME"):
        value = os.environ.get(key, "")
        if len(value) >= 5:
            for encoding in ("utf-8", "utf-16le"):
                needle = value.encode(encoding).lower().replace(b"\x00", b"").replace(b"\\", b"/")
                require(needle not in paths, f"Possible {key} in {name}")
    require(not re.search(rb"/(?:users|home|appdata|\.codex)/|github_pat_[a-z0-9_]{30,}|"
                          rb"gh[porsu]_[a-z0-9]{30,}|-----begin (?:\w+ )?private key-----", paths),
            f"Possible private data in {name}")


def check_inventory(archive, root, expected):
    names = archive.namelist()
    require(len(names) == len(expected) and set(names) == {root + n for n in expected},
            "Unexpected ZIP inventory (check for settings, media, extra files or duplicates)")
    require(not archive.comment and min(i.header_offset for i in archive.infolist()) == 0,
            "Unexpected ZIP metadata")
    for info in archive.infolist():
        require(not (info.comment or info.extra or info.flag_bits & 1)
                and info.external_attr >> 28 in (0, 4, 8) and info.file_size < 200_000_000,
                "Unexpected file metadata, link or size")


def audit(tag, path):
    version_key(tag)
    require(path.name == ZIP and path.is_file() and not path.is_symlink(), "Expected the public ZIP")
    with path.open("rb") as stream:
        checksum = hashlib.file_digest(stream, "sha256").hexdigest()
    receipt = path.with_name(SUM)
    require(not receipt.is_symlink() and receipt.read_bytes() == f"{checksum}  {ZIP}\r\n".encode(),
            "Checksum file differs from ZIP or contains other data")
    root = f"ATK-Player-JP-{tag}-Windows-x64/"
    hashes = approved_files()
    with zipfile.ZipFile(path) as archive:
        check_inventory(archive, root, hashes.keys() | LOCAL | {DEPS + "SHA256SUMS.txt"})
        for name, expected in hashes.items():
            require(digest(archive.read(root + name)) == expected, f"Changed file: {name}")
        config = json.loads(archive.read(root + CONFIG))
        require(set(config) == FFMPEG, "Unexpected FFmpeg configuration")
        for name in sorted(LOCAL):
            data = archive.read(root + name)
            check_local(name, data)
            hashes[name] = digest(data)
            if name == "ATKPlayer.exe":
                require((tag + "\0").encode("utf-16le") in data, "Application version differs")
            if name in FFMPEG:
                record = config[name]
                require(set(record) == {"sha256", "license", "configuration"}
                        and record["sha256"] == hashes[name] and record["license"] == "LGPL version 2.1 or later"
                        and "--enable-shared" in record["configuration"] and "--disable-network" in record["configuration"]
                        and not re.search(r"--enable-(gpl|nonfree|libx26[45]|libfdk-aac)", record["configuration"]),
                        "FFmpeg license, flags or hash mismatch")
        expected = {f"{value}  {name[len(DEPS):]}" for name, value in hashes.items() if name.startswith(DEPS)}
        actual = archive.read(root + DEPS + "SHA256SUMS.txt").decode("utf-8").splitlines()
        require(len(expected) == len(actual) and expected == set(actual), "Dependency inventory differs")
    return {ZIP: checksum, SUM: digest(receipt.read_bytes())}


def release_notes(tag, checksum, release_date=None):
    # Keep release pages independent of individual feature changes.
    day = release_date or datetime.now(timezone(timedelta(hours=9))).date()
    return f"""## Windows 11（64 ビット）ポータブル版

**バージョン {tag}**　｜　リリース日 {day.year}年{day.month}月{day.day}日（日本時間）

**[ZIP をダウンロード]({URL}/releases/download/{tag}/{ZIP})**

ZIP を右クリックして **［すべて展開］** を選び、展開先の **`ATKPlayer.exe`** を起動してください。インストールは不要です。操作マニュアルは **F1** で開けます。

### 「Windows によって PC が保護されました」と表示されたら

このアプリは未署名のため、初回起動時に SmartScreen の警告が出ることがあります。**［詳細情報］** を開き、アプリ名が `ATKPlayer.exe` であることを確認して **［実行］** を選びます。

<details>
<summary>ZIP の SHA-256</summary>

```text
{checksum}
```

</details>

### ライセンス

ATK Player JP は stechdrive が開発・配布しています。David Shepstone 氏の [ATK Player](https://github.com/dshepstone/ATK_Player) をもとに開発し、どちらも [MIT ライセンス]({URL}/blob/{tag}/LICENSE) で提供しています。Qt（LGPL v3）と FFmpeg（LGPL v2.1 以降）を動的に使用しています。各ライセンスと対応するソースは ZIP の `licenses` フォルダーに同梱しています。"""


def run(*args, body=None):
    env = dict(os.environ, GH_HOST="github.com", GH_PROMPT_DISABLED="1")
    return subprocess.run(args, cwd=ROOT, check=True, input=body, stdout=subprocess.PIPE,
                          text=True, encoding="utf-8", env=env).stdout.strip()


def api(resource="", *args):
    output = run("gh", "api", "--hostname", "github.com", f"repos/{REPO}{resource}", *args)
    return json.loads(output) if output else None


def releases():
    pages = api("/releases?per_page=100", "--paginate", "--slurp")
    return [item for page in pages for item in page]


def title(tag):
    return f"ATK Player JP {tag} — Windows x64"


def managed(item):
    return (not item["prerelease"] and VERSION.fullmatch(item["tag_name"])
            and item["name"] == title(item["tag_name"]) and len(item["assets"]) == 2
            and {asset["name"] for asset in item["assets"]} == {ZIP, SUM})


def classify(items, tag):
    current, older = None, []
    for item in items:
        require(managed(item), "Unrecognized release. Inspect it manually before publishing.")
        if item["tag_name"] == tag:
            require(current is None, "Duplicate release")
            current = item
        else:
            require(not item["draft"] and version_key(item["tag_name"]) < version_key(tag),
                    "A different draft or newer version exists")
            older.append(item)
    return current, older


def verify_assets(item, hashes, notes):
    require(managed(item) and item["body"].replace("\r\n", "\n").strip() == notes,
            "Unexpected assets or release notes")
    for asset in item["assets"]:
        require(asset["state"] == "uploaded" and asset["digest"] == "sha256:" + hashes[asset["name"]],
                "GitHub asset checksum mismatch")


def download_hash(name):
    # A public, credential-free read exercises the same link as the README.
    request = urllib.request.Request(f"{URL}/releases/latest/download/{name}",
                                     headers={"Cache-Control": "no-cache"})
    with urllib.request.urlopen(request, timeout=90) as response:
        require(response.status == 200, "Unexpected HTTP status")
        return hashlib.file_digest(response, "sha256").hexdigest()


def verify_public(tag, commit, rid, hashes, notes):
    latest = api("/releases/latest")
    require(latest["id"] == rid and latest["tag_name"] == tag and not latest["draft"],
            "Latest release has not updated")
    verify_assets(latest, hashes, notes)
    ref = api(f"/git/ref/tags/{tag}")["object"]
    require(ref["type"] == "commit" and ref["sha"] == commit, "Tag points at another commit")
    for name, expected in hashes.items():
        require(download_hash(name) == expected, "Public download differs from local file")


def prune(tag, rid, older):
    # Only previously inspected, unchanged JP release IDs qualify. Never delete tags.
    def assets(item):
        # Re-uploading a file under the same name gives it a new asset ID.
        return {a["name"]: (a["id"], a["digest"], a["state"]) for a in item["assets"]}

    for old in older:
        same = api(f"/releases/{old['id']}")
        require(same["id"] == old["id"] and same["tag_name"] == old["tag_name"]
                and same["updated_at"] == old["updated_at"] and not same["draft"] and managed(same)
                and assets(same) == assets(old)
                and version_key(same["tag_name"]) < version_key(tag) and same["id"] != rid
                and api("/releases/latest")["id"] == rid, "Refusing to delete a changed release")
        api(f"/releases/{same['id']}", "--method", "DELETE")
    require([item["id"] for item in releases()] == [rid], "Check the release list")


def publish(tag, path, hashes, notes):
    require(not run("git", "status", "--porcelain"), "Commit reviewed changes first")
    commit = run("git", "rev-parse", "HEAD")
    branch = run("git", "branch", "--show-current")
    repo = api()
    require(repo["full_name"] == REPO and not repo["fork"] and repo["visibility"] == "public",
            "Unexpected repository or visibility")
    require(branch and api(f"/git/ref/heads/{branch}")["object"]["sha"] == commit,
            "Push the tested commit on the correct branch first")
    current, older = classify(releases(), tag)
    if current is None:
        tags = api("/tags?per_page=100", "--paginate", "--slurp")
        require(not any(t["name"] == tag for page in tags for t in page), "Tag already exists")
        run("gh", "release", "create", tag, "--repo", REPO, "--draft", "--target", commit,
            "--title", title(tag), "--notes-file", "-", str(path), str(path.with_name(SUM)), body=notes)
        current, _ = classify(releases(), tag)
        require(current and current["draft"], "Draft missing")
    verify_assets(current, hashes, notes)
    rid = current["id"]
    if current["draft"]:
        require(current["target_commitish"] == commit, "Draft target changed")
        api(f"/releases/{rid}", "--method", "PATCH", "-F", "draft=false", "-f", "make_latest=true")
    # A failed check leaves all older releases intact. Re-run with the same files to resume.
    for attempt in range(4):
        try:
            verify_public(tag, commit, rid, hashes, notes)
            break
        except (ValueError, OSError, subprocess.CalledProcessError):
            if attempt == 3:
                raise
            time.sleep(3 * (attempt + 1))
    prune(tag, rid, older)
    print(f"Verified {URL}/releases/tag/{tag}. Previous JP releases removed: {len(older)}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("version")
    parser.add_argument("archive", type=Path)
    parser.add_argument("--release-date", type=date.fromisoformat, metavar="YYYY-MM-DD",
                        help="Release date in Japan (defaults to today). Reuse the original date when resuming.")
    parser.add_argument("--publish", action="store_true",
                        help="Publish this verified build and delete older JP releases, keeping tags")
    args = parser.parse_args()
    version_key(args.version)
    require(args.archive.name == ZIP and not args.archive.is_symlink(), f"Expected {ZIP}")
    for name in (ZIP, SUM):
        require(not args.archive.with_name(name).is_symlink(), "Unexpected symlink")
    with tempfile.TemporaryDirectory(prefix="atk-release-") as working:
        path = Path(working) / ZIP
        for name in (ZIP, SUM):
            shutil.copyfile(args.archive.with_name(name), path.with_name(name))
        hashes = audit(args.version, path)
        notes = release_notes(args.version, hashes[ZIP], args.release_date)
        print(f"Verified {ZIP}  SHA-256 {hashes[ZIP]}", flush=True)
        if args.publish:
            publish(args.version, path, hashes, notes)


if __name__ == "__main__":
    main()
