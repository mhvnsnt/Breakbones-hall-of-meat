#!/usr/bin/env python3
"""Tests for `driver.py make-session`.

The command is the work the AW tasks did by hand: copy the staging tool, stage
from the candidate, copy the candidate archive, and pin what was actually
staged.  These tests use a synthetic pack and a stub staging tool, never a
console and never game data.
"""

import json
import struct
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(REPO / "tools" / "console"))

import driver  # noqa: E402
import session as sessions  # noqa: E402
import support  # noqa: E402

TEMPLATE = REPO / "tools" / "console" / "sessions" / "att16.json"
TEMPLATE_17 = REPO / "tools" / "console" / "sessions" / "att17.json"


class MakeSessionTemplateTest(unittest.TestCase):
    """`make-session --template` on the att16 slot template, offline."""

    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="amr-att16-session."))
        self.tree = support.Tree(self.root)
        self.out = self.tree.out

    def make(self, *extra, template=True):
        args = ["make-session", "--base", str(self.root), "--out", str(self.out),
                "--session-name", "att16", "--archive", str(self.out / "build"),
                "--tree", "london=london:london-manifest.json",
                "--tree", "npc=npc:npc-manifest.json"] + list(extra)
        if template:
            args += ["--template", str(TEMPLATE)]
        return driver.main(args)

    def test_the_att16_template_pins_the_three_arms_in_slot_order(self):
        self.make()
        data = json.loads((self.out / "att16.json").read_text())
        self.assertEqual([a["name"] for a in data["arms"]],
                         ["fixed", "nomips", "attended"])
        self.assertEqual(data["stills"][2]["min_frame"], 750)
        self.assertEqual(data["stills"][2]["max_frame"], 860)
        # The mip A/B is one key on the same paced arm.
        nomips = [a for a in data["arms"] if a["name"] == "nomips"][0]
        fixed = [a for a in data["arms"] if a["name"] == "fixed"][0]
        self.assertEqual(nomips["keys"], [["scene_mips", "0"]])
        self.assertEqual(fixed["keys"], [])
        self.assertEqual(nomips["bit_match"], "fixed")
        self.assertEqual(nomips["expect"]["scene_mips"], 0)
        self.assertEqual(fixed["expect"]["scene_mips"], 1)
        self.assertEqual(nomips["expect"]["bisect"], {"scene_mips": "0"})
        # The pins are derived from the staged tree, not from the template.
        self.assertEqual(data["pack"]["pack_id"], self.tree.pack_id)
        self.assertEqual(data["candidate"]["revision"], "c" * 40)
        self.assertEqual(len(data["trees"]), 2)

    def test_the_session_binds_and_writes_ready(self):
        self.make()
        bindings = json.loads((self.out / "bindings.json").read_text())
        self.assertEqual(bindings["fixed"]["config_text"], support.DEFAULT_CFG)
        self.assertEqual(bindings["nomips"]["config_text"],
                         support.DEFAULT_CFG + "scene_mips 0\n")
        self.assertEqual(bindings["nomips"]["expected_shader_sizes"]["tex_lit_f_post"],
                         872)
        # The attended config is the live-pad block with pad_record (att15's
        # attended-run.cfg byte for byte).
        self.assertEqual(bindings["attended"]["config_text"],
                         "mode game\nautopilot 0\nstart checkpoint\nticks 40000\n"
                         "every 30\nprofile 0\nbitdump 0\npad_record 1\n"
                         "grade_mode post\nrender_scale 0.85\n")
        self.assertEqual(bindings["attended"]["pad_record"], "1")
        for name in ("fixed", "nomips", "attended"):
            self.assertTrue((self.out / (name + "-run.cfg")).exists(), name)
        ready = json.loads((self.out / "READY.json").read_text())
        self.assertEqual(ready["arm_order"], ["fixed", "nomips", "attended"])
        sequence = ready["one_slot"]["sequence"]
        self.assertIn("bind", sequence[0])
        self.assertIn("install nomips", " ".join(sequence))
        self.assertTrue(sequence[-1].endswith("summary"))
        self.assertIn("restore", sequence[-2])
        # The fixture has no build logs, so READY says so rather than claiming.
        self.assertFalse(ready["ready"])

    def test_a_template_shader_size_that_disagrees_is_refused(self):
        data = json.loads(TEMPLATE.read_text())
        for arm in data["arms"]:
            if arm["name"] == "fixed":
                arm["expect"]["expected_shader_sizes"]["tex_lit_f_post"] = 999
        bad = self.root / "bad-template.json"
        bad.write_text(json.dumps(data))
        with self.assertRaises(SystemExit) as caught:
            self.make("--template", str(bad), template=False)
        self.assertIn("999", str(caught.exception))

    def test_no_candidate_and_no_archive_is_refused(self):
        with self.assertRaises(SystemExit):
            driver.main(["make-session", "--base", str(self.root), "--out",
                         str(self.root / "elsewhere"), "--session-name", "x"])


class StageTreeTest(unittest.TestCase):
    """The London and NPC sets are staged here because the pack tool has no role
    for them (docs/DEPLOYMENT.md)."""

    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="amr-stage-tree."))
        self.base = self.root
        self.out = self.root / "session"
        self.out.mkdir()
        self.src = self.root / "amr-data" / "vita-skel-london"
        (self.src / "textures").mkdir(parents=True)
        for name in driver.LONDON_MESHES + driver.LONDON_ANIMS:
            (self.src / name).write_bytes(vsk(b"AliceL_Skin_DM" if name == "alice.vsk"
                                              else b"") + name.encode())
        for name in ("AliceL_Skin_DM.vtex", "Noise_Clouds_A.vtex"):
            (self.src / "textures" / name).write_bytes(b"vtex-" + name.encode())

    def test_stage_london_carries_the_meshes_clips_and_named_textures(self):
        manifest = driver.stage_tree(self.out, self.base, "london", "abc123")
        self.assertEqual(manifest["destination"], "ux0:/data/amr/alice-london")
        names = sorted(e["path"].rsplit("/", 1)[1] for e in manifest["entries"])
        self.assertEqual(names, sorted(list(driver.LONDON_MESHES) +
                                       list(driver.LONDON_ANIMS) +
                                       ["AliceL_Skin_DM.vtex"]))
        # An unreferenced texture is recorded as omitted, never copied.
        self.assertEqual(manifest["omitted"], ["Noise_Clouds_A.vtex"])
        self.assertFalse((self.out / "london/data/amr/alice-london/textures/"
                          "Noise_Clouds_A.vtex").exists())
        self.assertEqual(manifest["files"], 9)
        self.assertEqual(manifest["bytes"],
                         sum(e["size"] for e in manifest["entries"]))
        self.assertEqual(manifest["set_id"], driver._set_id(manifest["entries"]))
        self.assertEqual(manifest["source"]["revision"], "abc123")

    def test_stage_npc_copies_the_converter_output_whole(self):
        src = self.base / "amr-data" / "vita-npc"
        (src / "textures").mkdir(parents=True)
        (src / "npc.manifest").write_bytes(b"rows\n")
        (src / "SK_Orphan_BoyA.vsk").write_bytes(b"mesh")
        (src / "SK_Orphan_BoyA_Idle.van").write_bytes(b"clip")
        (src / "textures" / "CH_Boy_HeadA_DM.vtex").write_bytes(b"tex")
        manifest = driver.stage_tree(self.out, self.base, "npc", "abc123")
        self.assertEqual(manifest["destination"], "ux0:/data/amr/vita-npc")
        self.assertEqual(manifest["files"], 4)
        roles = {e["path"].rsplit("/", 1)[1]: e["role"] for e in manifest["entries"]}
        self.assertEqual(roles["SK_Orphan_BoyA.vsk"], "npc.mesh.vsk")
        self.assertEqual(roles["SK_Orphan_BoyA_Idle.van"], "npc.anim.van")
        self.assertEqual(roles["CH_Boy_HeadA_DM.vtex"], "npc.texture.vtex")
        self.assertEqual(roles["npc.manifest"], "npc.manifest")


def vsk(texture: bytes) -> bytes:
    """The smallest VSK1 header _vsk_textures reads: one texture name."""
    data = bytearray(128)
    data[0:4] = b"VSK1"
    struct.pack_into("<I", data, 32, 1 if texture else 0)   # texture count
    struct.pack_into("<I", data, 80, 96)                    # offset table
    struct.pack_into("<I", data, 84, 100)                   # string pool
    if texture:
        struct.pack_into("<I", data, 96, 0)
        data[100:100 + len(texture) + 1] = texture + b"\0"
    return bytes(data)


REVISION = "9f" * 32
PACK_ID = "a" * 64


def fake_host(root: Path, mode: str = "good") -> Path:
    """A stand-in for the candidate's host build: `amr_world` and the body cook.

    `mode` picks what the game path prints: `good` accepts both caches,
    `fallback` builds the collision world, `blob-miss` reads one package from
    its file."""
    host = Path(root) / "host"
    host.mkdir(parents=True, exist_ok=True)
    head = '''#!__PY__
import struct, sys
REV = "__REV__"
PACK = "__PACK__"
argv = sys.argv[1:]
if "--cook-collision" in argv:
    dest = argv[argv.index("--cook-collision") + 1]
    rev = REV.encode()
    pid = PACK.encode()
    ident = struct.pack("<I", len(rev)) + rev + struct.pack("<I", len(pid)) + pid
    blocks = 6
    total = 144 + len(ident) + blocks * 12 + blocks
    raw = bytearray(total)
    raw[:4] = b"ACC1"
    struct.pack_into("<I", raw, 4, 3)
    struct.pack_into("<I", raw, 8, 144)
    struct.pack_into("<I", raw, 12, total)
    struct.pack_into("<I", raw, 16, len(ident))
    struct.pack_into("<I", raw, 136, len(ident))
    struct.pack_into("<I", raw, 140, blocks)
    raw[144:144 + len(ident)] = ident
    for i in range(blocks):
        struct.pack_into("<3I", raw, 144 + len(ident) + i * 12, 1, 1, 0)
    open(dest, "wb").write(raw)
    print("collision: 1 triangles, 1 BVH nodes, 0.00 MB; path build fallback (cook)")
    sys.exit(0)
packages = argv[0]
'''
    modes = {
        "good": '''
print("collision: 1 triangles, 1 BVH nodes, 0.00 MB; path cooked "
      + packages + "/../collision/world.acc")
print("body blob: 9/9 packages use AMB1 (pack id aaaaaaaa, core revision "
      + REV[:8] + "), no fallbacks")
''',
        "fallback": '''
print("collision: 1 triangles, 1 BVH nodes, 0.00 MB; path build fallback "
      "(cache absent)")
print("body blob: 9/9 packages use AMB1 (pack id aaaaaaaa, core revision "
      + REV[:8] + "), no fallbacks")
''',
        "blob-miss": '''
print("collision: 1 triangles, 1 BVH nodes, 0.00 MB; path cooked "
      + packages + "/../collision/world.acc")
print("body blob: 8/9 packages use AMB1 (pack id aaaaaaaa, core revision "
      + REV[:8] + "), package file for Engine(absent)")
''',
    }
    world = (head + modes[mode]).replace("__PY__", sys.executable) \
        .replace("__REV__", REVISION).replace("__PACK__", PACK_ID)
    (host / "amr_world").write_text(world)
    cook = '''#!__PY__
import os, struct, sys
REV = "__REV__"
PACK = "__PACK__"
argv = sys.argv[1:]
out = argv[argv.index("--out") + 1]
os.makedirs(out, exist_ok=True)
ident = (REV + PACK).encode()
for name in ("Core", "Engine", "AliceGame"):
    raw = bytearray(144 + 8 + len(ident))
    raw[:4] = b"AMB1"
    struct.pack_into("<I", raw, 4, 2)
    raw[8:72] = REV.encode()
    raw[72:136] = PACK.encode()
    open(out + "/" + name + ".amb", "wb").write(raw)
print("cooked 3 package(s), 0 failed: 1 exports (1 field bodies, 0 prefixes), "
      "1.00 MB raw -> 1.00 MB stored (100.0%), written")
'''.replace("__PY__", sys.executable).replace("__REV__", REVISION) \
        .replace("__PACK__", PACK_ID)
    (host / "amr_body_cook").write_text(cook)
    for name in ("amr_world", "amr_body_cook"):
        (host / name).chmod(0o755)
    return host


class CacheCookTest(unittest.TestCase):
    """The two caches whose identity includes the core revision (att16's miss)."""

    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="amr-cache-cook."))
        self.base = self.root
        self.out = self.root / "session"
        self.out.mkdir()
        self.packages = self.root / "amr-data" / "packages"
        self.packages.mkdir(parents=True)
        for name in ("Core", "Engine", "AliceGame"):
            (self.packages / (name + ".upk")).write_bytes(b"upk-" + name.encode())

    def test_the_cook_writes_a_v3_draft_and_revision_bound_blobs(self):
        host = fake_host(self.root)
        cooks = driver.cook_caches(self.out, self.base, host, self.packages)
        self.assertEqual(cooks["core_revision"], REVISION)
        self.assertEqual(cooks["blobs"], 3)
        raw = (self.out / "cook/draft.acc").read_bytes()
        self.assertEqual(raw[:4], b"ACC1")
        self.assertEqual(struct.unpack_from("<I", raw, 4)[0], 3)
        self.assertIn(REVISION.encode(), raw)
        for name in ("Core", "Engine", "AliceGame"):
            head = (self.out / "cook/body-cache" / (name + ".amb")).read_bytes()[:136]
            self.assertEqual(head[:4], b"AMB1")
            self.assertEqual(head[8:72].decode(), REVISION)
        self.assertTrue((self.out / "build/collision-cook.log").exists())
        self.assertTrue((self.out / "build/body-cook.log").exists())

    def test_the_staged_check_accepts_a_cooked_pack(self):
        host = fake_host(self.root, "good")
        (self.out / "pack/data/amr/collision").mkdir(parents=True)
        (self.out / "pack/data/amr/packages").mkdir(parents=True)
        (self.out / "pack/data/amr/collision/world.acc").write_bytes(
            support.acc1(version=3, revision=REVISION, pack_id=PACK_ID))
        result = driver.check_staged_caches(self.out, host, self.base)
        self.assertTrue(result["collision"].endswith("collision/world.acc"))
        self.assertEqual((result["blob_used"], result["blob_packages"]), (9, 9))
        self.assertEqual(result["core_revision"], REVISION)

    def test_the_staged_check_refuses_the_builder_path(self):
        host = fake_host(self.root, "fallback")
        (self.out / "pack/data/amr/collision").mkdir(parents=True)
        (self.out / "pack/data/amr/packages").mkdir(parents=True)
        (self.out / "pack/data/amr/collision/world.acc").write_bytes(
            support.acc1(version=3, revision=REVISION, pack_id=PACK_ID))
        with self.assertRaises(SystemExit) as caught:
            driver.check_staged_caches(self.out, host, self.base)
        self.assertIn("collision cache", str(caught.exception))

    def test_the_staged_check_refuses_a_package_file_fallback(self):
        host = fake_host(self.root, "blob-miss")
        (self.out / "pack/data/amr/collision").mkdir(parents=True)
        (self.out / "pack/data/amr/packages").mkdir(parents=True)
        (self.out / "pack/data/amr/collision/world.acc").write_bytes(
            support.acc1(version=3, revision=REVISION, pack_id=PACK_ID))
        with self.assertRaises(SystemExit) as caught:
            driver.check_staged_caches(self.out, host, self.base)
        self.assertIn("AMB1", str(caught.exception))

    def test_a_blob_cooked_for_another_revision_is_refused(self):
        host = fake_host(self.root)
        # A body cook that stamps a different revision: the pin would catch it
        # at bind, but make-session refuses it before the pack is staged.
        script = (host / "amr_body_cook").read_text().replace(REVISION, "11" * 32)
        (host / "amr_body_cook").write_text(script)
        with self.assertRaises(SystemExit) as caught:
            driver.cook_caches(self.out, self.base, host, self.packages)
        self.assertIn("core revision", str(caught.exception))


class BodyPinTest(unittest.TestCase):
    """The AMB1 pins: identity, the startup coverage, and a stale cook."""

    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="amr-body-pin."))
        self.tree = support.Tree(self.root)

    def session(self, blobs=(("Core", "ab" * 32),), startup=("Core",),
                pin_revision=None):
        pack = self.tree.pack
        manifest = json.loads((pack / "manifest.json").read_text())
        for name, revision in blobs:
            rel = "data/amr/packages/" + name + ".amb"
            ident = (revision + self.tree.pack_id).encode()
            data = bytearray(152 + len(ident))
            data[:4] = b"AMB1"
            data[8:72] = revision.encode()
            data[72:136] = self.tree.pack_id.encode()
            rec = support.write_file(pack / rel, bytes(data))
            rec.update({"path": rel, "role": "cache.body", "required": False,
                        "diagnostic": False, "generated": True,
                        "source": "cook"})
            manifest["entries"].append(rec)
        for name in startup:
            rel = "data/amr/packages/" + name + ".upk"
            rec = support.write_file(pack / rel, b"upk-" + name.encode())
            rec.update({"path": rel, "role": "package.startup", "required": True,
                        "diagnostic": False, "generated": False, "source": "game"})
            manifest["entries"].append(rec)
        (pack / "manifest.json").write_text(json.dumps(manifest))
        data = json.loads(json.dumps(self.tree.session.data))
        data["pack"]["verified"] = len(
            [e for e in manifest["entries"] if e["role"] != "config.run"])
        data["pack"]["bodies"] = {
            "count": len(blobs),
            "bytes": sum((pack / "data/amr/packages" / (n + ".amb")).stat().st_size
                         for n, _ in blobs),
            "core_revision": pin_revision if pin_revision is not None else
            (blobs[0][1] if blobs else ""),
            "packages": sorted(n for n, _ in blobs),
        }
        data["pack"]["core_revision"] = support.CORE_REVISION
        s = sessions.Session(sessions.normalise(data), self.tree.out / "session.json")
        data["expected_files"] = len(s.entries())
        return sessions.Session(sessions.normalise(data), self.tree.out / "session.json")

    def test_a_bound_blob_set_verifies(self):
        s = self.session(blobs=[("Core", support.CORE_REVISION)])
        s.data["pack"]["core_revision"] = support.CORE_REVISION
        summary = s.verify()
        self.assertEqual(summary["files"], len(s.entries()))

    def test_a_blob_from_another_revision_is_refused(self):
        s = self.session(blobs=[("Core", "11" * 32)],
                         pin_revision="11" * 32)
        # The two caches must agree on the core revision.
        with self.assertRaises(sessions.SessionError) as caught:
            s.verify()
        self.assertIn("core revision", str(caught.exception))

    def test_a_startup_package_without_a_blob_is_refused(self):
        s = self.session(blobs=[("Core", support.CORE_REVISION)],
                         startup=("Core", "Engine"),
                         pin_revision=support.CORE_REVISION)
        with self.assertRaises(sessions.SessionError) as caught:
            s.verify()
        self.assertIn("Engine", str(caught.exception))


class MakeSessionAtt17Test(unittest.TestCase):
    """The att17 template: one measured arm plus the attended session, and no
    prebuilt collision draft (make-session cooks both caches)."""

    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="amr-att17-session."))
        self.tree = support.Tree(self.root)
        self.out = self.tree.out

    def make(self):
        return driver.main([
            "make-session", "--base", str(self.root), "--out", str(self.out),
            "--session-name", "att17", "--archive", str(self.out / "build"),
            "--tree", "london=london:london-manifest.json",
            "--tree", "npc=npc:npc-manifest.json",
            "--template", str(TEMPLATE_17)])

    def test_the_two_arms_and_the_startup_phases_are_pinned(self):
        self.make()
        data = json.loads((self.out / "att17.json").read_text())
        self.assertEqual([a["name"] for a in data["arms"]], ["fixed", "attended"])
        self.assertEqual(data["expect"]["startup_phases"],
                         ["load", "link", "instantiate", "collision", "startup"])
        self.assertTrue(data["expect"]["require_scene_mips"])
        # The template carries no draft: the caches come from the candidate.
        self.assertNotIn("collision", {k for k in data if k != "pack"})
        self.assertNotIn("draft", json.dumps(data["pack"]["collision"]))
        self.assertEqual(data["pack"]["pack_id"], self.tree.pack_id)
        ready = json.loads((self.out / "READY.json").read_text())
        sequence = ready["one_slot"]["sequence"]
        self.assertIn("install fixed", " ".join(sequence))
        self.assertIn("install attended", " ".join(sequence))
        self.assertNotIn("nomips", " ".join(sequence))
        self.assertIn("restore --full", " ".join(sequence))
        self.assertIn("restore_policy", ready["one_slot"])


class MakeSessionTest(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="amr-make-session."))
        self.tree = support.Tree(self.root)
        # The staged pack the stub tool will "produce" already exists.
        self.stub = self.root / "stage-stub.py"
        self.stub.write_text("import sys\nprint('stub stage-pack', sys.argv[1:])\n")

    def test_it_builds_a_session_from_the_staged_tree(self):
        out = self.tree.out
        self.assertEqual(driver.main([
            "make-session", "--base", str(self.root), "--out", str(out),
            "--session-name", "made", "--archive", str(out / "build"),
            "--tree", "london=london:london-manifest.json",
            "--tree", "npc=npc:npc-manifest.json",
        ]), 0)
        path = out / "made.json"
        data = json.loads(path.read_text())
        self.assertEqual(data["session"], "made")
        self.assertEqual(data["pack"]["pack_id"], self.tree.pack_id)
        self.assertEqual(data["pack"]["shader_entries"], 14)
        self.assertEqual(data["pack"]["scene"]["sha256"], support.sha(self.tree.scene))
        self.assertEqual(data["pack"]["collision"]["core_revision"], support.CORE_REVISION)
        self.assertEqual(data["candidate"]["revision"], "c" * 40)
        self.assertEqual([t["name"] for t in data["trees"]], ["london", "npc"])
        self.assertEqual(data["expected_files"], 54)
        # The pins the command derived are the pins verify() accepts.
        s = sessions.Session(sessions.normalise(data), path)
        self.assertEqual(s.verify()["files"], 54)
        # A new session installs the same way: the arm list is what the caller
        # adds (no arms invented here).
        self.assertEqual(data["arms"], [])

    def test_stage_pack_copies_and_runs_the_tool(self):
        out = self.tree.out
        tools = self.root / "tools"
        tools.mkdir()
        stub = tools / "stage-stub.py"
        stub.write_text(self.stub.read_text())
        for name in ("collision_cook_format.py", "body_blob_format.py",
                     "amr_unpack.py"):
            (tools / name).write_text("# sibling module %s\n" % name)
        driver.main([
            "make-session", "--base", str(self.root), "--out", str(out),
            "--session-name", "staged", "--archive", str(out / "build"),
            "--stage-pack", "--stage-tool", str(stub),
            "--tree", "london=london:london-manifest.json",
        ])
        self.assertTrue((out / "stage-pack.py").exists())
        self.assertEqual((out / "stage-pack.py").read_text(), stub.read_text())
        # The staging tool imports its siblings (the ACC1 and AMB1 formats); the
        # session directory is self-contained, so they travel with it.
        for name in ("collision_cook_format.py", "body_blob_format.py",
                     "amr_unpack.py"):
            self.assertEqual((out / name).read_text(),
                             "# sibling module %s\n" % name)
        data = json.loads((out / "staged.json").read_text())
        self.assertEqual(data["pack"]["pack_id"], self.tree.pack_id)
        # The archive's three records were copied, and nothing else.
        self.assertTrue((out / "build/result.json").exists())
        self.assertTrue((out / "build/vita/eboot.bin").exists())
        self.assertTrue((out / "build/vita/amr_vita.velf").exists())

    def test_a_missing_archive_is_refused(self):
        with self.assertRaises(SystemExit):
            driver.main([
                "make-session", "--base", str(self.root), "--out",
                str(self.root / "elsewhere"), "--session-name", "broken",
                "--archive", str(self.root / "no-such-build"),
            ])


if __name__ == "__main__":
    unittest.main()
