#!/usr/bin/env python3
"""Declarative console session files.

A session is one JSON file: the candidate, the staged pack, the extra trees
(London, NPC), the arms with their `run.cfg` keys, the stills triggers and the
expected assertions.  The driver reads it and does the work; a new AW slot is a
new JSON file, never another copy of the driver.

Only host-side facts live here.  The module has no session, no socket and no
clock, so it can be unit-tested and used for dry runs.
"""

from __future__ import annotations

import hashlib
import json
import re
import struct
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Dict, List, Optional

__all__ = ["Session", "SessionError", "sha256", "remote_for", "config_text",
           "acc1_identity", "ATTENDED_WINDOW"]

# The attended session's poll window: the owner plays for minutes and START (or
# the 40000-tick cap) ends the run (AW18).
ATTENDED_WINDOW = 900


class SessionError(AssertionError):
    """A session file or the tree it names does not match its own pins."""


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def remote_for(path: str, device: Dict[str, str]) -> str:
    """Map a staged path to its device path.

    `data/amr/...` goes under the data root, `app/shaders/...` under the app
    root (the two destinations the runtime reads, docs/DEPLOYMENT.md).
    """
    if ".." in path.split("/"):
        raise SessionError("path escapes the staged tree: %s" % path)
    if path.startswith("data/amr/"):
        return device["data_root"] + path[len("data/amr"):]
    if path.startswith("app/"):
        return device["app_root"] + "/" + path[len("app/"):]
    raise SessionError("path has no declared destination: %s" % path)


def acc1_identity(raw: bytes):
    """The (core revision, pack id) an ACC1 v3 header carries.

    They sit at offset 144 as two length-prefixed lowercase-hex strings, ahead
    of the ordered level names.  (CM's make-session read from 152 - eight bytes
    into the first prefix - and recorded the *pack id* as the core revision, so
    the collision pin never proved which core cooked the file.)
    """
    if raw[:4] != b"ACC1":
        return "", ""
    at = 144
    out = []
    for _ in range(2):
        if at + 4 > len(raw):
            return "", ""
        n = struct.unpack_from("<I", raw, at)[0]
        at += 4
        if n > 128 or at + n > len(raw):
            return "", ""
        out.append(raw[at:at + n].decode("ascii", "replace"))
        at += n
    return out[0], out[1]


@dataclass
class Entry:
    """One file the session stages and reads back."""
    path: str
    local: Path
    remote: str
    sha256: str
    size: int
    role: str
    root: str
    tree: Optional[str] = None

    def as_dict(self) -> dict:
        return {"path": self.path, "remote": self.remote, "sha256": self.sha256,
                "size": self.size, "role": self.role, "root": self.root,
                "tree": self.tree, "local": str(self.local)}


@dataclass
class Arm:
    name: str
    kind: str
    spec: Dict[str, Any]

    # -- run.cfg ---------------------------------------------------------
    @property
    def paced(self) -> bool:
        return self.kind == "headless" or self.spec.get("autopilot") == "paced"

    @property
    def keys(self) -> List[List[str]]:
        return [list(kv) for kv in self.spec.get("keys", [])]

    @property
    def audit(self) -> Optional[List]:
        return self.spec.get("audit")

    @property
    def ticks(self) -> int:
        return int(self.spec["ticks"])

    def __getitem__(self, key: str) -> Any:
        return self.spec[key]

    def get(self, key: str, default=None) -> Any:
        return self.spec.get(key, default)


def config_text(arm: Arm, defaults: str) -> str:
    """The exact `run.cfg` this arm uploads.

    A paced arm is the pinned default block plus exactly its own key lines.
    A non-paced (attended) arm has no autopilot, no route and no default dt; its
    keys carry the recommended setting and `pad_record` writes the transcript.
    """
    keys = "".join("%s %s\n" % (k, v) for k, v in arm.keys)
    if arm.kind == "headless":
        levels = "".join("level %s\n" % level for level in arm["levels"])
        return ("mode headless\nstart playerstart\ninput none\ndt 1/30\nevery 0\n"
                "ticks %d\nprofile 0\nbitdump 0\nmemory 1\nexclusive_profile %d\n" %
                (arm.ticks, int(arm.get("exclusive_profile", 0)))) + levels + keys
    if arm.paced:
        return defaults + keys
    text = ("mode game\nautopilot %s\nstart checkpoint\nticks %d\nevery 30\nprofile %s\n"
            "bitdump %s\n" % (arm["autopilot"], arm.ticks, arm.get("profile", 0),
                              arm.get("bitdump", 0)))
    if arm.get("pad_record"):
        text += "pad_record 1\n"
    return text + keys


class Session:
    """A parsed session file plus the staged trees it points at."""

    def __init__(self, data: dict, path: Optional[Path] = None):
        self.data = data
        self.path = Path(path) if path else None
        self.base = Path(data["base"])
        self.out = (self.base / data["out"]).resolve()
        self.device = data["device"]
        self.slot = data.get("slot", {})
        self.pack = data["pack"]
        self.trees = data.get("trees", [])
        self.defaults = data.get("defaults", {}).get("cfg", "")
        self.stills = data.get("stills", [])
        self.arms = [Arm(a["name"], a.get("kind", "paced"), a) for a in data["arms"]]
        self.time_guard = int(data.get("time_guard", 240))
        self.bit = data.get("bit", {})
        self.expect = data.get("expect", {})

    # -- loading ----------------------------------------------------------
    @classmethod
    def load(cls, path) -> "Session":
        path = Path(path)
        return cls(json.loads(path.read_text()), path)

    def arm(self, name: str) -> Arm:
        match = [a for a in self.arms if a.name == name]
        if not match:
            raise SessionError("no such arm in the session: %s" % name)
        return match[0]

    @property
    def paced(self) -> List[Arm]:
        return [a for a in self.arms if a.paced]

    @property
    def arm_names(self) -> List[str]:
        return [a.name for a in self.arms]

    # -- staged trees -----------------------------------------------------
    def tree_root(self, tree: dict) -> Path:
        return (self.out / tree["root"]) if not Path(tree["root"]).is_absolute() \
            else Path(tree["root"])

    def pack_root(self) -> Path:
        root = Path(self.pack["root"])
        return root if root.is_absolute() else self.out / root

    def manifest(self) -> dict:
        return json.loads((self.pack_root() / self.pack["manifest"]).read_text())

    def pack_source(self) -> dict:
        """The staged pack's source block, checked against the session pins.

        The staging tool records `revision_source: git` when it derives the
        revision itself and `explicit` when make-session passes `--revision`
        (the tool then runs outside the checkout and cannot read git); both are
        accepted, but the revision must be the pinned one and a dirty worktree
        is never accepted.
        """
        src = self.manifest().get("source") or {}
        if src.get("revision") != self.pack["revision"]:
            raise SessionError("the staged pack was built from %s, the session pins %s"
                               % (src.get("revision"), self.pack["revision"]))
        if src.get("worktree_dirty"):
            raise SessionError("the staged pack was built from a dirty worktree")
        if src.get("revision_source") not in ("git", "explicit"):
            raise SessionError("the staged pack does not record where its revision "
                               "came from (%r)" % src.get("revision_source"))
        return src

    def tree_manifest(self, tree: dict) -> dict:
        return json.loads((self.tree_root(tree) / tree["manifest"]).read_text())

    # -- the deployment plan ---------------------------------------------
    def entries(self) -> List[Entry]:
        """Every file prepare uploads and reads back, in plan order.

        The pack's own manifest comes first (its entries are already ordered by
        destination), then each declared tree in the order the session lists
        them: London, then NPC, exactly as att14's prepare did by hand.
        """
        out: List[Entry] = []
        pack_root = self.pack_root()
        for e in self.manifest()["entries"]:
            if e["role"] == "config.run":
                continue
            out.append(Entry(e["path"], pack_root / e["path"],
                             remote_for(e["path"], self.device), e["sha256"],
                             e["size"], e["role"], "pack"))
        for tree in self.trees:
            root = self.tree_root(tree)
            for e in self.tree_manifest(tree)["entries"]:
                out.append(Entry(e["path"], root / e["path"],
                                 e.get("remote") or remote_for(e["path"], self.device),
                                 e["sha256"], e["size"], e["role"], tree["name"],
                                 tree=tree["name"]))
        return out

    def plan(self) -> dict:
        """The dry-run plan: every remote path, its size and hash, in order."""
        entries = self.entries()
        by_root: Dict[str, dict] = {}
        for e in entries:
            parent = e.remote.rsplit("/", 1)[0]
            slot = by_root.setdefault(parent, {"remote": parent, "files": 0, "bytes": 0})
            slot["files"] += 1
            slot["bytes"] += e.size
        return {"session": self.data.get("session"),
                "out": str(self.out),
                "pack_id": self.pack.get("pack_id"),
                "entries": [e.as_dict() for e in entries],
                "directories": [by_root[k] for k in sorted(by_root)],
                "files": len(entries), "bytes": sum(e.size for e in entries)}

    # -- pins -------------------------------------------------------------
    def verify(self) -> dict:
        """Check the staged tree against every pin in the session.

        Raises SessionError with a named reason; returns a summary the bind
        command prints and stores.
        """
        if self.data.get("scene_qualification"):
            import scene_session
            return scene_session.verify(self)
        m = self.manifest()
        p = self.pack
        self.pack_source()
        if m["pack_id"] != p["pack_id"]:
            raise SessionError("the staged pack id is %s, the session pins %s"
                               % (m["pack_id"], p["pack_id"]))
        pack_entries = [e for e in m["entries"] if e["role"] != "config.run"]
        if len(pack_entries) != p["verified"]:
            raise SessionError("the pack has %d entries, the session pins %d"
                               % (len(pack_entries), p["verified"]))
        pack_root = self.pack_root()
        for e in pack_entries:
            local = pack_root / e["path"]
            if not local.is_file():
                raise SessionError("a pack file is missing on disk: %s" % e["path"])
            if sha256(local) != e["sha256"] or local.stat().st_size != e["size"]:
                raise SessionError("a pack file does not match its manifest record: %s"
                                   % e["path"])
        by_path = {e["path"]: e for e in pack_entries}
        if self.data.get("headless"):
            from headless import verify_session
            return verify_session(self, pack_entries)
        # The scene the arms draw.
        scene = next((e for e in pack_entries if e["role"] == "scene.vsc"), None)
        if scene is None:
            raise SessionError("the pack has no scene")
        want = p["scene"]
        if scene["sha256"] != want["sha256"] or scene["size"] != want["bytes"]:
            raise SessionError("the staged scene is not the pinned one")
        # Every declared shader: pinned hash, size and role.
        for path, want in p["shaders"].items():
            got = by_path.get(path)
            if got is None:
                raise SessionError("the pack does not carry %s" % path)
            if got["role"] != "shader.app":
                raise SessionError("%s is not a shader entry" % path)
            if got["sha256"] != want["sha256"] or got["size"] != want["bytes"]:
                raise SessionError("the staged %s is not the pinned binary"
                                   % path.rsplit("/", 1)[1])
        shader_count = sum(1 for e in pack_entries if e["role"] == "shader.app")
        if shader_count != p["shader_entries"]:
            raise SessionError("the pack carries %d shaders, the session pins %d"
                               % (shader_count, p["shader_entries"]))
        # The character probe grid and the baked atlas.
        for key, role in (("probes", "scene.probes"), ("atlas", "scene.texture")):
            want = p[key]
            got = by_path.get(want["path"])
            if got is None and want.get("tree"):
                # The tracked pack tool has no role for this file; a declared
                # tree carries it instead and the pin names that tree.
                tree = next((t for t in self.trees if t["name"] == want["tree"]), None)
                if tree is None:
                    raise SessionError("the session pins the %s in the %s tree, "
                                       "which it does not declare" % (key, want["tree"]))
                te = {e["path"]: e for e in self.tree_manifest(tree)["entries"]}.get(
                    want["path"])
                if te is None:
                    raise SessionError("the %s tree does not carry the pinned %s"
                                       % (want["tree"], key))
                if te["sha256"] != want["sha256"] or te["size"] != want["bytes"]:
                    raise SessionError("the staged %s is not the pinned one" % key)
                continue
            if got is None or got["role"] != role:
                raise SessionError("the pack does not carry the pinned %s" % key)
            if got["sha256"] != want["sha256"] or got["size"] != want["bytes"]:
                raise SessionError("the staged %s is not the pinned one" % key)
        paths = set(by_path)
        for legacy in p.get("legacy", []):
            if legacy in paths:
                raise SessionError("the pack still carries a replaced file: %s" % legacy)
        # The collision cache and the pack-id marker.
        pid = p["pack_id_file"]
        got = by_path.get(pid["path"])
        if got is None or got["sha256"] != pid["sha256"]:
            raise SessionError("the staged pack-id marker changed")
        if (pack_root / pid["path"]).read_text().rstrip("\n") != p["pack_id"]:
            raise SessionError("the pack-id file does not carry the pinned id")
        coll = p["collision"]
        got = by_path.get(coll["path"])
        if got is None or got["sha256"] != coll["sha256"] or got["size"] != coll["bytes"]:
            raise SessionError("the staged collision cache changed")
        raw = (pack_root / coll["path"]).read_bytes()
        if raw[:4] != b"ACC1":
            raise SessionError("the staged collision cache is not an ACC1 container")
        if struct.unpack_from("<I", raw, 4)[0] != coll["version"]:
            raise SessionError("the staged collision cache has the wrong version")
        rev, bound = acc1_identity(raw)
        if len(rev) != 64 or bound != p["pack_id"]:
            raise SessionError("the staged collision cache is not bound to this "
                               "pack id / core revision")
        # The AMB1 body blobs carry the same two identity fields as world.acc:
        # a stale cook (the revision moved) or an unbound draft must not reach a slot.
        core = p.get("core_revision") or ""
        if core and (coll.get("core_revision") != core or rev != core):
            raise SessionError("the collision cache was cooked with another core")
        bodies = p.get("bodies")
        if bodies:
            blobs = [e for e in pack_entries if e["role"] == "cache.body"]
            if len(blobs) != bodies["count"]:
                raise SessionError("the pack carries %d body blobs, the session pins %d"
                                   % (len(blobs), bodies["count"]))
            if sum(e["size"] for e in blobs) != bodies["bytes"]:
                raise SessionError("the staged body blobs changed size")
            stems = sorted(e["path"].rsplit("/", 1)[1][:-4] for e in blobs)
            if stems != sorted(bodies["packages"]):
                raise SessionError("the staged body blobs are not the pinned package set")
            if bodies.get("core_revision") != core:
                raise SessionError("the body blobs and the collision cache disagree on "
                                   "the core revision")
            startup = sorted(e["path"].rsplit("/", 1)[1][:-4] for e in pack_entries
                             if e["role"] == "package.startup")
            missing = sorted(set(startup) - set(stems))
            if missing:
                raise SessionError("the pack has no AMB1 blob for the startup "
                                   "package(s) %s" % ", ".join(missing))
            for e in blobs:
                head = (pack_root / e["path"]).read_bytes()[:136]
                if head[:4] != b"AMB1":
                    raise SessionError("a staged body blob is not AMB1: %s" % e["path"])
                if head[8:72].decode("ascii", "replace") != core:
                    raise SessionError("a staged body blob was cooked with another "
                                       "core revision: %s" % e["path"])
                if head[72:136].decode("ascii", "replace") != p["pack_id"]:
                    raise SessionError("a staged body blob is not bound to this pack id: "
                                       "%s" % e["path"])
        # The extra trees.
        for tree in self.trees:
            tm = self.tree_manifest(tree)
            root = self.tree_root(tree)
            if tm["destination"] != tree["destination"]:
                raise SessionError("the %s destination changed" % tree["name"])
            if tm["set_id"] != tree["set_id"]:
                raise SessionError("the %s set id changed" % tree["name"])
            if len(tm["entries"]) != tm["files"] != tree["files"]:
                raise SessionError("the %s file count changed" % tree["name"])
            if sum(e["size"] for e in tm["entries"]) != tree["bytes"]:
                raise SessionError("the %s byte count changed" % tree["name"])
            have = {e["path"].rsplit("/", 1)[1] for e in tm["entries"]}
            for name in tree.get("required", []):
                if name not in have:
                    raise SessionError("the %s set misses %s" % (tree["name"], name))
            for e in tm["entries"]:
                local = root / e["path"]
                if not local.is_file():
                    raise SessionError("a %s file is missing on disk: %s"
                                       % (tree["name"], e["path"]))
                if sha256(local) != e["sha256"] or local.stat().st_size != e["size"]:
                    raise SessionError("a %s file does not match its manifest record: %s"
                                       % (tree["name"], e["path"]))
        # The candidate archive the installs upload.
        snap = self.archive()
        info = json.loads((snap / "result.json").read_text())
        if info["source"] != self.data["candidate"]["revision"]:
            raise SessionError("the candidate archive was built from %s, the session pins %s"
                               % (info["source"], self.data["candidate"]["revision"]))
        eboot = snap / "vita/eboot.bin"
        if sha256(eboot) != info["eboot_sha256"]:
            raise SessionError("the candidate eboot does not match its archive record")
        for key, rel in (("eboot_sha256", "vita/eboot.bin"),
                         ("self_sha256", "vita/amr_vita.velf")):
            want = self.data["candidate"].get(key)
            if want and sha256(snap / rel) != want:
                raise SessionError("the candidate %s changed" % key)
        # The stills triggers: each names the log line it waits for and the frame
        # that line is printed at, and the fast poll before its window is a
        # positive interval (the driver never polls faster than 0.5 s: that is
        # the FTP client's own floor).
        for still in self.stills:
            name = still.get("name") or "?"
            if not still.get("witness") or "frame" not in still:
                raise SessionError("still %s needs a witness line and a frame" % name)
            if int(still["frame"]) < 0:
                raise SessionError("still %s has a negative witness frame" % name)
            for key in ("fast_from", "fast_until", "fast_lead", "min_frame", "max_frame"):
                if still.get(key) is not None and int(still[key]) < 0:
                    raise SessionError("still %s has a negative %s (%r)"
                                       % (name, key, still[key]))
            if float(still.get("fast_poll", self.expect.get("fast_poll", 0.5))) <= 0:
                raise SessionError("still %s has a non-positive fast_poll" % name)
        # The arm configs must be the default block plus exactly their own keys.
        for arm in self.arms:
            if arm.paced:
                if config_text(arm, self.defaults) == self.defaults and arm.keys:
                    raise SessionError("arm %s adds keys but its config equals the default"
                                       % arm.name)
            else:
                # The attended session runs on the live pad: it writes the pad
                # transcript, has no bit dump, and needs the long window (AW18:
                # 900 s) because the owner plays for minutes, not for 240 s.
                if not arm.get("pad_record"):
                    raise SessionError("the attended arm %s does not set pad_record"
                                       % arm.name)
                if arm.get("bitdump"):
                    raise SessionError("the attended arm %s must not dump bits" % arm.name)
                if int(arm.get("run_window", 0)) < ATTENDED_WINDOW:
                    raise SessionError(
                        "the attended arm %s declares a %s s window; the attended "
                        "session needs %d s" % (arm.name, arm.get("run_window"),
                                                ATTENDED_WINDOW))
        return {"pack_entries": len(pack_entries), "trees": {t["name"]: t["files"]
                                                             for t in self.trees},
                "files": len(self.entries()), "shaders": shader_count,
                "candidate": self.data["candidate"]["revision"]}

    # -- candidate archive and per-arm identity ---------------------------
    def archive(self) -> Path:
        snap = Path(self.data["candidate"].get("archive", "build"))
        return snap if snap.is_absolute() else self.out / snap

    def binary(self) -> Path:
        return self.archive() / "vita/eboot.bin"

    def bindings(self, write: bool = True) -> Dict[str, dict]:
        snap = self.archive()
        info = json.loads((snap / "result.json").read_text())
        eboot = sha256(snap / "vita/eboot.bin")
        out: Dict[str, dict] = {}
        for arm in self.arms:
            cfg_path = self.out / (arm.name + "-run.cfg")
            cfg_path.parent.mkdir(parents=True, exist_ok=True)
            cfg = config_text(arm, self.defaults)
            if write:
                cfg_path.write_text(cfg)
            mode = arm.get("grade_mode")
            sizes = self.pack.get("shader_sizes", {})
            out[arm.name] = {
                "arm": arm.name,
                "kind": arm.kind,
                "source": info["source"],
                "eboot_sha256": eboot,
                "self_sha256": info["self_sha256"],
                "config_sha256": sha256(cfg_path),
                "config_text": config_text(arm, self.defaults),
                "ticks": arm.ticks,
                "profile": str(arm.get("profile", 0)),
                "bitdump": str(arm.get("bitdump", 0)),
                "autopilot": arm.get("autopilot"),
                "route": arm.get("route") or None,
                "pad_record": "1" if arm.get("pad_record") else "0",
                "grade_mode": mode,
                "render_scale": float(arm["scale"]) if arm.get("scale") is not None else 1.0,
                "audit": ({"mode": arm.audit[0], "scene_cull": arm.audit[1],
                           "scene_cull_flip": arm.audit[2],
                           "line": "render: render_audit %s scene_cull %d scene_cull_flip %d"
                                   % tuple(arm.audit)} if arm.audit else None),
                "stills": ["%s-%s.png" % (arm.name, s["name"]) for s in self.stills]
                          if arm.get("stills") else [],
                "grade_fragments": dict(self.pack.get("mode_fragments", {}).get(mode, [])),
                "expected_shader_sizes": ((arm.get("expect") or {}).get(
                    "expected_shader_sizes") or sizes.get(mode)),
                "keys": arm.keys,
                "read_window": self.expect.get("read_window"),
                "ingame_image": None,
            }
        return out


def write_session(path: Path, data: dict) -> Path:
    """Write a session file in a stable, reviewable shape."""
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=2) + "\n")
    return path


# A session file may name its config block either as a literal string or as a
# list of lines; both normalise here so hand-written files stay readable.
def normalise(data: dict) -> dict:
    cfg = data.get("defaults", {}).get("cfg")
    if isinstance(cfg, list):
        data.setdefault("defaults", {})["cfg"] = "".join(line + "\n" for line in cfg)
    return data


def _selftest() -> None:  # pragma: no cover
    import sys
    s = Session.load(sys.argv[1])
    print(json.dumps(s.plan(), indent=1)[:2000])
    print(json.dumps(s.verify()))


if __name__ == "__main__":  # pragma: no cover
    _selftest()
