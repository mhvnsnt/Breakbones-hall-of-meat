"""Rehearse release.py --mepak and install.py on a temporary folder only.

Set ME_MEPAK_HOST to a host build containing me_strip_upk and me_pack_container.
"""
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

DEPLOY = Path(__file__).resolve().parents[2] / "tools/deploy"
sys.path.insert(0, str(DEPLOY))
import card
import install
import mepak
import release


def package():
    # One Texture2D export in an expanded v536/43 package. No game files.
    data = bytearray(92)
    def word(at, value):
        struct.pack_into("<I", data, at, value)

    word(0, 0x9E2A83C1)
    word(4, 536 | (43 << 16))
    word(20, 2)
    word(24, len(data))
    for name in (b"None", b"Texture2D"):
        data.extend(struct.pack("<I", len(name)+1) + name + bytes(9))
    word(36, 1)
    word(40, len(data))
    data.extend(bytes(28))
    word(len(data)-8, 1)
    word(28, 1)
    word(32, len(data))
    at = len(data)
    word(44, at+72)
    word(8, at+76)
    data.extend(bytes(176))
    word(at, 0xffffffff)
    word(at+12, 1)
    word(at+32, 100)
    word(at+36, at+76)
    return bytes(data)


# Kill the process with one block durable. Use the actual installer, without
# waiting for the OS to schedule a polling process in a small copy window.
INTERRUPT = """
import os, sys
from pathlib import Path
import install
opened = Path.open
def intercept(self, mode='r', *args, **kw):
    f = opened(self, mode, *args, **kw)
    if self.name == 'sp02.mepak.part' and mode == 'xb':
        write = f.write
        def stop(data):
            write(data)
            f.flush()
            os.fsync(f.fileno())
            os._exit(79)
        f.write = stop
    return f
Path.open = intercept
sys.exit(install.main())
"""


# A small player double for the release orchestration. It accepts only the
# packed stage and can simulate a zero-exit play that missed its checkpoint.
PLAYER = r"""#!/usr/bin/env python3
import os, sys
from pathlib import Path
args = sys.argv[1:]
work = Path(os.environ["WORK"])
if args[0] == "--chapters":
    assert Path(args[1]).read_text().strip() == "levels"
    assert args[2:4] == ["--chapter", "SP02"]
    args = args[4:]
data, stage, route, report = map(Path, args[:4])
assert route.is_file()
if route.name == "tutorial.route":
    assert data == work / "mepak" and (data / "base.mepak").is_file()
    assert stage == data / "sp00/collision" and "ME_LEVEL_PACK" not in os.environ
    assert Path(os.environ["ME_CHARACTER_DIR"]) == data / "sp00/characters"
    end = "C33"
elif route.name == "edge.route":
    assert data == work / "mepak" and (data / "base.mepak").is_file()
    assert stage == data / "sp01_z0" and "ME_LEVEL_PACK" not in os.environ
    assert Path(os.environ["ME_SP01_DATA"]) == data
    end = "SWAT_Response2"
else:
    assert os.environ["ME_LEVEL_PACK"] == str(stage / "levels.vlp")
    assert not (stage / "levels.vlp").exists()
    assert not (stage / "E0/plain/Test.upk").exists()
    assert stage.with_suffix(".mepak").read_bytes()[:4] == b"MPK1"
    if stage.name == "sp01b":
        assert data == work / "mepak" and (data / "base.mepak").is_file()
        assert route == data / "flight.route"
        end = "Plaza"
    else:
        assert stage.name == "sp02" and args[4:] == ["Canals"] and os.environ["ME_ROUTE_SEED"] == "2"
        if data != work / "stage/data":
            assert stage == data / "sp02"
            assert sorted(p.name for p in data.iterdir()) == ["base.mepak", "sp02.mepak"]
            assert (data / "base.mepak").samefile(work.parent / "base/mepak/base.mepak")
        end = "Final"
with (work / "played").open("a") as played:
    print(route.name, data, stage, file=played)
if (work / "miss").exists():
    end = "Wrong"
row = dict(hz=30, frame=10, checkpoint=end, line=0, result="pass", deaths=0, planned=0,
           order_errors=0, scripts=0, natives=0, actions=0, streaming=0, actors=1,
           enemies=0, stalled_ms=0, memory_bytes=1024, hull_sinks=0, hull_held=0, missing_draws=0)
report.write_text("\t".join(row) + "\n" + "\t".join(map(str,row.values())) + "\n")
print("display pools: elsewhere=0 hidden=0 reloaded=0 waited=0 too_big=0 frames that lack a level=0 held=0")
"""


class PackedDeploy(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.drive = self.root / "card"
        self.data = self.drive / "data/MirrorsEdge"
        for name, content in {"app/X/eboot.bin": b"old", "app/X/sce_sys/param.sfo": b"TITLE_ID X",
                              "data/MirrorsEdge/save/profile.sav": b"mine", "data/MirrorsEdge/flight.route": b"walk"}.items():
            f = self.drive / name
            f.parent.mkdir(parents=True, exist_ok=True)
            f.write_bytes(content)

    def test_partial_prefix_and_bad_readback(self):
        source, target = self.root / "source", self.data / "base.mepak"
        source.write_bytes(b"a" * (card.BLOCK + 203))
        target.write_bytes(b"old")
        part = self.data / "base.mepak.part"
        part.write_bytes(b"a" * card.BLOCK + b"bad")
        with self.assertRaisesRegex(release.Refused, "read-back"):
            card.copy_pack(source, target, "incorrect")
        self.assertEqual(target.read_bytes(), b"old")
        card.copy_pack(source, target, release.digest(source))
        self.assertEqual(release.digest(source), release.digest(target))
        self.assertFalse(part.exists())

    def test_malformed_directory(self):
        path = self.root / "base.mepak"
        path.write_bytes(b"MPK1" + bytes(100))
        with self.assertRaisesRegex(ValueError, "directory"):
            mepak.members(path)

    def test_packed_filters_cannot_hide_level_inputs(self):
        out = self.root / "out"
        for name in ("levels.vlp", "levels.mirror", "levels.reach", "E0/scene/Map.vsc", "L1/scene/Sub.vsc.vsl"):
            path = out / "sp02" / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"required")
            with self.subTest(name=name), self.assertRaisesRegex(release.Refused, "install would omit"):
                mepak.prepare(self.root, out, dict(chapters=["sp02"], host_only=[path.suffix]))

    def setup_release(self):
        host = Path(os.environ.get("ME_MEPAK_HOST", Path.cwd())).resolve()
        if not all((host / t).is_file() for t in mepak.TOOLS):
            self.skipTest("set ME_MEPAK_HOST to a build of both pack tools")
        repo = self.root / "repo"
        (repo / "tools/deploy").mkdir(parents=True)
        for script in ("release.py", "install.py", "card.py", "mepak.py", "mepak_play.py", "level_pack.py"):
            shutil.copyfile(DEPLOY / script, repo / "tools/deploy" / script)
        for name in ("flight_check.py", "chapter_play.py", "flight_stream_route.py"):
            shutil.copyfile(DEPLOY.parent / name, repo / "tools" / name)
        (repo / "player").write_text(PLAYER)
        (repo / "tools/routes").mkdir()
        (repo / "tools/routes/edge.route").write_text("check SWAT_Response2 1\n")
        (repo / "tools/routes/tutorial.route").write_text("check C33 1\n")
        (repo / "route").write_text("check Final 30\n")
        (repo / "console").write_text("times")
        shutil.copytree(DEPLOY.parent / "gates", repo / "tools/gates", ignore=shutil.ignore_patterns("__pycache__"))
        (repo / "src").mkdir()
        (repo / "src/main.cpp").write_text('there("/test.flag");')
        (repo / "Test.upk").write_bytes(package())
        (repo / "bank").write_bytes(b"audio" * 550000)
        (repo / "checker").write_text('#!/bin/bash\nset -eu\nif [[ $1 == --chapters ]]; then shift 2; fi\n'
                                      '[[ $1 == --check ]] && cmp "$2" "$5/E0/scene/Map.vsc"\n')
        for key in ("base", "sp02"):
            chapter = "sp01b" if key == "base" else key
            game = dict(programs={}, images=[], gates=["presence"], packs={chapter: dict(id=chapter.upper())})
            if key != "base":
                game["on_top"] = True
                game["packs"][chapter]["play"] = {"route": "route", "console": "console",
                                                    "from": "Canals", "end": "Final", "seed": 2}
            (repo / (key + ".json")).write_text(json.dumps(game))
            work = self.root / key
            out = work / "out"
            build = ('mkdir -p "$WORK/host"; cp "$SRC/checker" "$WORK/host/me_stream_pack"; '
                     'cp "$SRC/player" "$WORK/host/me_auto_player"; '
                     'chmod +x "$WORK/host/me_stream_pack" "$WORK/host/me_auto_player"; '
                     'cp "$BIN/me_strip_upk" "$BIN/me_pack_container" "$WORK/host/"')
            cook = ('F="$OUT/$CHAPTER"; mkdir -p "$F/E0/scene" "$F/E0/plain"; '
                    'cp "$SRC/Test.upk" "$F/E0/plain/"; cp "$SRC/bank" "$F/audio.vap"; '
                    'echo map | tee "$F/levels.vlp" > "$F/E0/scene/Map.vsc"; '
                    'echo mirror > "$F/levels.mirror"; echo reach > "$F/levels.reach"; '
                    'echo levels > "$F/chapter.tsv"; echo report > "$F/report.tsv"')
            config = dict(repo=str(repo), work=str(work), out=str(out), game=key + ".json",
                          chapters=[chapter], data="ux0:/data/MirrorsEdge", app="ux0:/app/X", protect=["save"],
                          env=dict(CHAPTER=chapter), external=[dict(name="BIN", path=str(host))],
                          host_only=[".tsv", "flight.route"], build=[dict(name="build", run=build)],
                          cook=dict(run=cook, tools=[str(work / "host/me_stream_pack")]), pack="true",
                          gates=[dict(name="presence", run='test -s "$OUT/$CHAPTER/E0/plain/Test.upk"')])
            if key == "base":
                config.update(chapters=["sp00", "sp01_z0", chapter],
                              pack='mkdir -p "$OUT/plain" "$OUT/sp01_z0/plain"; '
                              'for folder in "$OUT/plain" "$OUT/sp01_z0/plain"; do '
                              'cp "$SRC/Test.upk" "$folder/TdGame.upk"; printf "%064d\\n" 1 > "$folder/me-boot.id"; done; '
                              'mkdir -p "$OUT/sp00"; echo scene > "$OUT/sp00/SP00.vsc"; '
                              'echo movie > "$OUT/film.mp4"; echo check Plaza 30 > "$OUT/flight.route"; '
                              'echo switch > "$OUT/test.flag"; echo game > "$OUT/eboot.bin"')
            else:
                config.update(package="sp02", base=str(self.root / "base"))
            (self.root / (key + ".json")).write_text(json.dumps(config))
        for args in (["init", "-q"], ["add", "."], ["commit", "-qm", "Exercise a miniature release"]):
            subprocess.run(["git", "-c", "user.name=Anezium", "-c", "user.email=24394942+Anezium@users.noreply.github.com",
                            *args], cwd=repo, check=True)

    def command(self, tool, key, *args, status=0):
        cmd = ["-c", INTERRUPT] if tool == "stop" else [tool + ".py"]
        flags = [] if tool == "release" else ["--drive", str(self.drive)]
        run = subprocess.run([sys.executable, *cmd, self.root / (key + ".json"), *args, *flags],
                             cwd=DEPLOY, text=True, capture_output=True)
        self.assertEqual(run.returncode, status, run.stdout + run.stderr)
        return run.stdout + run.stderr

    def test_packed_play_gates_the_receipt(self):
        self.setup_release()
        call = self.command
        for key, chapter in (("base", "sp01b"), ("sp02", "sp02")):
            work = self.root / key
            call("release", key, "HEAD")
            self.assertFalse((work / "played").exists())
            call("release", key, "HEAD", "--mepak")
            played = (work / "played").read_text().splitlines()
            if key == "base":
                self.assertEqual([line.split()[0] for line in played], ["tutorial.route", "edge.route", "flight.route"])
            else:
                self.assertEqual(len(played), 1)
                self.assertNotIn(str(work / "stage/data"), played[0])
                self.assertIn("card/sp02", played[0])
            receipt = json.loads((work / "receipt.json").read_text())
            self.assertIn("mepak-play", [g["name"] for g in receipt["gates"]])
            self.assertIn("me_auto_player", receipt["tools"])
            (work / "miss").touch()
            self.assertIn("mepak-play", call("release", key, "HEAD", "--mepak", status=1))
            self.assertFalse((work / "receipt.json").exists())
            (work / "miss").unlink()
            call("release", key, "HEAD", "--mepak")

    def loose_chapter(self):
        self.setup_release()
        for key in ("base", "sp02"):
            self.command("release", key, "HEAD")
            self.command("install", key, "install")
            self.command("install", key, "verify", "--full")

    def test_interrupted_loose_migration_keeps_ownership_until_verified(self):
        self.loose_chapter()
        call, data = self.command, self.data
        manifest = data / "sp02.manifest"
        old = manifest.read_bytes()
        files = {f: release.digest(f) for f in (data / "sp02").rglob("*") if f.is_file()}
        self.assertIn(data / "sp02/E0/plain/Test.upk", files)
        call("release", "sp02", "HEAD", "--mepak")
        call("stop", "sp02", "install", status=79)
        self.assertEqual((data / "sp02.mepak.part").stat().st_size, card.BLOCK)
        self.assertFalse((data / "sp02.receipt").exists())
        self.assertEqual(manifest.read_bytes(), old)
        self.assertEqual({f: release.digest(f) for f in files}, files)
        self.assertIn(f"at byte {card.BLOCK}", call("install", "sp02", "install"))
        self.assertFalse(any(f.is_file() for f in (data / "sp02").rglob("*")))
        call("install", "sp02", "verify", "--full")

    def test_full_verify_finds_unlisted_shadow(self):
        self.setup_release()
        call = self.command
        call("release", "base", "HEAD", "--mepak")
        call("install", "base", "install")
        shadow = self.data / "sp01b/E0/plain/Test.upk"
        shadow.parent.mkdir(parents=True, exist_ok=True)
        for f in (shadow, shadow.with_name("TEST.UPK")):
            f.write_bytes(b"edited")
            self.assertIn("shadow", call("install", "base", "verify", "--full", status=1))
            self.assertEqual(f.read_bytes(), b"edited")
            f.unlink()
        call("install", "base", "verify", "--full")

    def test_remove_preserves_modified_loose_chapter(self):
        self.loose_chapter()
        changed = self.data / "sp02/E0/plain/Test.upk"
        changed.write_bytes(b"edited")
        before = {p: release.digest(p) for p in self.data.rglob("*") if p.is_file()}
        self.assertIn("modified", self.command("take-off-package", "sp02", "remove", status=1))
        self.assertEqual(before, {p: release.digest(p) for p in self.data.rglob("*") if p.is_file()})

    def test_loose_then_packed_resume_verify_remove(self):
        self.setup_release()
        call, data = self.command, self.data
        call("release", "base", "HEAD")
        call("install", "base", "install")
        call("install", "base", "verify", "--full")
        self.assertIn("requires a packed", call("install", "base", "plan", "--mepak", status=1))
        self.assertEqual((data / "sp01b/E0/plain/Test.upk").read_bytes(), package())
        self.assertFalse((data / "base.mepak").exists())
        call("release", "sp02", "HEAD")
        call("install", "sp02", "install")
        call("install", "sp02", "verify", "--full")
        self.assertEqual((data / "sp02/E0/plain/Test.upk").read_bytes(), package())
        self.assertTrue((data / "sp02/chapter.tsv").exists())
        call("take-off-package", "sp02", "remove")
        self.assertFalse((data / "sp02").exists())
        call("release", "base", "HEAD", "--mepak")
        call("release", "sp02", "HEAD", "--mepak")
        self.assertIn("goes on top", call("install", "sp02", "install", status=1))
        self.assertIn("would remove sp01b/E0/plain/Test.upk", call("install", "base", "plan"))
        call("install", "base", "install")
        call("install", "base", "verify", "--full", "--mepak")
        self.assertFalse((data / "sp01b/E0/plain/Test.upk").exists())
        self.assertFalse((data / "flight.route").exists())
        self.assertTrue({"sp00/SP00.vsc", "plain/animations.anp", "sp01_z0/plain/animations.anp"}
                        <= mepak.members(data / "base.mepak"))
        self.assertEqual((data / "film.mp4").read_bytes(), b"movie\n")
        self.assertTrue((data / "test.flag").exists())
        self.assertEqual((self.root / "base/out/sp01b/E0/plain/Test.upk").read_bytes(), package())
        before = {p: release.digest(p) for p in data.rglob("*") if p.is_file()}
        call("stop", "sp02", "install", status=79)
        self.assertEqual((data / "sp02.mepak.part").stat().st_size, card.BLOCK)
        self.assertFalse((data / "sp02.receipt").exists())
        self.assertFalse((data / "sp02.mepak").exists())
        call("install", "sp02", "verify", "--full", status=1)
        self.assertIn(f"at byte {card.BLOCK}", call("install", "sp02", "install"))
        call("install", "sp02", "verify", "--full")
        archive = data / "sp02.mepak"
        self.assertTrue({"chapter.tsv", "levels.mirror", "levels.reach", "E0/plain/animations.anp"}
                        <= mepak.members(archive))
        self.assertNotIn("report.tsv", mepak.members(archive))
        with archive.open("r+b") as f:
            f.seek(-1, 2)
            f.write(b"!")
        self.assertIn("read-back differs", call("install", "sp02", "verify", "--full", status=1))
        call("install", "sp02", "install")
        call("install", "sp02", "verify", "--full")
        # A previous manifest cannot authorize deleting a base file.
        source = self.root / "sp02/out/build.manifest"
        clean = source.read_bytes()
        source.write_bytes(clean + b"bad  base.mepak\n")
        self.assertIn("not exclusively owned", call("take-off-package", "sp02", "remove", status=1))
        self.assertTrue((data / "sp02.receipt").exists())
        source.write_bytes(clean)
        call("take-off-package", "sp02", "plan", "--mepak")
        self.assertTrue(archive.exists())
        call("take-off-package", "sp02", "remove", "--mepak")
        self.assertEqual(before, {p: release.digest(p) for p in data.rglob("*") if p.is_file()})
        call("install", "base", "verify", "--full")

    def test_bypass_and_loose_rollback(self):
        self.setup_release()
        call, data = self.command, self.data
        call("release", "base", "HEAD")
        call("install", "base", "install")
        flag = data / "loose_files.flag"
        flag.touch()
        call("release", "base", "HEAD", "--mepak")
        self.assertIn("archives disabled", call("install", "base", "install"))
        call("install", "base", "verify", "--full")
        self.assertTrue((data / "sp01b.mepak").exists())
        self.assertEqual((data / "sp01b/E0/plain/Test.upk").read_bytes(), package())
        call("release", "base", "HEAD")
        call("install", "base", "install")
        self.assertFalse((data / "sp01b.mepak").exists())
        self.assertFalse((data / "base.mepak").exists())
        self.assertTrue(flag.exists())
        call("install", "base", "verify", "--full")


if __name__ == "__main__":
    unittest.main()
