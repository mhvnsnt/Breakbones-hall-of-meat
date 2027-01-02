"""Synthetic host-side fixture tree and fake device for the console tests.

Nothing here touches a console: the fake FTP server is a dict, the launch port
is a recorder, and the "log" is generated from the same line formats the device
prints (the real logs under amr-data/console-att* supplied the formats).
"""

from __future__ import annotations

import hashlib
import json
import struct
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "tools" / "console"))

import session as sessions  # noqa: E402

SHADER_BYTES = {
    "tex_v": 360, "tex_f": 456, "tex_lit_v": 380, "tex_vc_v": 384, "tex_char_v": 652,
    "tex_lit_f": 1064, "tex_char_f": 940,
    "tex_lit_f_lean": 1112, "tex_char_f_lean": 996,
    "tex_lit_f_post": 872, "tex_char_f_post": 756, "grade_post_f": 424,
    "tex_lit_f_nograde": 960, "tex_char_f_nograde": 828,
}
COMMON = {"tex_v": 360, "tex_f": 456, "tex_lit_v": 380, "tex_vc_v": 384, "tex_char_v": 652}
SHADER_SIZES = {
    "fragment": {**COMMON, "tex_lit_f": 1064, "tex_char_f": 940},
    "fragment_lean": {**COMMON, "tex_lit_f_lean": 1112, "tex_char_f_lean": 996},
    "post": {**COMMON, "tex_lit_f_post": 872, "tex_char_f_post": 756,
             "grade_post_f": 424},
    "off": {**COMMON, "tex_lit_f_nograde": 960, "tex_char_f_nograde": 828},
}
MODE_FRAGMENTS = {
    "post": [["tex_lit_f_post.gxp", None], ["tex_char_f_post.gxp", None],
             ["grade_post_f.gxp", None]],
    "fragment": [["tex_lit_f.gxp", None], ["tex_char_f.gxp", None]],
    "fragment_lean": [["tex_lit_f_lean.gxp", None], ["tex_char_f_lean.gxp", None]],
    "off": [["tex_lit_f_nograde.gxp", None], ["tex_char_f_nograde.gxp", None]],
}
CORE_REVISION = "fe2a566551e22dedd97de91fa7af23147627c9c4dcc141dfebd5b991bbf0b9c8"


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def set_id(entries) -> str:
    h = hashlib.sha256()
    for e in sorted(entries, key=lambda x: x["path"]):
        h.update(e["path"].encode() + b"\0" + bytes.fromhex(e["sha256"]) + b"\n")
    return h.hexdigest()


def acc1(blocks=6, version=3, revision=CORE_REVISION, pack_id="p" * 64) -> bytes:
    """An ACC1 v3 header as the cook writes it: the identity at 144 is two
    length-prefixed strings (core revision, then content id), then the ordered
    level names; six block descriptors follow."""
    rev = revision.encode()
    pid = pack_id.encode()
    ident = (struct.pack("<I", len(rev)) + rev + struct.pack("<I", len(pid)) + pid)
    total = 144 + len(ident) + blocks * 12 + blocks
    raw = bytearray(total)
    raw[:4] = b"ACC1"
    struct.pack_into("<I", raw, 4, version)
    struct.pack_into("<I", raw, 8, 144)
    struct.pack_into("<I", raw, 12, total)
    struct.pack_into("<I", raw, 16, len(ident))
    struct.pack_into("<I", raw, 136, len(ident))
    struct.pack_into("<I", raw, 140, blocks)
    raw[144:144 + len(ident)] = ident
    for i in range(blocks):
        struct.pack_into("<3I", raw, 144 + len(ident) + i * 12, 1, 1, 0)
    return bytes(raw)


def write_file(path: Path, data: bytes) -> dict:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return {"sha256": sha(data), "size": len(data)}


DEFAULT_CFG = ("mode game\nautopilot paced\nstart checkpoint\nticks 900\nevery 30\n"
               "dt 1/30\nprofile 0\nroute chapter1_progress\nbitdump 1\n")

STILLS = [
    {"name": "s1", "what": "corridor",
     "witness": "route chapter1_progress stop 4/16 corner", "frame": 89},
    {"name": "s2", "what": "bedroom",
     "witness": "route chapter1_progress stop 9/16 context room", "frame": 218},
    {"name": "s3", "what": "end of route: pawn parked",
     "witness": "render pose f779", "frame": 780, "min_frame": 750,
     "max_frame": 860},
]

ARMS = [
    {"name": "normal", "kind": "paced", "ticks": 900, "profile": 0, "bitdump": 1,
     "autopilot": "paced", "route": "chapter1_progress", "dt": "1/30",
     "pad_record": 0, "grade_mode": "post", "scale": 0.85,
     "audit": ["normal", 1, 0], "stills": True, "ingame": False,
     "capture": False, "keys": [],
     "end_marker": ["autoexit file present", "game result"], "run_window": 240,
     "poll_interval": 1.0, "slot_reserve": 330, "bit_match": None},
    {"name": "nocull", "kind": "paced", "ticks": 900, "profile": 0, "bitdump": 1,
     "autopilot": "paced", "route": "chapter1_progress", "dt": "1/30",
     "pad_record": 0, "grade_mode": "post", "scale": 0.85,
     "audit": ["normal", 0, 0], "stills": True, "ingame": False,
     "capture": False,
     "keys": [["scene_cull", "0"]],
     "end_marker": ["autoexit file present", "game result"], "run_window": 240,
     "poll_interval": 1.0, "slot_reserve": 330, "bit_match": "normal"},
    {"name": "white", "kind": "paced", "ticks": 900, "profile": 0, "bitdump": 1,
     "autopilot": "paced", "route": "chapter1_progress", "dt": "1/30",
     "pad_record": 0, "grade_mode": "post", "scale": 0.85,
     "audit": ["white", 1, 0], "stills": True, "ingame": False,
     "capture": False,
     "keys": [["render_audit", "white"]],
     "end_marker": ["autoexit file present", "game result"], "run_window": 240,
     "poll_interval": 1.0, "slot_reserve": 330, "bit_match": "normal"},
    {"name": "attended", "kind": "attended", "ticks": 40000, "profile": 0,
     "bitdump": 0, "autopilot": "0", "route": "", "dt": "", "pad_record": 1,
     "grade_mode": "post", "scale": 0.85, "audit": ["normal", 1, 0],
     "stills": False, "ingame": True, "capture": True,
     "keys": [["grade_mode", "post"], ["render_scale", "0.85"]],
     "end_marker": ["game result"], "run_window": 900, "poll_interval": 20,
     "slot_reserve": 1080, "bit_match": None},
]


class Tree:
    """A staged pack + London/NPC trees + candidate archive + session file."""

    def __init__(self, root: Path, arms=None, ticks=900):
        self.root = Path(root)
        self.out = self.root / "console-test"
        self.arms = arms or ARMS
        self.ticks = ticks
        self.out.mkdir(parents=True, exist_ok=True)
        self.pack = self.out / "pack"
        self.london = self.out / "london"
        self.npc = self.out / "npc"
        self.build = self.out / "build"
        for d in (self.pack / "data/amr/collision", self.pack / "app/shaders",
                  self.pack / "data/amr/vita-textures", self.build / "vita"):
            d.mkdir(parents=True, exist_ok=True)
        self.pack_id = "a" * 64
        self._pack()
        self._trees()
        self._candidate()
        self.session = self._session()

    # -- staged files -----------------------------------------------------
    def _entry(self, rel, data, role, root, **extra):
        rec = write_file(root / rel, data)
        rec.update({"path": rel, "role": role, "required": True, "diagnostic": False,
                    "generated": False, "source": "fixture"})
        rec.update(extra)
        return rec

    def _pack(self):
        entries = []
        scene = b"bn-scene-fixture" + bytes(64)
        entries.append(self._entry("data/amr/Chapter1_L1.vsc", scene, "scene.vsc", self.pack))
        entries.append(self._entry("data/amr/pack-id", (self.pack_id + "\n").encode(),
                                   "config.pack_id", self.pack))
        raw = acc1(pack_id=self.pack_id)
        entries.append(self._entry("data/amr/collision/world.acc", raw,
                                   "collision.cooked", self.pack))
        atlas = b"baked-rgb9e5-atlas"
        entries.append(self._entry("data/amr/vita-textures/Chapter1_L1_Irradiance_0.vtex",
                                   atlas, "scene.texture", self.pack))
        probes = b"probe-grid"
        entries.append(self._entry("data/amr/vita-textures/irradiance.probes", probes,
                                   "scene.probes", self.pack))
        for name, size in SHADER_BYTES.items():
            entries.append(self._entry("app/shaders/" + name + ".gxp",
                                       ("gxp-" + name).encode().ljust(size, b"\0"),
                                       "shader.app", self.pack,
                                       format={"kind": "gxp"}))
        entries.append(self._entry("data/amr/run.cfg", b"mode game\n", "config.run", self.pack))
        self.shaders = {e["path"]: {"sha256": e["sha256"], "bytes": e["size"]}
                        for e in entries if e["role"] == "shader.app"}
        manifest = {"entries": entries, "source": {"revision": "c" * 40,
                                                   "revision_source": "git",
                                                   "worktree_dirty": False},
                    "pack_id": self.pack_id, "identity": {}, "missing": [],
                    "omissions": [], "stage_errors": [], "manifest_format": 3,
                    "tool": "fixture"}
        (self.pack / "manifest.json").write_text(json.dumps(manifest, indent=1))
        dirs = ["ux0:/data/amr", "ux0:/data/amr/packages",
                "ux0:/data/amr/vita-textures", "ux0:/data/amr/alice",
                "ux0:/data/amr/alice/textures", "ux0:/data/amr/vita-audio",
                "ux0:/data/amr/vita-audio/files", "ux0:/app/AMRV00001/shaders",
                "ux0:/data/amr/collision"]
        (self.pack / "deployment-plan.json").write_text(json.dumps(
            {"mkdir": {"required_directories": dirs},
             "plan_format": 2, "files": entries}))
        self.scene = scene
        self.atlas = atlas
        self.probes = probes
        self.collision = raw

    def _tree(self, root: Path, name: str, destination: str, files: dict) -> dict:
        entries = []
        for rel, data in files.items():
            rec = write_file(root / rel, data)
            rec.update({"path": rel, "role": name + ".file",
                        "remote": "ux0:/" + rel})
            entries.append(rec)
        doc = {"entries": entries, "files": len(entries),
               "bytes": sum(e["size"] for e in entries),
               "set_id": set_id(entries), "destination": destination,
               "counts": {}}
        (root / (name + "-manifest.json")).write_text(json.dumps(doc, indent=1))
        return doc

    def _trees(self):
        london_files = {}
        for n in ("alice.vsk", "alice_skirt.vsk", "alice_bow.vsk", "alice_ribbon.vsk",
                  "alice_hair.vsk", "alice_idle.van", "alice_run.van", "alice_walk.van"):
            london_files["data/amr/alice-london/" + n] = ("london-" + n).encode()
        for n in ("AliceL_Skin_DM", "AliceW_Eye_DM", "AliceL_Cloth_DM"):
            london_files["data/amr/alice-london/textures/%s.vtex" % n] = \
                ("tex-" + n).encode()
        for i in range(2):
            london_files["data/amr/alice-london/textures/Extra%d.vtex" % i] = \
                ("extra%d" % i).encode()
        self.london_doc = self._tree(self.london, "london",
                                     "ux0:/data/amr/alice-london", london_files)
        self.npc_out = self.npc
        npc_files = {"data/amr/vita-npc/npc.manifest": b"rows\n"}
        for i in range(5):
            npc_files["data/amr/vita-npc/SK_Npc%d.vsk" % i] = ("mesh%d" % i).encode()
        for i in range(8):
            npc_files["data/amr/vita-npc/npc%d.van" % i] = ("clip%d" % i).encode()
        for i in range(8):
            npc_files["data/amr/vita-npc/textures/T%d.vtex" % i] = ("npctex%d" % i).encode()
        self.npc_doc = self._tree(self.npc, "npc", "ux0:/data/amr/vita-npc", npc_files)

    def _candidate(self):
        eboot = b"candidate-eboot" * 8
        velf = b"candidate-self" * 8
        (self.build / "vita/eboot.bin").write_bytes(eboot)
        (self.build / "vita/amr_vita.velf").write_bytes(velf)
        info = {"source": "c" * 40, "eboot_sha256": sha(eboot),
                "self_sha256": sha(velf), "self_bytes": len(velf)}
        (self.build / "result.json").write_text(json.dumps(info, indent=1))
        self.eboot = eboot
        self.velf = velf

    # -- session ----------------------------------------------------------
    def _session(self, **overrides) -> "sessions.Session":
        data = {
            "session": "fixture",
            "base": str(self.root),
            "out": str(self.out.relative_to(self.root)),
            "state": "receipt.json",
            "slot": {"file": "slot.json", "owner": "AMR"},
            "device": {"host": "127.0.0.1", "ftp_port": 1337, "launch_port": 1338,
                       "app": "AMRV00001", "data_root": "ux0:/data/amr",
                       "app_root": "ux0:/app/AMRV00001",
                       "log": "ux0:/data/amr/amr.log",
                       "config": "ux0:/data/amr/run.cfg",
                       "marker": "ux0:/data/amr/autoexit"},
            "candidate": {"revision": "c" * 40, "archive": "build",
                          "eboot_sha256": sha(self.eboot),
                          "self_sha256": sha(self.velf)},
            "pack": {
                "root": "pack", "manifest": "manifest.json",
                "revision": "c" * 40, "pack_id": self.pack_id,
                "verified": len([e for e in json.loads(
                    (self.pack / "manifest.json").read_text())["entries"]
                    if e["role"] != "config.run"]),
                "scene": {"sha256": sha(self.scene), "bytes": len(self.scene),
                          "textures": 57},
                "shaders": self.shaders, "shader_entries": len(self.shaders),
                "shader_sizes": SHADER_SIZES,
                "mode_fragments": MODE_FRAGMENTS,
                "pack_id_file": {"path": "data/amr/pack-id",
                                 "sha256": sha((self.pack_id + "\n").encode())},
                "collision": {"path": "data/amr/collision/world.acc",
                              "sha256": sha(self.collision),
                              "bytes": len(self.collision),
                              "pack_id": self.pack_id,
                              "core_revision": CORE_REVISION, "version": 3},
                "atlas": {"path": "data/amr/vita-textures/Chapter1_L1_Irradiance_0.vtex",
                          "sha256": sha(self.atlas), "bytes": len(self.atlas)},
                "probes": {"path": "data/amr/vita-textures/irradiance.probes",
                           "sha256": sha(self.probes), "bytes": len(self.probes)},
                "legacy": ["data/amr/vita-textures/NormalizedAverageColor0_100.vtex"],
            },
            "trees": [
                {"name": "london", "root": "london", "manifest": "london-manifest.json",
                 "destination": "ux0:/data/amr/alice-london",
                 "set_id": self.london_doc["set_id"], "files": self.london_doc["files"],
                 "bytes": self.london_doc["bytes"],
                 "required": ["alice.vsk", "alice_run.van"]},
                {"name": "npc", "root": "npc", "manifest": "npc-manifest.json",
                 "destination": "ux0:/data/amr/vita-npc",
                 "set_id": self.npc_doc["set_id"], "files": self.npc_doc["files"],
                 "bytes": self.npc_doc["bytes"], "required": ["npc.manifest"]},
            ],
            "expected_files": 0,  # filled below
            "required_directories": ["ux0:/data/amr", "ux0:/data/amr/packages",
                                     "ux0:/app/AMRV00001/shaders",
                                     "ux0:/data/amr/collision"],
            "defaults": {"cfg": DEFAULT_CFG},
            "stills": STILLS,
            "bit": {"ref_arm": "normal", "rows": self.ticks,
                    "host_ref": "build/bit-run.log"},
            "time_guard": 240,
            "expect": {"still_tolerance": 150, "scene_textures": 57,
                       "submitted_draws": 78, "npc_rows": 8, "read_window": 16384},
            "prior_receipts": [],
            "arms": [],
        }
        for arm in self.arms:
            spec = dict(arm)
            spec["expect"] = {"audit": list(arm["audit"]),
                              "grade_mode": arm["grade_mode"],
                              "scale": arm["scale"],
                              "expected_shader_sizes": SHADER_SIZES[arm["grade_mode"]],
                              "bit_match": arm["bit_match"]}
            data["arms"].append(spec)
        data.update(overrides)
        s = sessions.Session(sessions.normalise(data), self.out / "session.json")
        data["expected_files"] = len(s.entries())
        s = sessions.Session(sessions.normalise(data), self.out / "session.json")
        (self.out / "session.json").write_text(json.dumps(data, indent=1))
        return s

    def save(self, **overrides):
        self.session = self._session(**overrides)
        return self.session

    def write_slot(self, seconds=7200, owner="AMR", verified=True):
        (self.out / "slot.json").write_text(json.dumps(
            {"owner": owner, "alice_return_verified": verified,
             "deadline_epoch": __import__("time").time() + seconds,
             "started_epoch": 0.0, "note": "fixture"}))


# ---------------------------------------------------------------------------
# fake device
# ---------------------------------------------------------------------------
class FakeFTP:
    """The smallest FTP the driver uses: LIST, RETR, STOR, CWD, MKD, DELE.

    The store lives in one object per factory so prepare/install/restore all see
    the same device."""

    def __init__(self, store):
        self.store = store
        self.last = 0
        self.interval = 0.5
        self.ftp = self
        self.broken = False
        self.ops = []

    def __enter__(self):
        return self

    def __exit__(self, *a):
        return False

    def record(self, event, **fields):
        self.ops.append((event, fields))

    def cwd(self, p):
        if p not in self.store["dirs"]:
            raise AssertionError("550 no such directory " + p)

    def mkd(self, p):
        if p in self.store["dirs"]:
            raise AssertionError("550 directory exists")
        self.store["dirs"].add(p)

    def delete(self, p):
        if p not in self.store["files"]:
            raise AssertionError("550 no such file " + p)
        del self.store["files"][p]

    def execute(self, op, remote, local=None):
        if op == "list":
            parent = remote.rstrip("/")
            return "\n".join(
                "file " + p.rsplit("/", 1)[1]
                for p in sorted(self.store["files"])
                if p.rsplit("/", 1)[0] == parent)
        if op == "get":
            if remote not in self.store["files"]:
                raise AssertionError("550 no such file " + remote)
            Path(local).write_bytes(self.store["files"][remote])
            return
        if op == "put":
            self.store["files"][remote] = Path(local).read_bytes()
            return
        raise AssertionError(op)


class Factory:
    def __init__(self):
        self.store = {"files": {}, "dirs": {"ux0:/data/amr", "ux0:/app/AMRV00001"}}
        self.sessions = []

    def __call__(self, **kwargs):
        f = FakeFTP(self.store)
        self.sessions.append(f)
        return f

    def put(self, remote, data: bytes):
        self.store["files"][remote] = data

    def get(self, remote) -> bytes:
        return self.store["files"][remote]

    def has(self, remote) -> bool:
        return remote in self.store["files"]


class LaunchSocket:
    sent = []

    def __enter__(self):
        return self

    def __exit__(self, *a):
        return False

    def sendall(self, data):
        LaunchSocket.sent.append(data)

    def shutdown(self, *a):
        pass

    def recv(self, n):
        return b"launch AMR"


class FakeSocketModule:
    SHUT_WR = 1

    @staticmethod
    def create_connection(address, timeout=None, source_address=None):
        # Same signature as socket.create_connection: the address is one
        # (host, port) tuple. A (host, port, timeout=) call must fail here, as it
        # did on the real device at att16.
        assert isinstance(address, tuple) and len(address) == 2, address
        return LaunchSocket()


# ---------------------------------------------------------------------------
# the generated game log
# ---------------------------------------------------------------------------
def header(arm) -> list:
    return [
        "amr vita world",
        "build Nov 15 2026 12:37:06",
        "heap newlib_request_bytes 268435456 main_stack_bytes 1048576",
        "log ux0:data/amr/amr.log",
        "memory before user_free 200000 cdram_free 300000 phycont_free 100000 rc 0",
        "heap before arena 16777216 used 1024 free 16776192",
        "clock before arm 0 bus 0 gpu 0 gpu_xbar 0 MHz",
        "clock set rc arm 0 bus 0 gpu 0 gpu_xbar 0",
        "clock after arm 333 bus 166 gpu 166 gpu_xbar 166 MHz",
        "package list 9 entries",
        "run config ux0:data/amr/run.cfg: ticks %d, dt 0.0333, every 30, input forward"
        % arm["ticks"],
        "run mode game",
        "package read window 16384 B, block 4096 B (default)",
        "audio port config: len 1024 freq 48000 mode 0 volume 32768/32768 rc 0",
        "audio out: port 7, 48000 Hz stereo, grain 1024 frames (21.3 ms), ring 16384 "
        "frames (32768 samples, 341.3 ms), policy drop",
    ]


def identity(arm) -> list:
    mode, cull, flip = arm["audit"]
    # The device prints `autopilot no` when the live pad drives the game (AW16's
    # attended arm) and `autopilot paced` on the route.
    autopilot = "no" if str(arm.get("autopilot")) in ("0", "", "None") \
        else arm["autopilot"]
    # CK: the scene level-chain policy, 1 by default and 0 for the A/B arm.
    mips = int(arm.get("scene_mips", 1))
    out = ["game: render_scale %.2f from ux0:data:amr/run.cfg "
           "(GPU A/B only; overlay stays full size)" % arm["scale"]
           if arm["scale"] != 1.0 else
           "game: render_scale not set (build default)",
           "game mode: autopilot %s, ticks %d, dt 0.0333, input forward:0-7, "
           "route %s" % (autopilot, arm["ticks"], arm["route"] or "-"),
           "game scene ux0:data:amr/Chapter1_L1.vsc: 106318 vertices, 326661 indices, "
           "285 draws, 57 textures, load 868.8 ms",
           "render: render_audit %s scene_cull %d scene_cull_flip %d" % (mode, cull, flip),
           "render: grade_mode %s" % arm["grade_mode"]]
    if arm["scale"] == 1.0:
        out.append("render: render scale 1.00, drawing straight to the 960x544 display "
                   "(no scene target, no upscale)")
    else:
        w, h = int(960 * arm["scale"] + 0.5), int(544 * arm["scale"] + 0.5)
        out.append("render: render scale %.2f, scene target %dx%d (%d B colour, %d B "
                   "depth+stencil), display 960x544, overlay at display resolution; "
                   "linear upscale" % (arm["scale"], w, h, w * h * 4, w * h * 4))
    out += ["render: gxm init 960x544, cdram 0 B, user 0 B",
            "render: GPU notification observer enabled; submit-start to vertex/fragment "
            "done"]
    out.append("render: scene_mips %d (stored level chains; 0 keeps base levels, "
               "filter off)" % mips)
    if not mips:
        out.append("render bisect scene_mips 0 (base levels, mip filter off)")
    for name in sorted(SHADER_SIZES[arm["grade_mode"]]):
        out.append("render: shader %-16s %d B, discard %s" % (
            name, SHADER_SIZES[arm["grade_mode"]][name],
            "yes" if "f" in name.split("_")[-1][:1] else "no"))
    out += ["render: default uniform blocks vertex 1024 B, fragment 2048 B",
            "render: textures 57 loaded, %d B levels, 8388608 B arena, "
            "0 missing, mip filter %s" % (13988736 if mips else 12591104,
                                          "on" if mips else "off"),
            "render: scene texture chain %d levels, %d B uploaded, %d B base, "
            "13996000 B containers, %d base-level" % (
                (282, 13988736, 12591104, 1) if mips else (57, 12591104, 12591104, 57)),
            "render: character probes ux0:data/amr/vita-textures/irradiance.probes: "
            "104864 samples, 1424 occupied cells, cell 96.0 uu, 81549 B",
            "render: scene upload vertices 2551632 B, indices 653322 B, draws 78, "
            "triangles 108887",
            "game skin: 3 participants (main included), synchronous"]
    return out


def startup() -> list:
    return [
        "package Core                     file_size 191236 load_us 40722 v690/0 "
        "engine 6759 cooker 107 names 728 imports 18 exports 1449 heap_used 3774824",
        "phase load             861.2 ms, heap arena 268435456 used 3774824 free 264660632",
        "io load            12 reads     21.91 MB card,     12.26 MB served "
        "( 55.9% of card),   418.2 ms in read ( 29.31 MB/s), 7 hits 5 jumps; "
        "sizes 16K x 4, 32K x 8",
        "phase link              41.8 ms, heap arena 268435456 used 3774824 free 264660632",
        "io link             3 reads      0.41 MB card,      0.41 MB served "
        "(100.0% of card),    12.4 ms in read ( 33.06 MB/s), 3 hits 0 jumps; "
        "sizes 16K x 3",
        "phase config_load       1.1 ms, heap arena 268435456 used 3774824 free 264660632",
        "phase config_apply      1.9 ms, heap arena 268435456 used 3774824 free 264660632",
        "phase instantiate     132.7 ms, heap arena 268435456 used 3774824 free 264660632",
        "instantiate sub: passes struct defaults 4.1 / class defaults 6.2 / "
        "level objects 118.9 ms; inside: object setup 44.5, body parse 61.3, "
        "tagged list 4.2, buffer reset 1.9, deep copy 2.0, struct defaults 4.1 ms "
        "(nested perf sums, 271 clock reads)",
        "instantiate body: 61.3 ms of body parse is the body fetch (71.3% of it), "
        "of which 44.7 ms in the read calls; 3 fetches",
        "io instantiate    5 reads      0.62 MB card,      0.62 MB served "
        "(100.0% of card),    18.4 ms in read ( 33.70 MB/s), 5 hits 0 jumps; "
        "sizes 16K x 5",
        "io bodies instantiate    3 prefixes    0.52 MB of    0.62 MB serial "
        "( 212.0 B each),      2 whole    0.10 MB",
        "config ux0:data:amr/Coalesced_INT.bin: 2410 keys, 2388 properties applied, "
        "0 duplicate groups",
        "phase release            0.4 ms, heap arena 268435456 used 3774824 free 264660632",
        "phase release_bodies      0.7 ms, heap arena 268435456 used 3774824 free 264660632",
        "phase adopt              1.2 ms, heap arena 268435456 used 3774824 free 264660632",
        "level actors 570, WorldInfo Chapter1_L1_P.TheWorld.PersistentLevel.WorldInfo_0",
        "checkpoint start Chapter1_L1_P PathNode_12 saved (35915.65, 1735.99, "
        "116783.00) yaw -32768",
        "collision identity: default PASS, 12 stats, 13588143 bytes read, 0 package bytes",
        "collision: 859143 triangles (808 bsp, 3708 brush, 826975 mesh, 27652 convex), "
        "407565 BVH nodes, 34.73 MB; path cooked ux0:data:amr/collision/world.acc",
        "collision sub: cache decode 288.4 ms = open 1.2 + card read 190.3 "
        "(34.73 MB, 182.5 MB/s) + hash 12.1 + alloc 4.4 + lz4 61.2 (22.11 MB decode) "
        "+ deplane 8.9 (34.73 MB) + groups 3.1 + verify 4.2 + adopt 3.0; "
        "identity check 0.4 ms; fallback build 0.0 ms",
        "phase collision       288.9 ms, heap arena 268435456 used 3774824 free 264660632",
        "phase startup          11.6 ms, heap arena 268435456 used 3774824 free 264660632",
        "checkpoint restore Chapter1_L1_P PathNode_12 saved (35915.65, 1735.99, "
        "116783.00) yaw -32768; flags 4",
        "route chapter1_progress: start PathNode_12 (35915.65, 1735.99, 116783.00) "
        "from the checkpoint",
        "game class AliceGame.AliceGameInfo",
        "WorldInfo.Game Chapter1_L1_P.TheWorld.PersistentLevel.AliceGameInfo_0",
        "player controller Chapter1_L1_P.TheWorld.PersistentLevel.AlicePlayerController_0",
        "local player GameEngine.LocalPlayer_0: input Chapter1_L1_P.TheWorld."
        "PersistentLevel.PlayerInput_0",
        "pawn Chapter1_L1_P.TheWorld.PersistentLevel.AlicePawn_0 (class AliceGame.AlicePawn)",
        "pawn ground speed 150.0, accel rate 5759.8, rotation rate (0, 900, 0), physics 1",
        "player start Chapter1_L1_P.TheWorld.PersistentLevel.PlayerStart_0 at "
        "PlayerStart location (36633.00, 2159.00, 116785.54)",
        "startup: 82.0 ms, 16773 steps, 116 actors live, 12 steps recorded",
        "  | game class: AliceGame.AliceGameInfo (GameInfo.DefaultGameType)",
        "game alice costume London: bInLondon 1, AliceArcheTypeID 0",
        "game alice London file: 4449 vertices, 22521 indices, 4 sections, 4 textures",
        "render: outfit upload pieces 4, vertices 227688 B, indices 45042 B, "
        "textures 3 (980376 B)",
        "game alice outfit: 4 pieces, 9487 vertices, 12345 triangles",
        "render: alice upload vertices 106776 B (4449), indices 45042 B (22521), "
        "sections 4, textures 3 (731392 B), textured materials 3, missing 0",
        "game alice pose source animtree: SK_AliceL, idles loaded, runs loaded, "
        "4449 vertices, 22521 indices, 3 materials",
        "render: npc upload meshes 5, instances 8, indices 106032 B, vertices 444912 B, "
        "textures 8 (688128 B)",
        "game npc: manifest 8 rows (0 skipped), 5 meshes, 8 clips, 11786 vertices, "
        "17667 triangles, 24 draws/frame",
        "game npc: 8/8 actors bound at frame 0",
    ]


def body(arm, ticks=900) -> list:
    out = []
    stops = {89: "route chapter1_progress stop 4/16 corner at (35163.69, 1433.46, 116849.00)",
             218: "route chapter1_progress stop 9/16 context room at "
                  "(35163.69, 1433.46, 116849.00)"}
    for f in range(ticks):
        if f in stops:
            out.append(stops[f])
        if f % 30 == 0 and f != 0:
            out.append("render pose f%d pawn (34997.95 1454.26 116783.00) camera "
                       "(35163.69 1433.46 116849.00) yaw/pitch (-3.141593 0.000000) "
                       "fovy 0.755462 near/far 16.0/20000.0 boom 167.81" % (f - 1))
        if arm.get("bitdump"):
            out.append("bits f%d loc 0c0ba0 0d0ffbb 0e0 vel 0 0 0 acc c0b0 ba0 0 "
                       "rot 0 -32768 0 ctrl 0 0 start 0" % f)
    return out


def tail(arm, ticks=900) -> list:
    mode, cull, flip = arm["audit"]
    return [
        "game frames 1..300: tick ms 5.90/10.53/12.32 skin 2.01/4.66/7.05 "
        "submit 1.04/1.16/1.33 gpu wait 0.01/1.44/4.10 frame 14.92/19.31/31.38 "
        "(min/median/p99), 51.8 fps",
        "game frames 301..600: tick ms 11.00/11.77/17.54 skin 2.83/4.99/6.44 "
        "submit 1.11/1.16/1.24 gpu wait 0.02/0.02/2.39 frame 15.79/18.00/29.77 "
        "(min/median/p99), 55.6 fps",
        "game frames 601..900: tick ms 10.89/11.19/17.18 skin 3.53/5.11/5.87 "
        "submit 1.12/1.16/1.32 gpu wait 0.02/0.02/4.48 frame 15.95/17.62/28.77 "
        "(min/median/p99), 56.8 fps",
        "game GPU summary frames 1..900: display_queue_finish ms 0.00/0.00/0.00 "
        "gxm_finish 0.00/0.00/12.87 submit_to_vertex_done 4.59/4.95/5.31 "
        "submit_to_fragment_done 21.77/26.61/30.18 (min/median/p99; CPU-observed "
        "notification latency, not hardware GPU duration; unavailable=-1)",
        "game frames %d in 74.82 s (56.0 fps from the median frame); tick ms "
        "5.90/11.21/22.42 skin 2.01/4.91/6.78 submit 1.04/1.16/1.32 gpu wait "
        "0.01/0.02/12.98 frame 14.92/17.84/31.06 (min/median/p99)" % ticks,
        "game alice: pose frames animtree %d, van 0, clip switches 0; camera pulls 72, "
        "pad errors 0%s; normal word on every other frame (positions every frame)"
        % (ticks, " (stopped by START)" if str(arm.get("autopilot")) in ("0", "") else ""),
        "game npc skin: 900 frames, skinned/frame 2.33 (median 2, min 0, max 5), "
        "culled/frame 5.41 (median 6, max 8), 8 rows, 3 lanes; normal word on 1061 of "
        "2095 row-frames (alternate frames per row, always on a row's first frame or "
        "after a clip switch)",
        "game skin split: 900 frames, body+outfits 6085 vertices/frame, rows 5357 "
        "vertices/frame, 3 lanes, one dispatch per frame (Alice chunks + whole rows on "
        "one least-loaded assignment); lane spread mean 76, max 217 vertices",
        "game camera: fov 70 deg horizontal, offset (160 48 16), last "
        "(35163.7 1433.5 116849.0) yaw -530.45 pitch 0.00 deg",
        "game final pawn location (34997.95, 1454.26, 116783.00) rotation (0, -96566, 0)",
        "game result ok (exit 0), frames %d, 56.0 fps, pose frames animtree %d van 0"
        % (ticks, ticks),
        "audio cues 13 nodes 26 assets 976; requests 8 ambient 6 finishes 0 stops 0 "
        "native 6 errors 0",
        "audio mix: 1440000 frames in 1524.43 ms (1.694 ms per tick), encoded resident "
        "3043040 B, vorbis streams 1",
        "audio mix voices: 1440000 output frames, 9430400 of them a silent voice's "
        "(10446400 voice-frames, 9.7% mixed); ima blocks 30",
        "audio out: opened 1 port 7 grain 1024, pushed 1415488 frames, played 1415488, "
        "overruns 24512, underruns 11, errors 0",
        "route chapter1_progress: 16/16 stops reached",
        "route chapter1_progress actions: 1 attempted, 1 accepted, 0 observed started, "
        "1 synchronous events; waypoint arrival is not interaction success",
        "script error groups 0",
        "streaming 34 levels (1 initial), 14 loaded, 0 failed; 2 requests, 15 events, "
        "448 actors added, 11185 objects",
    ] + (["autoexit file present, exiting without START"]
         if str(arm.get("autopilot")) == "paced" else ["START pressed, exiting"])


def game_log(arm, ticks=900) -> str:
    lines = header(arm) + identity(arm) + startup() + body(arm, ticks) + tail(arm, ticks)
    return "\n".join(lines) + "\n"


# The live pad transcript (ux0:data:amr/pad.txt): one row per sample,
# `dt lx ly rx ry context_down` (docs/LIVE_PAD.md).
PAD = ("0.0333333 0 128 128 128 0\n"
       "0.0333333 12 130 128 127 0\n"
       "0.0333333 30 131 128 126 0\n")


def frames_upto(text: str, limit: int) -> str:
    """The log as the device shows it after frame `limit` (rows are ordered)."""
    out = []
    cursor = 0
    for line in text.splitlines():
        if line.startswith("bits f"):
            cursor = int(line.split()[1][1:])
        elif line.startswith("render pose f"):
            cursor = int(line.split()[2][1:])
        if cursor > limit:
            break
        out.append(line)
    return "\n".join(out) + "\n"


class StreamingFactory(Factory):
    """A fake FTP whose amr.log grows to the next frame limit on every poll.

    The still triggers then fire one after another, as they do on hardware."""

    def __init__(self, text, limits):
        super().__init__()
        self.text = text
        self.limits = list(limits)
        self.poll = 0

    def __call__(self, **kwargs):
        outer = self

        class Stream(FakeFTP):
            def execute(self, op, remote, local=None):
                if op == "list" and remote.rstrip("/") == "ux0:/data/amr":
                    # The launched app has created its log.
                    rows = FakeFTP.execute(self, op, remote, local)
                    return (rows + "\nfile amr.log") if rows else "file amr.log"
                if op == "get" and remote.endswith("amr.log"):
                    limit = outer.limits[min(outer.poll, len(outer.limits) - 1)]
                    outer.poll += 1
                    Path(local).write_text(frames_upto(outer.text, limit))
                    return
                return FakeFTP.execute(self, op, remote, local)

        f = Stream(self.store)
        self.sessions.append(f)
        return f
