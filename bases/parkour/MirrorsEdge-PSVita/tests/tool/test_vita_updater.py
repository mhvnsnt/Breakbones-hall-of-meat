"""Offline checks for the native updater. Run with --no-skip [--mutants]."""
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile

HERE = Path(__file__).resolve().parent
SRC = HERE.parents[1] / "src/vita/updater"
BASE = "https://github.com/Anezium/MirrorsEdge-PSVita/releases/download/"
HASH = "abcdef01" * 8
REVISION = "1234abcd" * 8
BOOT = "eboot.bin"
SFO = "sce_sys/param.sfo"
ICON = "sce_sys/icon0.png"
LIVE = "sce_sys/livearea/contents/template.xml"


def sfo(version, title="MEDGE0001", attribute=12):
    keys = b"TITLE_ID\0APP_VER\0ATTRIBUTE2\0"
    values = title.encode() + b"\0\0\0" + version.encode() + b"\0\0\0"
    return (struct.pack("<5I", 0x46535000, 0x101, 68, 96, 3)
            + struct.pack("<HHIII", 0, 0x204, 10, 12, 0)
            + struct.pack("<HHIII", 9, 0x204, 6, 8, 12)
            + struct.pack("<HHIII", 17, 0x404, 4, 4, 20) + keys + values + struct.pack("<I", attribute))


def package(entries):
    data = io.BytesIO()
    with zipfile.ZipFile(data, "w") as archive:
        for i, (path, content) in enumerate(entries.items()):
            archive.writestr(path, content, compress_type=zipfile.ZIP_DEFLATED if i % 2 else 0)
    return data.getvalue()


def snapshot(root):
    return {str(p.relative_to(root)): p.read_bytes() if p.is_file() else None
            for p in root.rglob("*") if p.name != "release.vpk"}


def asset(name="me_vita.vpk", tag="v0.0.4"):
    return dict(name=name, size=90, digest="sha256:" + HASH, browser_download_url=BASE + tag + "/" + name)


def compile_driver(src, exe):
    files = ("archive.c", "github_json.c", "sha256.c", "url_allowlist.c", "version.c", "vpk_install.c")
    subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                    f'-DME_COOKED_REVISION="{REVISION}"',
                    "-I", src, HERE / "vita_updater_host.c", *(src / f for f in files),
                    "-lz", "-o", exe], check=True)


class Updater(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.exe = Path(temp.name) / "host"
        compile_driver(SRC, cls.exe)

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        for name, content in {"app/" + SFO: sfo("00.03"), "app/" + BOOT: b"SCE\0old",
                              "app/" + ICON: b"old icon", "meta/icon0.png": b"old mirror",
                              "app/LICENSE": b"old terms", "data/savedata/profile.sav": bytes(range(144)),
                              "data/savedata/settings.sav": b"settings", "data/base.mepak": b"levels",
                              "data/save/profile.sav": bytes(144), "data/save/settings.sav": b"actual settings",
                              "user/00/savedata/MEDGE0001/profile.sav": b"private"}.items():
            p = self.root / name
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(content)
        self.files = {BOOT: b"SCE\0new", SFO: sfo("00.04"), "shaders/new_g33.gxp": bytes(range(256))*200,
                      "data/extra_pack.bin": b"pack", "sce_sys/pic0.png": b"picture", "LICENSE": b"terms",
                      ICON: b"icon", LIVE: b"live", "ui/nested/empty": b"", "cooked.rev": REVISION.encode()}
        self.before = snapshot(self.root)

    def call(self, *args, data=b""):
        return subprocess.check_output([self.exe, *args], cwd=self.root, input=data).decode().strip()

    def install(self, fault="none", digest=None, tag="v0.0.4", raw=None, current="00.03"):
        raw = raw if raw is not None else package(self.files)
        # fetch() hard-links the download. A retry must leave any existing
        # scratch file untouched until the installer has checked the backup.
        archive = self.root / "release.vpk"
        archive.unlink(missing_ok=True)
        archive.write_bytes(raw)
        output = self.call("install", str(fault), digest or hashlib.sha256(raw).hexdigest(),
                           str(len(raw)), tag, current).splitlines()
        self.moves = [line for line in output[:-1] if line.startswith("move ")]
        self.notice = "\n".join(output[len(self.moves):-1])
        return int(output[-1])

    def refused(self, **args):
        self.assertEqual(self.install(**args), 0)
        self.assertEqual(snapshot(self.root), self.before)

    def test_versions(self):
        for version, tag, number in [("00.03", "v0.0.3", 3), ("00.04", "v0.0.4", 4),
                                     ("00.10", "v0.1.0", 10), ("01.00", "v1.0.0", 100)]:
            for value in [version, tag, tag+"-beta", tag+"-rc"]:
                self.assertEqual(self.call("version", value), str(number))
        for value in ("v1.0.10", "v0.0.4-rc/foo", "v0.10.1", "00.03.1", "00.00"):
            self.assertEqual(self.call("version", value), "0")

    def test_feed_and_redirects(self):
        def select(assets, sums="", tag="v0.0.4", draft=False):
            feed = [dict(tag_name=tag, draft=draft, assets=assets, body="Release")]
            return self.call("feed", sums, data=json.dumps(feed).encode())
        a, b = asset("MirrorsEdge_Z.vpk"), asset("MirrorsEdge_A.vpk")
        for assets in ([a, b], [b, a]):
            self.assertEqual(select(assets), "v0.0.4 MirrorsEdge_A.vpk " + HASH)
            self.assertEqual(select([*assets, asset()]), "v0.0.4 me_vita.vpk " + HASH)
        self.assertFalse(select([asset()], draft=True))
        self.assertTrue(select([dict(asset(), size=64 << 20)]))
        self.assertFalse(select([dict(asset(), size=(64 << 20)+1)]))
        self.assertFalse(select([asset(tag="v0.0.3")], tag="v0.0.3"))
        self.assertFalse(select([dict(a, browser_download_url="https://github.com/other")]))
        sums = HASH + "  MirrorsEdge_Z.vpk\n"
        fallback = [dict(a, digest=None), asset("SHA256SUMS.txt")]
        self.assertEqual(select(fallback, sums), "v0.0.4 MirrorsEdge_Z.vpk " + HASH)
        self.assertFalse(select(fallback, sums+sums))
        self.assertFalse(select([dict(a, digest=None)]))
        self.assertFalse(select([dict(a, digest="bad"), fallback[1]], sums))
        for url in ("http://github.com/a", "https://evil.org/a", "https://github.com.evil/a",
                    "https://github.com@evil.org/a", "https://github.com:443/a", "https://github.com/\\x"):
            self.assertEqual(self.call("url", url), "0")
            self.assertEqual(self.call("redirect", url), "0")
        self.assertEqual(self.call("redirect", "https://objects.githubusercontent.com/new"), "1")
        self.assertEqual(self.call("url", "https://release-assets.githubusercontent.com/a?b=c"), "1")

    def test_prerelease(self):
        stable = dict(tag_name="v0.0.4", draft=False, prerelease=False, assets=[asset()])
        newer = dict(tag_name="v0.0.5", draft=False, prerelease=True, assets=[asset(tag="v0.0.5")])
        for feed in ([newer, stable], [stable, newer]):
            self.assertEqual(self.call("feed", "", data=json.dumps(feed).encode()),
                             "v0.0.4 me_vita.vpk " + HASH)

    def test_future(self):
        self.assertEqual(self.install(), 1)
        self.assertTrue(self.moves[-3].endswith(" app/" + SFO))
        self.assertTrue(self.moves[-1].endswith(" app/" + BOOT))
        expected = self.before.copy()
        for path, data in self.files.items():
            expected["app/" + path] = data
            if path in (ICON, LIVE):
                expected["meta/" + path[8:]] = data
        actual = snapshot(self.root)
        self.assertEqual({k: v for k, v in actual.items() if v is not None},
                         {k: v for k, v in expected.items() if v is not None})
        self.assertFalse(any("updater_" in k or "meta_tmp" in k for k in actual))

    def test_replace_updater(self):
        helper = self.root / "app/updater.self"
        helper.write_bytes(b"SCE\0old helper")
        self.before = snapshot(self.root)
        self.files["updater.self"] = b"SCE\0new helper"
        self.refused(fault="damage=app/updater.self")
        self.assertEqual(self.install(), 1)
        self.assertEqual(helper.read_bytes(), self.files["updater.self"])

    def test_cooked_revision(self):
        (self.root / "app" / SFO).write_bytes(sfo("00.04"))
        self.files[SFO] = sfo("00.05")
        self.before = snapshot(self.root)
        for marker in (None, b"", b"f"*64, REVISION[:-1].encode(), REVISION.encode() + b"\n"):
            with self.subTest(marker=marker):
                files = self.files.copy()
                if marker is None:
                    del files["cooked.rev"]
                else:
                    files["cooked.rev"] = marker
                self.assertEqual(self.install(raw=package(files), current="00.04", tag="v0.0.5"), 4)
                self.assertIn("ME-Setup", self.notice)
                self.assertFalse(self.moves)
                self.assertEqual(snapshot(self.root), self.before)
        self.assertEqual(self.install(current="00.04", tag="v0.0.5"), 1)

    def test_rollback(self):
        for fault in ["flush", *("damage=app/" + p for p in self.files if self.files[p]),
                      "damage=meta/icon0.png", "damage=meta/" + LIVE[8:]]:
            with self.subTest(fault=fault):
                self.refused(fault=fault)
        for i in range(1, 18):  # 12 placements, 5 backups
            with self.subTest(rename=i):
                self.refused(fault=i)

    def test_recovery(self):
        # A second storage failure must leave the unrestored original available.
        self.assertEqual(self.install("recovery"), 2)
        backup = self.root / "data/updater_bak"
        self.assertEqual([p.read_bytes() for p in backup.iterdir()], [b"old terms"])
        self.assertEqual((self.root / "app" / BOOT).read_bytes(), self.before["app/" + BOOT])
        self.assertFalse((self.root / "app/shaders").exists())
        self.check_recovery_required()

    def check_recovery_required(self):
        before = snapshot(self.root)
        self.assertEqual(self.install(), 2)
        self.assertFalse(self.moves)
        self.assertEqual(self.notice, "Recovery required. Keep updater_bak and reinstall the VPK with VitaShell.")
        self.assertEqual(snapshot(self.root), before)

    def check_download_retry(self):
        tmp = self.root / "data/updater_tmp"
        (tmp / "partial").mkdir(parents=True)
        (tmp / "partial/chunk").write_bytes(b"partial")
        (tmp / "update.vpk").write_bytes(b"interrupted")
        self.assertEqual(self.install(), 1)
        self.assertFalse(tmp.exists())
        self.assertEqual((self.root / "app" / BOOT).read_bytes(), self.files[BOOT])

    def test_interrupted_download(self):
        self.check_download_retry()

    def test_interrupted_download_empty_backup(self):
        (self.root / "data/updater_bak").mkdir()
        (self.root / "meta_tmp").mkdir()
        (self.root / "meta_tmp/new2").write_bytes(b"partial icon")
        self.check_download_retry()
        self.assertFalse((self.root / "meta_tmp").exists())

    def test_interrupted_swap(self):
        backup = self.root / "data/updater_bak"
        backup.mkdir()
        (backup / "old0").write_bytes(b"original")
        self.check_recovery_required()
        tmp = self.root / "data/updater_tmp"
        tmp.mkdir()
        (tmp / "new1").write_bytes(b"staged")
        self.check_recovery_required()

    def test_scratch_link(self):
        tmp = self.root / "data/updater_tmp"
        tmp.mkdir()
        (tmp / "link").symlink_to(self.root / "data/save")
        self.before = snapshot(self.root)
        self.refused()
        self.assertTrue((tmp / "link").is_symlink())

    def test_digest(self):
        self.refused(digest="0"*64)

    def test_title(self):
        for title in ("OTHER0001", "medge0001"):
            with self.subTest(title=title):
                self.refused(raw=package({**self.files, SFO: sfo("00.04", title)}))
                (self.root / "app" / SFO).write_bytes(sfo("00.03", title))
                self.before = snapshot(self.root)
                self.refused()
                (self.root / "app" / SFO).write_bytes(sfo("00.03"))
                self.before = snapshot(self.root)

    def test_attribute2(self):
        for invalid in (sfo("00.04", attribute=0), sfo("00.04").replace(b"ATTRIBUTE2", b"OTHER_ATTR"),
                        sfo("00.04").replace(b"\x11\0\x04\x04", b"\x11\0\x04\x02")):
            self.refused(raw=package({**self.files, SFO: invalid}))

    def test_paths(self):
        for path in ("../savedata/profile.sav", "../evil", "folder/x.SAV", "save/file", "savedata/file", "a/Savedata/b",
                     "sce_sys/package/x", "SCE_PFS/x", "sce_sys/clearsign", "sce_sys/KEYSTONE",
                     "a\\b", "ux0:x", "/bad", "a//b", "a/./b", "a\tb", "license", "LICENSE/child"):
            with self.subTest(path=path):
                self.refused(raw=package({**self.files, path: b"x"}))

    def test_reject(self):
        for fault in ("ux0", "ur0"):
            self.refused(fault=fault)
        for tag in ("v0.0.3", "v0.0.2", "v0.0.3-beta", "v0.0.5"):
            self.refused(tag=tag)
        for magic in (b"BAD", b"SCE\0old"):
            self.refused(raw=package({**self.files, BOOT: magic}))
        self.refused(raw=package({**self.files, SFO: sfo("00.05")}))
        for path in (BOOT, SFO):
            self.refused(raw=package({k: v for k, v in self.files.items() if k != path}))
        for kind in (stat.S_IFLNK, stat.S_IFIFO):
            info = zipfile.ZipInfo("link")
            info.external_attr = (kind | 0o777) << 16
            self.refused(raw=package({**self.files, info: b"x"}))
        self.refused(raw=package(self.files).replace(b"SCE\0new", b"SCE\0bad"))
        (self.root / "app/shaders").symlink_to(self.root / "data")
        self.before = snapshot(self.root)
        self.refused()
        (self.root / "app/shaders").unlink()
        (self.root / "meta_tmp").mkdir()
        (self.root / "meta_tmp/old2").write_bytes(b"old icon")
        self.check_recovery_required()

    def test_expanded_size(self):
        # Check the directory budget without allocating a 128 MiB fixture.
        raw = bytearray(package({"a": b"x", "b": b"x"}))
        for size, accepted in [(128 << 20, "2"), ((128 << 20)+1, "0")]:
            struct.pack_into("<I", raw, 22, size-1)
            struct.pack_into("<I", raw, raw.index(b"PK\x01\x02")+24, size-1)
            (self.root / "archive").write_bytes(raw)
            self.assertEqual(self.call("directory", "archive"), accepted)

    def test_limits(self):
        self.files.update({f"assets/{i}": b"x" for i in range(512-len(self.files))})
        self.refused(raw=package({**self.files, "another": b"x"}))
        self.assertEqual(self.install(), 1)


def mutants():
    mutations = [
        ("vpk_install.c", "same_revision ? UP_OK : UP_RECOOK", "same_revision ? UP_OK : UP_OK",
         "test_cooked_revision"),
        ("vpk_install.c", "!memcmp(revision, ME_COOKED_REVISION, 64)", "1", "test_cooked_revision"),
        ("github_json.c", "(prerelease && prerelease != 'f')", "(prerelease && 0)", "test_prerelease"),
        ("vpk_install.c", "!clear_stage(fs->tmp, 0)", "0", "test_interrupted_download"),
        ("vpk_install.c", "rmdir(fs->bak))) return UP_RECOVER", "rmdir(fs->bak))) return UP_FAILED",
         "test_interrupted_swap"),
        ("vpk_install.c", "le32(b+data+off) != 12", "0", "test_attribute2"),
        ("vpk_install.c", "!strcmp(actual, r->hash)", "1", "test_digest"),
        ("vpk_install.c", "memcmp(s, b+data+off, len)", "(!id && memcmp(s, b+data+off, len))", "test_title"),
        ("archive.c", "!safe_name(m->name)", '!safe_name(m->name) || !strcmp(m->name, "shaders/new_g33.gxp")',
         "test_future"),
        ("vpk_install.c", ": unlink(a->path)", ": 0", "test_rollback"),
        ("archive.c", 'n >= 4 && !strncasecmp(p-4, ".sav", 4)', '0', "test_paths"),
    ]
    for file, old, new, case in mutations:
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work) / "mutant"
            shutil.copytree(SRC, folder)
            path = folder / file
            source = path.read_text(encoding="utf-8")
            assert source.count(old) == 1
            path.write_text(source.replace(old, new), encoding="utf-8")
            exe = folder / "test"
            compile_driver(folder, exe)
            test = Updater(case)
            test.exe = exe
            try:
                test.setUp()
                try:
                    getattr(test, case)()
                except AssertionError:
                    print("RED", case, flush=True)
                else:
                    raise RuntimeError(f"surviving mutant {case}")
            finally:
                test.doCleanups()


if __name__ == "__main__":
    if "--mutants" in sys.argv:
        sys.argv.remove("--mutants")
        mutants()
    if "--no-skip" in sys.argv:
        sys.argv.remove("--no-skip")
        result = unittest.main(exit=False, verbosity=2).result
        sys.exit(not result.wasSuccessful() or bool(result.skipped))
    unittest.main()
