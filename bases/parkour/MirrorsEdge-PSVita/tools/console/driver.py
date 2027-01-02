#!/usr/bin/env python3
"""The one console driver: bind, prepare, install, run, capture, restore,
summary, record, plan, make-session.

This replaces the per-session copies (amr-data/console-att9..14/driver.py).  All
session facts - candidate, pack pins, trees, arms, run.cfg keys, stills triggers
and expected assertions - come from a JSON session file (see session.py).  The
safety behaviour is the att14 driver's, unchanged:

* every device action is refused without the coordinator's slot.json, and a run
  is refused (not failed) when the slot has less than `time_guard` seconds left;
* every upload is read back and hashed, every replaced file is backed up once,
  and restore puts the backup back and reads it back again;
* a non-safety check that fails on a verified run is recorded in the row, the
  after-exit image is still taken, the receipt is saved, and only then does the
  arm fail - so the next arm can install.  A run that did not exit normally
  strands the rest of the slot;
* `record <arm>` re-applies the live checks to a log already on the host and
  opens no session;
* the log parser never aborts a run: unknown lines and missing measurements are
  recorded, and a run that exited is always captured and saved first.

HOST ONLY in this repository: the tool never contacts a console unless it is
invoked with a session whose `device` block names one, and no test does.
"""

from __future__ import annotations

import contextlib
import hashlib
import json
import os
import re
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

import logparse  # noqa: E402
import session as sessions  # noqa: E402

_VITA_BIN = Path('/Users/anezium/vita-j0/bin')
if _VITA_BIN.is_dir() and str(_VITA_BIN) not in sys.path:
    sys.path.insert(0, str(_VITA_BIN))
try:  # the real FTP client only exists on the host that owns the console
    from vita_ftp import Session as _FtpSession, signal_safe  # noqa: F401
except Exception:  # pragma: no cover - exercised only without the client
    _FtpSession = None
    signal_safe = contextlib.nullcontext


SESSION: "sessions.Session | None" = None
SESSION_FACTORY = _FtpSession
CONNECT = socket.create_connection

# A dry run works on a copy of the receipt.  While it is open, `state()` hands
# out that copy and `save()` updates only the copy, so neither the plans it
# walks nor the rows for backups it never made can reach the file on disk.
DRY_RUN_RECEIPT: "dict | None" = None


# ---------------------------------------------------------------------------
# session and receipt plumbing
# ---------------------------------------------------------------------------
def S() -> "sessions.Session":
    if SESSION is None:
        raise SystemExit("no session loaded")
    return SESSION


def out() -> Path:
    return S().out


def state_path() -> Path:
    return out() / S().data.get("state", "receipt.json")


def sha(path) -> str:
    return sessions.sha256(Path(path))


def _read_state() -> dict:
    p = state_path()
    return json.loads(p.read_text()) if p.exists() else \
        {"changes": [], "verified": {}, "results": {}}


def state() -> dict:
    return DRY_RUN_RECEIPT if DRY_RUN_RECEIPT is not None else _read_state()


def save(r: dict) -> None:
    # A dry run's receipt is the copy in memory; the file keeps its exact bytes.
    if DRY_RUN_RECEIPT is not None:
        return
    p = state_path()
    p.parent.mkdir(parents=True, exist_ok=True)
    tmp = p.with_suffix(".tmp")
    tmp.write_text(json.dumps(r, indent=2))
    tmp.replace(p)


@contextlib.contextmanager
def dry_run_receipt():
    """The receipt a dry run may edit: a copy seeded from the file, discarded
    when the plan ends."""
    global DRY_RUN_RECEIPT
    assert DRY_RUN_RECEIPT is None, "a dry run is already open"
    DRY_RUN_RECEIPT = _read_state()
    try:
        yield DRY_RUN_RECEIPT
    finally:
        DRY_RUN_RECEIPT = None


def guard(start: bool = False) -> dict:
    """The slot.json guard: no device action without the coordinator's grant."""
    path = out() / S().slot.get("file", "slot.json")
    try:
        g = json.loads(path.read_text())
    except FileNotFoundError:
        raise AssertionError(
            "the slot is not granted: slot.json is missing from %s (the coordinator "
            "writes it when the slot opens)" % path.parent)
    assert g["owner"] == S().slot.get("owner", "AMR") and g["alice_return_verified"]
    if start:
        assert time.time() < g["deadline_epoch"], \
            "slot deadline reached; restore before return"
    return g


def ftp_session(timeout: int = 25):
    assert SESSION_FACTORY is not None, "no FTP client available on this host"
    dev = S().device
    return SESSION_FACTORY(host=dev["host"], port=int(dev["ftp_port"]),
                           timeout=timeout, log=out() / "ftp.jsonl")


# ---------------------------------------------------------------------------
# device primitives (unchanged semantics from att14)
# ---------------------------------------------------------------------------
def _assert_owned(path: str) -> None:
    owned = {S().device["log"], S().device["marker"], S().device["config"],
             S().device["data_root"] + "/render-audit"}
    assert path in owned, "refusing to delete a file this driver does not own: " + path


def names(s, parent: str) -> set:
    text = s.execute("list", parent)
    return {line.rsplit(None, 1)[-1] for line in text.splitlines() if line.strip()}


def remove_owned(s, path: str) -> None:
    _assert_owned(path)
    time.sleep(max(0, s.last + s.interval - time.monotonic()))
    try:
        s.ftp.delete(path)
        s.record("operation", op="delete", remote=path, ok=True)
    except BaseException:
        s.broken = True
        raise
    finally:
        s.last = time.monotonic()


def ensure_dir(s, dest: str) -> bool:
    """Create a required data directory once, with MKD.

    Empty directories are additive: nothing is replaced and nothing is removed
    on restore.  The server accepted MKD for every earlier missing directory
    (CONSOLE-SHARED-SLOT.md)."""
    dev = S().device
    roots = (dev["data_root"], dev["app_root"])
    assert dest in roots or dest.startswith(tuple(r + "/" for r in roots)), dest
    assert ".." not in dest.split("/") and dest.count("/") >= 2, dest
    try:
        s.ftp.cwd(dest)
        return False
    except Exception:
        pass
    parent = dest.rsplit("/", 1)[0]
    s.ftp.cwd(parent)
    time.sleep(max(0, s.last + s.interval - time.monotonic()))
    try:
        s.ftp.mkd(dest)
        s.record("operation", op="mkdir", remote=dest, ok=True)
    except Exception as e:
        text = str(e).lower()
        s.record("operation", op="mkdir", remote=dest,
                 ok="exist" in text or "550" in text, error=repr(e))
        if "exist" not in text and "550" not in text:
            raise
    finally:
        s.last = time.monotonic()
    s.ftp.cwd(dest)
    return True


class Deploy:
    """Upload with a read-back and a one-per-file backup.

    In `dry_run` mode the byte transfers are recorded but not made: prepare can
    then walk the exact plan (same order, same remotes, same hashes) without the
    device or the card time.  Every other check still runs."""

    def __init__(self, s, r, dry_run: bool = False):
        self.s, self.r, self.dry_run = s, r, dry_run
        self.ops = r.setdefault("dry_run_ops", []) if dry_run else None
        self.stats = {"put": 0, "get": 0, "delete": 0}
        # A retained install may have been changed on the device between slots
        # (an interrupted upload, a file the operator replaced).  A whole-file
        # difference that prepare already found is replaced, not fatal; the
        # original backup stays the one restore --full would put back.
        self.allow = set()

    def _record(self, op, **fields):
        self.stats[op] = self.stats.get(op, 0) + 1
        if self.ops is not None:
            self.ops.append(dict(op=op, **fields))

    def put(self, local, dest, known_present=None):
        dev = S().device
        assert dest.startswith((dev["data_root"] + "/", dev["app_root"] + "/")), dest
        assert ".." not in dest.split("/")
        wanted = sha(local)
        parent, filename = dest.rsplit("/", 1)
        existed = (filename in names(self.s, parent + "/")
                   if known_present is None else known_present)
        current = out() / "current-readback.bin"
        row = next((x for x in self.r["changes"] if x["remote"] == dest), None)
        if existed:
            if not self.dry_run:
                self.s.execute("get", dest, str(current))
                actual = sha(current)
            else:
                actual = row.get("deployed_sha256") if row else None
                self._record("get", remote=dest, why="pre-overwrite backup")
            if row:
                restored = row.get("restored") in (True, "originally absent marker removed")
                if actual is not None:
                    if dest not in self.allow:
                        assert actual == row["deployed_sha256"] or (
                            restored and actual == row.get("before_sha256")), \
                            "unexpected changed device file " + dest
                    if restored and actual != row["deployed_sha256"]:
                        row["absent_now"] = False
            if actual == wanted:
                row and row.update(deployed_sha256=wanted, restored=False)
                row and row.update(source=str(local))
                row and row.pop("retained", None)
                self.r["verified"][dest] = wanted
                save(self.r)
                self._record("present", remote=dest, sha256=wanted)
                return
        if not row:
            backup = out() / ("before-%03d.bin" % len(self.r["changes"]))
            if existed and not self.dry_run:
                backup.write_bytes(current.read_bytes())
            row = {"remote": dest, "existed": existed,
                   "backup": str(backup) if existed else None,
                   "before_sha256": (sha(backup) if existed and not self.dry_run else
                                     (actual if existed else None))}
            self.r["changes"].append(row)
        row["deployed_sha256"] = wanted
        row["restored"] = False
        row["source"] = str(local)
        row.pop("retained", None)
        save(self.r)
        self._record("put", remote=dest, sha256=wanted, local=str(local))
        if not self.dry_run:
            self.s.execute("put", dest, str(local))
            self.s.execute("get", dest, str(current))
            assert sha(current) == wanted, "deployment read-back mismatch " + dest
        self.r["verified"][dest] = wanted
        save(self.r)

    def absent_marker(self, dest):
        """Acquire the marker this arm must not see: back it up, then remove it."""
        row = next((x for x in self.r["changes"] if x["remote"] == dest), None)
        parent, filename = dest.rsplit("/", 1)
        if filename not in names(self.s, parent + "/"):
            return
        assert row, "marker was not acquired by this deployment"
        check = out() / "marker-check.bin"
        if not self.dry_run:
            self.s.execute("get", dest, str(check))
            assert sha(check) == row["deployed_sha256"]
            remove_owned(self.s, dest)
        else:
            self._record("delete", remote=dest)
        row["absent_now"] = True
        save(self.r)


def remote_entries() -> list:
    return S().entries()


def _small_resume_set(entries):
    """The files the pack id does not cover: shaders plus every tree file."""
    return [e for e in entries
            if e.role == "shader.app" or e.tree is not None]


def _prior(receipts) -> dict:
    """Verification maps from earlier slots, read-only."""
    prior: dict = {}
    for spec in receipts:
        path = Path(spec["path"])
        if not path.is_absolute():
            path = S().base / path
        if not path.exists():
            if spec.get("optional", True):
                continue
            raise AssertionError("a declared prior receipt is missing: %s" % path)
        data = json.loads(path.read_text())
        for key, want in (spec.get("require") or {}).items():
            assert data.get(key) == want, \
                "prior receipt %s does not say %s=%r (%r)" % (path.name, key, want,
                                                              data.get(key))
        if "verified" in data:
            prior.update({(k if k.startswith("ux0:") else "ux0:/" + k): v
                          for k, v in data["verified"].items()})
        for f in data.get("files", []):
            if f.get("verified"):
                prior[f["remote"]] = f["sha256"]
    roll = S().data.get("prior_rollover")
    if roll:
        receipt = S().base / roll["receipt"]
        shutdown = S().base / roll["shutdown"]
        if receipt.exists() and shutdown.exists():
            old = json.loads(receipt.read_text())
            closed = json.loads(shutdown.read_text())
            if old.get("phase") == roll.get("phase", "restored") and closed.get("restore_verified"):
                current = dict(old.get("verified", {}))
                for row in old.get("changes", []):
                    if row.get("restored") is True:
                        current[row["remote"]] = row["before_sha256"]
                    elif row.get("restored") == "originally absent marker removed":
                        current.pop(row["remote"], None)
                prior.update(current)
    return prior


# ---------------------------------------------------------------------------
# bind
# ---------------------------------------------------------------------------
def bind(write: bool = True) -> dict:
    """Check the pack, the trees and the candidate against the session pins and
    write each arm's run.cfg plus bindings.json."""
    s = S()
    summary = s.verify()
    if write:
        bindings = s.bindings()
        (out() / "bindings.json").write_text(json.dumps(bindings, indent=2))
        summary["bindings"] = str(out() / "bindings.json")
        print(json.dumps({k: v for k, v in summary.items() if k != "bindings"}), flush=True)
    return summary


# ---------------------------------------------------------------------------
# prepare
# ---------------------------------------------------------------------------
def prepare(dry_run: bool = False) -> dict:
    """Upload every pack entry plus the declared trees, or resume.

    A resume (phase 'restored') reuses the receipt's verification map only when
    the device's pack-id marker reads back as the pinned id; the shaders, the
    London set and the NPC set are re-hashed from the device either way.  A
    mismatch trusts nothing and reads every file back.

    A restore that kept the install (`install_retained`) leaves the pack id and
    every uploaded file in place, so this path costs the marker read plus one
    read per small file (shaders and tree files) and uploads only what differs:
    seconds, not the quarter-hour a full re-upload needs.

    `dry_run` walks that same plan (same order, same remotes, same hashes) with
    the byte transfers recorded instead of made, on a copy of the receipt: the
    receipt file is never written, so a later real prepare compares the device
    against what is actually there rather than against a plan that never ran.
    """
    if not dry_run:
        return _prepare()
    with dry_run_receipt():
        result = _prepare(dry_run=True)
        # The transfer record still leaves the dry run (plan prints it); it just
        # never lands in the receipt on disk.
        result["dry_run_ops"] = state().get("dry_run_ops", [])
    return result


def _prepare(dry_run: bool = False) -> dict:
    s = S()
    guard(start=True)
    started = time.time()
    r = state()
    assert r.get("phase") in (None, "", "assets-verified", "restored"), \
        "prepare refused in phase %r; finish or restore the open arm first" % r.get("phase")
    m = s.manifest()
    p = s.pack
    s.pack_source()
    assert m["pack_id"] == p["pack_id"]
    entries = s.entries()
    assert len(entries) == s.data["expected_files"], \
        "staged file count changed: %d" % len(entries)
    required = list(s.data.get("required_directories", []))
    for tree in s.trees:
        required.append(tree["destination"])
        # Only a set that carries textures needs its textures/ directory.
        if any(e["path"].split("/")[-2:-1] == ["textures"]
               for e in s.tree_manifest(tree)["entries"]):
            required.append(tree["destination"] + "/textures")
    prior = _prior(s.data.get("prior_receipts", []))
    resumed = r.get("phase") == "restored"
    r.update(phase="preparing", pack_id=m["pack_id"], pack_source=m["source"],
             assets_expected=len(entries))
    r.pop("resume_replaced", None)
    r.pop("resume_small_changed", None)
    save(r)
    with signal_safe(), ftp_session() as sock:
        d = Deploy(sock, r, dry_run=dry_run)
        reads = 0
        listing: dict = {}
        r["created_dirs"] = [dest for dest in required if ensure_dir(sock, dest)]
        save(r)
        if resumed:
            probe = out() / "pack-id-probe.bin"
            have = False
            if not dry_run:
                try:
                    sock.execute("get", s.device["data_root"] + "/pack-id", str(probe))
                    reads += 1
                    have = probe.read_text().strip() == p["pack_id"]
                except Exception:
                    have = False
            else:
                have = p["pack_id"] in prior.get(s.device["data_root"] + "/pack-id", "")
            r["resume_marker"] = "match" if have else "mismatch"
            retained = r.get("install_retained") or {}
            r["resume_from"] = ("install_retained" if have and retained.get("files")
                                else "pack-id marker" if have else "nothing")
            own = {e.remote: e.sha256 for e in entries}
            if have:
                prior.update({k: v for k, v in r.get("verified", {}).items()
                              if k in own and own[k] == v})
            else:
                prior = {}
            save(r)
            small = _small_resume_set(entries)
            replaced = []
            for e in small:
                check = out() / "current-readback.bin"
                if not dry_run:
                    sock.execute("get", e.remote, str(check))
                    reads += 1
                    same = sha(check) == e.sha256
                else:
                    same = prior.get(e.remote) == e.sha256
                    d._record("get", remote=e.remote, why="resume re-hash")
                if not same:
                    # The file differs from the staged one: upload it (with a
                    # read-back) instead of refusing the resume; the receipt
                    # records which files needed it.
                    replaced.append({"remote": e.remote,
                                     "staged_sha256": e.sha256})
                    prior.pop(e.remote, None)
                    r.get("verified", {}).pop(e.remote, None)
                    d.allow.add(e.remote)
            r["resume_small_changed"] = len(replaced)
            if replaced:
                r["resume_replaced"] = replaced
            save(r)
        for e in entries:
            assert sha(e.local) == e.sha256, "a staged file changed: " + str(e.local)
            parent, filename = e.remote.rsplit("/", 1)
            if parent not in listing:
                listing[parent] = names(sock, parent + "/")
            if prior.get(e.remote) == e.sha256 and filename in listing[parent]:
                r["verified"][e.remote] = e.sha256
                continue
            d.put(e.local, e.remote, filename in listing[parent])
        got = sum(1 for e in entries if r["verified"].get(e.remote) == e.sha256)
        assert got == len(entries), "verified %d of %d" % (got, len(entries))
    r["phase"] = "assets-verified"
    r["after_exit_observed"] = False
    r["assets_verified"] = len(entries)
    r["resume_stats"] = {"puts": d.stats["put"], "gets": d.stats["get"] + reads,
                         "reads": reads,
                         "files": len(entries),
                         "seconds": round(time.time() - started, 3)}
    save(r)
    print("ASSETS VERIFIED", len(entries), flush=True)
    return {"phase": r["phase"], "files": len(entries), "puts": d.stats["put"],
            "gets": d.stats["get"] + reads, "resume": r.get("resume_from"),
            "seconds": r["resume_stats"]["seconds"]}


# ---------------------------------------------------------------------------
# install
# ---------------------------------------------------------------------------
def paced_row(r: dict, arm: str) -> dict:
    """The row an arm left behind: the continuation gate is its normal exit,
    whatever its assertions said."""
    return ((r.get("results") or {}).get(arm) or {})


def install(arm: str) -> dict:
    """Install one arm.  The six paced arms share one slot; each arm's gate is
    the previous arm's row with a normal exit, not its result."""
    s = S()
    guard(start=True)
    r = state()
    spec = s.arm(arm)
    assert arm in s.arm_names, arm
    assert arm not in r["results"], "arm already run; one run per arm"
    if spec.paced:
        paced = [a.name for a in s.paced]
        i = paced.index(arm)
        if i == 0:
            assert r["phase"] in ("assets-verified", "restored"), \
                "the first arm needs a verified prepare (phase %r)" % r["phase"]
        else:
            prev = paced[i - 1]
            assert paced_row(r, prev).get("normal_exit") is True, \
                "%s must exit normally before %s installs (phase %r, row %r)" % (
                    prev, arm, r["phase"],
                    (r.get("results") or {}).get(prev, {}).get("result"))
    else:
        # The attended session runs alone after a fresh prepare, or in the same
        # slot right after an arm that exited normally (its install replaces the
        # eboot and run.cfg and re-acquires the autoexit marker).
        if r["phase"] not in ("assets-verified", "restored"):
            installed = (r.get("installed") or {}).get("arm")
            assert installed and paced_row(r, installed).get("normal_exit") is True, \
                "the attended session needs a verified prepare or the previous arm " \
                "(%s) with a normal exit (phase %r)" % (installed, r["phase"])

    snap = s.archive()
    info = json.loads((snap / "result.json").read_text())
    binary = snap / "vita/eboot.bin"
    assert info["source"] == s.data["candidate"]["revision"] and \
        sha(binary) == info["eboot_sha256"]
    config = out() / (arm + "-run.cfg")
    bound = json.loads((out() / "bindings.json").read_text())[arm]
    assert bound["eboot_sha256"] == sha(binary) and bound["config_sha256"] == sha(config)
    assert not spec.get("capture") or not spec.paced, \
        "live capture is only meaningful for the attended session"

    marker_text = s.data.get("marker_text", "bounded AMR candidate\n")
    marker = out() / "marker"
    marker.write_text(marker_text)
    with signal_safe(), ftp_session() as sock:
        d = Deploy(sock, r)
        d.put(binary, s.device["app_root"] + "/eboot.bin")
        d.put(config, s.device["config"])
        d.put(marker, s.device["marker"])
        # Paced arms keep the autoexit file so the run exits by itself at its
        # tick cap.  The attended session needs START, and START is ignored while
        # the autoexit file exists, so acquire it (one backup of the operator's
        # own file) and remove it; restore puts the original back and reads it
        # back.  A failed attended run leaves the row removed, so restore still
        # returns the operator's marker.
        if not spec.paced:
            d.absent_marker(s.device["marker"])
        d.absent_marker(s.device["data_root"] + "/render-audit")
        if "amr.log" in names(sock, s.device["data_root"] + "/"):
            sock.execute("get", s.device["log"], str(out() / (arm + "-previous.log")))
            remove_owned(sock, s.device["log"])
    r["installed"] = {"arm": arm, "binary": s.data["candidate"]["revision"],
                      "source": info["source"], "kind": spec.kind,
                      "eboot_sha256": sha(binary), "config_sha256": sha(config),
                      "ticks": spec.ticks}
    r["phase"] = arm + "-installed"
    r["after_exit_observed"] = False
    save(r)
    print(json.dumps(r["installed"]), flush=True)
    return r["installed"]


# ---------------------------------------------------------------------------
# measure / evaluate
# ---------------------------------------------------------------------------
def measure(parsed, row: dict) -> None:
    """Record every measurement the log carries.  A line the session requires
    and the log lacks is appended to row['measure_failures'] by name; this
    function never raises after the app has exited."""
    fails = row.setdefault("measure_failures", [])

    def missing(msg):
        fails.append(msg)

    summary = parsed.summary
    if not summary:
        missing("game frames summary line missing")
    else:
        row.update(summary)
    audio = parsed.audio
    if "mix" not in audio:
        missing("audio mix line missing")
    else:
        row["audio_mix_frames"] = audio["mix"]["frames"]
        row["audio_mix_total_ms"] = audio["mix"]["total_ms"]
        row["audio_mix_ms_per_tick"] = audio["mix"]["ms_per_tick"]
    if "voices" not in audio:
        missing("audio mix voices line missing")
    else:
        row["audio_voices"] = audio["voices"]
    split = parsed.skin_split
    if not split:
        missing("skin split line missing")
    else:
        row["skin_split"] = split
    phases = parsed.phases
    if not {"instantiate", "collision", "startup"} <= set(phases):
        missing("startup phases missing")
    row["startup_phases_ms"] = phases
    row["startup_to_first_tick_ms"] = round(
        sum(v for k, v in phases.items() if k != "ticks"), 1)
    io = parsed.io
    row["io"] = io
    for phase in ("load", "link", "instantiate"):
        if phase not in io:
            missing("io %s line missing" % phase)
    row["io_bodies"] = parsed.io_bodies
    if "instantiate" not in parsed.io_bodies:
        missing("io bodies instantiate line missing")
    body = parsed.first("body_fetch")
    if not body:
        missing("instantiate body fetch line missing")
    else:
        row["body_fetch"] = {"read_ms": float(body.group(1)),
                             "share_pct": float(body.group(2)),
                             "read_call_ms": float(body.group(3)),
                             "fetches": int(body.group(4))}
    if not parsed.has("collision_sub"):
        missing("collision sub-phase line missing")
    else:
        c = parsed.first("collision_sub")
        row["collision_sub"] = [float(x) for x in c.match.groups()[:-1]]
    if not parsed.has("instantiate_sub"):
        missing("instantiate sub-phase line missing")
    else:
        i = parsed.first("instantiate_sub")
        row["instantiate_sub"] = [float(x) for x in i.match.groups()[:-1]]
    scale = parsed.scale
    if not scale:
        missing("render scale line missing")
    else:
        row["render_scale"] = scale
        cfg = parsed.first("scale_cfg")
        scale["config_line"] = cfg.text if cfg else None
        scale["config_path"] = cfg.group(2) if cfg else None
    rw = parsed.read_window
    if not rw:
        missing("package read window line missing")
    else:
        row["read_window"] = rw
    row["bisect"] = parsed.bisect
    row["grade_mode"] = parsed.grade_mode
    if not parsed.grade_mode:
        missing("grade_mode line missing")
    if parsed.audit:
        row["render_audit"] = parsed.audit
    elif S().data.get("require_audit", True):
        missing("render_audit line missing")
    row["gpu"] = parsed.gpu
    probes = parsed.probes
    if probes:
        row["character_probes"] = probes
    row["shader_sizes"] = {k: v["bytes"] for k, v in parsed.shaders.items()}
    scene = parsed.scene
    upload = parsed.scene_upload
    if not scene:
        missing("game scene line missing")
    if not upload:
        missing("render scene upload line missing")
    if scene and upload:
        row["scene_draws"] = scene["draws"]
        row["submitted_draws"] = upload["draws"]
        row["scene_vertices"] = scene["vertices"]
        row["scene_triangles"] = upload["triangles"]
        row["scene_textures"] = scene["textures"]
        if upload["draws"] <= 0:
            missing("the renderer submitted no draw")
        if upload["draws"] > scene["draws"]:
            missing("submitted more draws than the scene has")
    tex = parsed.textures
    if not tex:
        missing("render texture load line missing")
    else:
        row["textures_loaded"] = tex["loaded"]
        row["textures_missing"] = tex["missing"]
        if "mip_filter" in tex:
            row["mip_filter"] = tex["mip_filter"]
        if S().expect.get("require_scene_mips") and "mip_filter" not in tex:
            missing("render texture mip filter line missing")
    # CK's scene level chains: the line that says which chain policy ran, and the
    # chain upload totals.  A log from before CK has neither and only fails a
    # session that asks for them.
    mips = parsed.scene_mips
    if mips:
        row["scene_mips"] = mips
    elif S().expect.get("require_scene_mips"):
        missing("render scene_mips line missing")
    chain = parsed.scene_chain
    if chain:
        row["scene_chain"] = chain
    elif S().expect.get("require_scene_mips"):
        missing("render scene texture chain line missing")
    row["npc"] = parsed.npc
    if "manifest" not in row["npc"]:
        missing("game npc manifest line missing")
    if "upload" not in row["npc"]:
        missing("render npc upload line missing")
    if "bind" not in row["npc"]:
        missing("game npc bind line missing")
    if "skin" not in row["npc"]:
        missing("game npc skin line missing")
    row["windows"] = parsed.windows
    return None


def _check(cond, msg):
    assert cond, msg


def pad_path() -> str:
    """The device path of the live pad transcript (AW18: ux0:data/amr/pad.txt)."""
    s = S()
    return s.device.get("pad") or (s.device["data_root"] + "/pad.txt")


# A pad row is `dt lx ly rx ry context_down`: one sample per frame while
# pad_record is on (docs/LIVE_PAD.md).
PAD_COLUMNS = 6


def fetch_pad() -> dict:
    """GET only: record the live pad transcript the attended arm wrote.

    pad.txt is a new AMR-owned file and stays on the device; nothing here
    writes, moves or removes it.  The transcript is validated before it is
    recorded: one row per sample, six columns, a float dt and bytes in 0..255,
    so a truncated or reordered transcription fails the attended arm by name
    instead of being filed as evidence.
    """
    s = S()
    remote = pad_path()
    dest = out() / str(s.data.get("pad_file", "attended-pad.txt"))
    with signal_safe(), ftp_session() as sock:
        _check("pad.txt" in names(sock, s.device["data_root"] + "/"),
               "pad.txt is absent: pad_record did not write it")
        sock.execute("get", remote, str(dest))
    text = dest.read_text(errors="replace")
    lines = text.splitlines()
    _check(bool(lines), "pad.txt is empty")
    for line in lines:
        parts = line.split()
        _check(len(parts) == PAD_COLUMNS,
               "pad row is not dt lx ly rx ry context_down: " + line)
        float(parts[0])
        _check(all(0 <= int(x) <= 255 for x in parts[1:]),
               "pad byte out of range: " + line)
    return {"path": remote, "local": str(dest), "bytes": dest.stat().st_size,
            "sha256": sha(dest), "samples": len(lines),
            "first": lines[0], "last": lines[-1]}


def evaluate(arm: str, text: str, row: dict, r: dict, stills=None) -> dict:
    """The post-exit checks for one arm, shared by run() and record()."""
    s = S()
    spec = s.arm(arm)
    expect = dict(s.expect)
    expect.update(spec.get("expect", {}))
    if spec.kind == "scene":
        import scene_session
        return scene_session.evaluate(spec, text, row)
    parsed = logparse.parse_log(text)
    if spec.kind == "headless":
        from headless import evaluate
        return evaluate(spec, text, row)

    # Unknown lines are evidence, never a failure: a new diagnostic line must
    # not strand a slot (the att9/att11 lesson).
    row["unknown_lines"] = len(parsed.unknown)
    row["unknown_samples"] = parsed.unknown[:5]
    row["extras"] = len(parsed.extras)

    _check("game result ok" in text, "the run did not print game result ok")
    result = parsed.result
    _check(result is not None, "game result line missing")
    frames = result["frames"]
    _check(frames > 0, "no frame was rendered")
    _check(result["pose_van"] == 0, "live character pose incomplete")
    if spec.paced:
        _check(frames == spec.ticks, "the run did not reach its tick cap")
    _check("script error groups 0" in text, "the run reported script errors")
    _check("path cooked" in text, "candidate did not use the cooked collision cache")
    _check("collision identity: default PASS" in text, "cooked cache identity not accepted")
    skin = parsed.first("skin_start")
    _check(skin is not None, "game skin participants line missing")
    row["skin_participants"] = int(skin.group(1))
    expected_post=(spec.get("expect") or {}).get("post_impl")
    if expected_post is not None:
        _check(re.findall(r"render: post_impl (math|lut) ", text)==[expected_post], "post implementation identity missing/mismatched")
    expected_hsr=(spec.get("expect") or {}).get("hsr_opaque")
    if expected_hsr is not None:
        _check(re.findall(r"render: hsr_opaque ([01])", text)==[str(expected_hsr)], "HSR identity missing/mismatched")
        if expected_hsr:
            for shader in ("tex_f_opaque", "tex_lit_f_post_opaque", "tex_char_f_post_opaque"):
                _check(parsed.shaders.get(shader, {}).get("discard") is False, "no-discard shader missing: " + shader)
    bits = len(parsed.bit_rows)
    if spec.get("bitdump"):
        _check(bits == spec.ticks, "bit dump rows missing: %d" % bits)
    else:
        _check(bits == 0, "the attended session must not dump bits")
    _check("profile on" not in text and "perf categories:" not in text,
           "the run left profiling on")

    measure(parsed, row)
    _check(not row["measure_failures"],
           "measure failed after exit: " + "; ".join(row["measure_failures"]))
    # The startup phase lines the slot wants on the record (load, link,
    # instantiate, collision, startup): an arm that names them fails when the
    # log lacked one, so a startup regression is never silently unmeasured.
    want_phases = expect.get("startup_phases")
    if want_phases:
        have = row.get("startup_phases_ms") or {}
        missing = [p for p in want_phases if p not in have]
        _check(not missing, "the startup phase lines are missing: %s" % ", ".join(missing))

    # The scene and NPC counts every arm shares.
    if "scene_textures" in expect:
        _check(row.get("scene_textures") == expect["scene_textures"],
               "the scene reports %r textures, the session pins %r" % (
                   row.get("scene_textures"), expect["scene_textures"]))
    if "submitted_draws" in expect:
        _check(row.get("submitted_draws") == expect["submitted_draws"],
               "the renderer submitted %r draws, the session pins %r" % (
                   row.get("submitted_draws"), expect["submitted_draws"]))
    if "npc_rows" in expect:
        _check((row.get("npc") or {}).get("manifest", {}).get("rows") ==
               expect["npc_rows"], "the NPC manifest is not the pinned row set")

    # The arm's identity: audit triple, grade mode, scale, shader sizes.
    if spec.audit:
        got = row.get("render_audit") or {}
        _check([got.get("mode"), got.get("scene_cull"), got.get("scene_cull_flip")] ==
               list(spec.audit),
               "the %s arm reports the audit line %r, expected %r" % (
                   arm, got.get("line"), spec.audit))
    if spec.get("grade_mode"):
        _check(row.get("grade_mode") == spec["grade_mode"],
               "the %s arm reports grade_mode %r, expected %r" % (
                   arm, row.get("grade_mode"), spec["grade_mode"]))
    scale = row.get("render_scale") or {}
    if spec.get("scale") is not None:
        _check(scale.get("scale") == spec["scale"],
               "the %s arm reports scale %r, expected %r" % (
                   arm, scale.get("scale"), spec["scale"]))
        want_target = (None if spec["scale"] == 1.0 and spec.get("grade_mode") != "post"
                       else [int(960 * spec["scale"] + 0.5),
                             int(544 * spec["scale"] + 0.5)])
        if want_target is None:
            _check(scale.get("target") is None and not scale.get("upscale"),
                   "the %s arm made a scene target" % arm)
        else:
            _check(scale.get("target") == want_target and scale.get("upscale"),
                   "the %s arm scene target is %r, expected %r" % (
                       arm, scale.get("target"), want_target))
        _check(scale.get("display") == [960, 544], scale.get("display"))
    if spec.get("expected_shader_sizes"):
        want = spec["expected_shader_sizes"]
        got = row.get("shader_sizes") or {}
        for name, size in want.items():
            _check(got.get(name) == size,
                   "the %s arm loaded %s at %r B, expected %d" % (
                       arm, name, got.get(name), size))
    # CK: the scene level-chain policy is the arm's identity alongside the audit
    # triple.  `fixed` runs the default 1, `nomips` the A/B 0, and an arm that
    # asked for 0 must also have logged its bisect line.
    want_mips = expect.get("scene_mips")
    if want_mips is not None:
        got_mips = (row.get("scene_mips") or {}).get("value")
        _check(got_mips == int(want_mips),
               "the %s arm reports scene_mips %r, expected %r" % (
                   arm, got_mips, int(want_mips)))
        want_filter = "on" if int(want_mips) else "off"
        _check(row.get("mip_filter") == want_filter,
               "the %s arm reports mip filter %r, expected %r" % (
                   arm, row.get("mip_filter"), want_filter))
    if "bisect" in expect:
        want_bisect = {k: str(v) for k, v in (expect["bisect"] or {}).items()}
        got_bisect = row.get("bisect") or {}
        _check(got_bisect == want_bisect,
               "the %s arm logged the bisect set %r, expected %r" % (
                   arm, got_bisect, want_bisect))

    # The 900 bit rows: the first paced arm against the host dump, every other
    # paced arm against the first one in the same slot.
    if spec.get("bit_match") is not None:
        ref = spec["bit_match"]
        ref_row = (r.get("results") or {}).get(ref) or {}
        ref_bits = ref_row.get("bit_rows")
        _check(ref_bits is not None, "the %s bit reference is missing" % ref)
        _check(parsed.bit_rows == ref_bits,
               "the %s bit rows differ from %s" % (arm, ref))
        row["bit_match"] = {"against": ref, "frames": len(parsed.bit_rows),
                            "identical": True,
                            "sha256": _digest(parsed.bit_rows)}
    elif spec.get("bitdump"):
        row["bit_rows"] = parsed.bit_rows
        row["bit_match"] = {"against": None, "frames": len(parsed.bit_rows),
                            "sha256": _digest(parsed.bit_rows)}
        host_ref = s.bit.get("host_ref")
        if host_ref:
            path = Path(host_ref)
            if not path.is_absolute():
                path = out() / host_ref
            if path.exists():
                host = [l for l in path.read_text(errors="replace").splitlines()
                        if l.startswith("bits ")]
                _check(host == parsed.bit_rows,
                       "the %s bit rows differ from the host dump %s" % (arm, path))
                row["host_bit_match"] = {"against": str(path), "frames": len(host)}

    # The matched stills: each grab must land inside the witness frame window.
    # Every grab is recorded first (witness frame, landed frame, bracket, whether
    # the end marker was already in the log) and judged afterwards, so a still
    # that lands outside its window or after the app exited still leaves its
    # exact frame in the row: the PNG overlay carries the same F<n>.
    if spec.get("stills"):
        live = stills is not None
        got = {st["still"]: st for st in (stills if live else (row.get("stills") or []))}
        recorded = []
        for still in s.stills:
            st = dict(got.get(still["name"]) or {})
            path = out() / (arm + "-" + still["name"] + ".png")
            if live:
                _check(st, "the %s still did not fire (%s)" % (
                    still["name"], still["witness"]))
            else:
                # record() has no capture of its own. It accepts the stills the
                # run left in OUT; when the row did not keep the frame bracket,
                # the log is the witness: the first frame at or after the
                # witness line, which is exactly what the live grab brackets.
                fb, fa = st.get("frame_before"), st.get("frame_after")
                derived = None
                if fb is None and fa is None:
                    seen = [int(r.group(1)) for r in parsed.all("bits")] + \
                           [int(r.group(1)) for r in parsed.all("render_pose")]
                    later = [f for f in seen if f >= still["frame"]]
                    derived = min(later) if later else None
                    fb = derived
                st = {"still": still["name"], "what": still["what"], "image": str(path),
                      "trigger": still["witness"], "witness_frame": still["frame"],
                      "frame_before": fb, "frame_after": fa, "while_running": None,
                      "recovered_from_run_directory": True}
                if derived is not None:
                    st["frame_derived_from_log"] = True
            fb, fa = st.get("frame_before"), st.get("frame_after")
            frame = fb if fb is not None else fa
            _check(frame is not None, "the %s still has no frame reading" % still["name"])
            if fb is not None and fa is not None:
                _check(fa >= fb, "the %s frame bracket is reversed (%r..%r)" % (
                    still["name"], fb, fa))
            st["frame"] = frame
            # The overlay in the PNG prints the same frame the log bracket read.
            st["overlay"] = "F%d" % frame if frame is not None else None
            recorded.append(st)
        row["stills"] = recorded
        for still, st in zip(s.stills, recorded):
            path = Path(st["image"])
            frame = st["frame"]
            _check(path.exists() and path.stat().st_size > 0,
                   "the %s still is not on disk: %s" % (still["name"], path))
            tol = int(still.get("tolerance", s.expect.get("still_tolerance", 150)))
            _check(still["frame"] <= frame <= still["frame"] + tol,
                   "the %s still landed on frame %d, outside %d..%d of %s" % (
                       still["name"], frame, still["frame"], still["frame"] + tol,
                       still["witness"]))
            if still.get("min_frame"):
                _check(frame >= still["min_frame"],
                       "the %s still is frame %d; the session needs >= %d" % (
                           still["name"], frame, still["min_frame"]))
            # A still that must be grabbed while the world runs: the end marker
            # must not be in the polled log yet (att14's s3 landed on frame 861,
            # after the tick cap, and came out black) and the landing frame must
            # be inside the run.
            if st.get("ended_at_grab") is not None:
                _check(st["ended_at_grab"] is False,
                       "the %s still was grabbed after the app exited (frame %d)" % (
                           still["name"], frame))
                _check(st.get("while_running") is True,
                       "the %s still was not grabbed while the app ran" % still["name"])
            if still.get("max_frame"):
                _check(frame <= still["max_frame"],
                       "the %s still landed on frame %d, too late to be while the app "
                       "ran (<= %d)" % (still["name"], frame, still["max_frame"]))

    # The route: a paced arm follows the same path and completes every stop.
    if spec.paced:
        _check(parsed.has("route_reached"), "the route did not report its stop count")
        reached = parsed.first("route_reached")
        _check(reached.group(1) == spec.get("route"), "the route name changed")
        _check(int(reached.group(2)) == int(reached.group(3)),
               "the route did not complete: %s/%s" % (reached.group(2), reached.group(3)))
        _check("autopilot paced" in text, "the paced arm is not the paced autopilot")
        # The audio and skin lines must agree with each other and the tick.
        av = row.get("audio_voices") or {}
        ss = row.get("skin_split") or {}
        _check(av and av["frames"] == row.get("audio_mix_frames"),
               "the audio lines disagree on the output frames")
        _check(av["voice_frames"] > 0 and 0 <= av["silent_frames"] <= av["voice_frames"],
               "the silent share is not inside the voice-frames")
        want = 100.0 * (av["voice_frames"] - av["silent_frames"]) / av["voice_frames"]
        _check(abs(av["mixed_pct"] - want) <= 0.05,
               "the mixed share %r does not match its counts" % av["mixed_pct"])
        _check(ss and ss["frames"] > 0 and ss["frames"] <= row["frames"],
               "the skin split covered no frame of the run")
        _check(ss["lanes"] == row["skin_participants"],
               "the skin split ran on %d lanes, the worker line says %d" % (
                   ss["lanes"], row["skin_participants"]))
        _check(ss["spread_max"] >= ss["spread_mean"] >= 0,
               "the lane spread series is inconsistent")
    else:
        # The attended session runs on the live pad: no autopilot and no route,
        # so the route and audio-agreement checks above do not apply.  Its own
        # evidence is the pad transcript (GET only), whether the operator's START
        # stopped the run, and the poses/renders of every frame it reports.
        _check("autopilot no" in text, "the attended run is not on the live pad")
        _check("pad errors 0" in text, "the live pad reported input errors")
        row["stopped_by_start"] = "stopped by START" in text
        row["pad"] = fetch_pad()

    row["unknown_lines"] = len(parsed.unknown)
    row.update({"binary": s.data["candidate"]["revision"], "kind": spec.kind,
                "result": "ok", "normal_exit": True})
    return row


def _digest(rows) -> str:
    import hashlib
    h = hashlib.sha256()
    for line in rows:
        h.update(line.encode("utf-8", "replace") + b"\n")
    return h.hexdigest()


# ---------------------------------------------------------------------------
# capture / run
# ---------------------------------------------------------------------------
def poll_target(spec: dict, taken, frame) -> float:
    """The poll interval for this moment of an arm's run.

    The arm's own `poll_interval` is the base cadence (AW18 spared the console
    with 5 s on the measured arm, 20 s on the attended one).  Just before each
    still's window the cadence drops to that still's `fast_poll` (0.5 s), because
    a 5 s poll walks past a witness printed at f89 and the grab lands at f253
    (att15 s1).  Each still may override `fast_from` (the frame the fast poll
    starts), `fast_lead` (frames before the witness, when `fast_from` is absent),
    `fast_until` and `fast_poll` in the session file.
    """
    target = float(spec.get("poll_interval", 1.0))
    if frame is None:
        return target
    expect = S().expect
    default_fast = float(spec.get("fast_poll", expect.get("fast_poll", 0.5)))
    tol = int(expect.get("still_tolerance", 150))
    for still in S().stills:
        if still["name"] in taken:
            continue
        start = still.get("fast_from")
        if start is None:
            start = int(still["frame"]) - int(
                still.get("fast_lead", expect.get("fast_lead", 200)))
        end = still.get("fast_until",
                        int(still["frame"]) + int(still.get("tolerance", tol)))
        if int(start) <= frame <= int(end):
            target = min(target, float(still.get("fast_poll", default_fast)))
    return target


def capture(label: str) -> None:
    """One frame from the capture device (host only; not used by the tests)."""
    guard()
    subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y",
                    "-f", "avfoundation", "-framerate", "30",
                    "-video_size", "960x544", "-pixel_format", "uyvy422",
                    "-i", "0", "-frames:v", "1", str(out() / (label + ".png"))],
                   check=True, timeout=15)


def run(arm: str) -> dict:
    s = S()
    g = guard(start=True)
    r = state()
    spec = s.arm(arm)
    assert not (r.get("results") or {}).get(arm), "no replay retry"
    assert r["phase"] == arm + "-installed", \
        "run needs an installed arm (phase %r)" % r["phase"]
    assert time.time() < g["deadline_epoch"], \
        "slot deadline reached; restore before return"
    if spec.paced:
        remaining = g["deadline_epoch"] - time.time()
        if remaining < s.time_guard:
            r.setdefault("time_refusals", []).append(
                {"arm": arm, "remaining_s": round(remaining, 1),
                 "at": round(time.time(), 1)})
            r["phase"] = arm + "-refused"
            save(r)
            print("ARM REFUSED %s: %.0f s remain before the slot deadline (< %d s); "
                  "go to restore" % (arm, remaining, s.time_guard), flush=True)
            return {"refused": True, "remaining_s": remaining}
    else:
        reserve = int(spec.get("slot_reserve", 1080))
        assert time.time() + reserve < g["deadline_epoch"], \
            "insufficient slot time for run and restoration"

    r["phase"] = arm + "-running"
    save(r)
    args = ["ffmpeg", "-hide_banner", "-loglevel", "error", "-y",
            "-f", "avfoundation", "-framerate", "30", "-video_size", "960x544",
            "-pixel_format", "uyvy422", "-i", "0", "-r", "10", "-c:v", "libx264",
            "-preset", "ultrafast", "-crf", "18", str(out() / (arm + ".mp4"))]
    log = out() / (arm + ".log")
    failure = None
    row: dict = {}
    with (out() / (arm + "-capture.log")).open("w") as vf:
        video = subprocess.Popen(args, stdout=vf, stderr=subprocess.STDOUT) \
            if spec.get("capture") else None
        r["capture_pid"] = video.pid if video else None
        save(r)
        try:
            if video:
                time.sleep(2)
                assert video.poll() is None, "capture failed before launch"
            with CONNECT((s.device["host"], int(s.device["launch_port"])),
                         timeout=5) as sock:
                sock.sendall(("launch %s\n" % s.device["app"]).encode())
                sock.shutdown(socket.SHUT_WR)
                response = sock.recv(4096).decode(errors="replace")
            assert "launch" in response.lower(), response
            started = time.monotonic()
            ended = False
            stills: list = []
            window = float(spec.get("run_window", 240))
            # The paced arms hold one FTP session for the whole poll loop: a
            # reconnect per poll costs a lock release and two seconds of server
            # cleanup, which is longer than the 0.5 s cadence a still window
            # needs.  The attended session opens one per poll (AW16): the owner
            # may play for many minutes and no session should sit idle that long.
            with contextlib.ExitStack() as stack:
                held = None
                if spec.paced:
                    stack.enter_context(signal_safe())
                    held = stack.enter_context(ftp_session())
                while time.monotonic() - started < window:
                    iter_start = time.monotonic()
                    if held is not None:
                        if "amr.log" in names(held, s.device["data_root"] + "/"):
                            held.execute("get", s.device["log"], str(log))
                    else:
                        with signal_safe(), ftp_session(timeout=20) as sock:
                            if "amr.log" in names(sock, s.device["data_root"] + "/"):
                                sock.execute("get", s.device["log"], str(log))
                    text = log.read_text(errors="replace") if log.exists() else ""
                    parsed_now = logparse.parse_log(text)
                    frame = parsed_now.last_frame
                    for st in stills:
                        if st.get("frame_after") is None and frame is not None:
                            st["frame_after"] = frame
                    if spec.get("stills"):
                        done = {st["still"] for st in stills}
                        for still in s.stills:
                            if still["name"] in done or still["witness"] not in text:
                                continue
                            label = arm + "-" + still["name"]
                            # The grab is taken on the first poll that sees the
                            # witness; whether the end marker is already in the
                            # log decides if the app was still running.
                            ended_at_grab = all(
                                marker in text
                                for marker in spec.get("end_marker", ["game result"]))
                            capture(label)
                            stills.append({"still": still["name"], "what": still["what"],
                                           "image": str(out() / (label + ".png")),
                                           "trigger": still["witness"],
                                           "witness_frame": still["frame"],
                                           "frame_before": frame, "frame_after": None,
                                           "elapsed_seconds": round(
                                               time.monotonic() - started, 2),
                                           "while_running": not ended_at_grab,
                                           "ended_at_grab": ended_at_grab})
                            print("STILL %s witness F%d landed F%s" % (
                                label, still["frame"],
                                "?" if frame is None else frame), flush=True)
                    if all(marker in text for marker in spec.get("end_marker", ["game result"])):
                        ended = True
                        break
                    # The cadence is measured from the start of the poll, so a
                    # slow fetch never stacks on the sleep, and it drops to the
                    # still's fast poll inside that still's window.
                    target = poll_target(spec, {st["still"] for st in stills}, frame)
                    time.sleep(max(0.0, target - (time.monotonic() - iter_start)))
            assert ended, \
                "owned app state uncertain: no bounded end marker; stop and inspect"
            if video:
                video.poll()
            try:
                evaluate(arm, text, row, r, stills)
                row.update({"elapsed_seconds": round(time.monotonic() - started, 2),
                            "binary": s.data["candidate"]["revision"],
                            "kind": spec.kind, "result": "ok", "normal_exit": True})
            except AssertionError as e:
                failure = str(e) or e.__class__.__name__
                row["result"] = "failed"
                row["failure"] = failure
                row["normal_exit"] = ({"scene": "scene result ok", "headless": "scenario result ok"}
                                     .get(spec.kind, "game result ok")) in text
                row["binary"] = s.data["candidate"]["revision"]
                row["kind"] = spec.kind
        finally:
            if video:
                if video.poll() is None:
                    video.send_signal(signal.SIGINT)
                    try:
                        video.wait(timeout=10)
                    except subprocess.TimeoutExpired:
                        video.kill()
                        video.wait(timeout=5)
                r["capture_exit"] = video.returncode
            r["capture_stopped"] = True
            save(r)
    # The after-exit image is taken and the row saved for every arm that reached
    # its end marker, passing or failed; the failure is raised last.
    capture(arm + "-after-exit")
    row["after_exit_image"] = str(out() / (arm + "-after-exit.png"))
    row.setdefault("elapsed_seconds", round(time.monotonic() - started, 2))
    row["log_sha256"] = sha(log) if log.exists() else None
    r["results"][arm] = row
    r["phase"] = (arm + "-complete") if failure is None else (arm + "-failed")
    save(r)
    if failure is not None:
        raise AssertionError(failure)
    print(json.dumps({k: row[k] for k in ("normal_exit", "elapsed_seconds", "kind")}),
          flush=True)
    return row


def record(arm: str, log=None) -> dict:
    """Record a paced arm from a log already on the host, without the device.

    The body is evaluate(): exactly the checks a live run applies.  It opens no
    session and cannot rescue a run that really failed."""
    s = S()
    guard()
    r = state()
    assert s.arm(arm).paced, "only the paced arms can be recorded"
    assert r.get("phase") in (arm + "-failed", arm + "-installed", arm + "-running"), \
        "record needs a finished %s attempt (phase %r)" % (arm, r.get("phase"))
    path = Path(log) if log else out() / (arm + ".log")
    assert path.exists(), "the %s log is missing: %s" % (arm, path)
    text = path.read_text(errors="replace")
    row = dict((r.get("results") or {}).get(arm) or {})
    row.pop("failure", None)
    row.pop("measure_failures", None)
    row["measure_failures"] = []
    evaluate(arm, text, row, r)
    row["recorded_by"] = "record %s (%s)" % (arm, path.name)
    row["result"] = "ok"
    row["failure"] = None
    row["normal_exit"] = True
    if row.get("log_sha256") is None:
        row["log_sha256"] = sha(path)
    r["results"][arm] = row
    r["phase"] = arm + "-complete"
    r.setdefault("coordinator_edits", []).append(
        "record %s: post-exit checks re-applied to %s; no device action, no relaunch"
        % (arm, path.name))
    save(r)
    print("recorded %s ok from %s" % (arm, path), flush=True)
    return row


# ---------------------------------------------------------------------------
# restore / summary
# ---------------------------------------------------------------------------
def restore(full: bool = False) -> dict:
    """Return the slot: the marker and run.cfg, and keep the verified install.

    Coordinator policy (2026-11-15) for AMR's own app (AMRV00001, ux0:/data/amr;
    never ALICELG01): a plain `restore` puts back the run.cfg and the autoexit
    marker (removing or restoring it) with a read-back and *leaves the verified
    install in place* - eboot, shaders, scene, caches, trees and the pack-id
    marker.  It records that state as `install_retained` with the hashes it
    already read back, so the next `prepare` resumes against it instead of
    re-uploading the pack.  `restore --full` is today's full revert, for when
    the owner wants the old install back.

    Additive AMR assets are retained in full mode too; the owned markers this
    driver added are removed; rows restored earlier are skipped so restore may
    run once per slot.  A slot that hit the time guard has no after-exit image,
    so restore is allowed from a `<arm>-refused` phase without the coordinator
    flag.
    """
    s = S()
    guard()
    r = state()
    dev = s.device
    if not full:
        # The retained-install policy was granted for AMR's own app only; another
        # app on the card (ALICELG01) would get today's full revert instead.
        assert dev.get("app") == "AMRV00001" and dev["data_root"] == "ux0:/data/amr", \
            ("the retained-install restore covers AMR's own app only "
             "(AMRV00001, ux0:/data/amr); pass --full for %r"
             % (dev.get("app"),))
    if not (str(r.get("phase", "")).endswith("-refused") and r.get("time_refusals")):
        assert r.get("after_exit_observed"), "root must inspect after-exit image first"
    # run.cfg and the autoexit marker always go back; the render-audit marker is
    # the driver's own and is removed.  Everything else is the install.
    owned = {s.device["config"], s.device["marker"],
             s.device["data_root"] + "/render-audit"}
    pending = [row for row in reversed(r["changes"])
               if row.get("restored") is not True
               and row.get("restored") != "originally absent marker removed"
               and (full or not row.get("retained"))]
    assert pending, "nothing to restore; install an arm first"
    kept: dict = {}
    with signal_safe(), ftp_session() as sock:
        for i, row in enumerate(pending):
            dest = row["remote"]
            if not full and dest not in owned:
                # Leave the verified file where it is; its hash is the one the
                # upload read back, so no extra card read is needed here.
                row["retained"] = True
                kept[dest] = row.get("deployed_sha256")
                save(r)
                continue
            parent, filename = dest.rsplit("/", 1)
            present = filename in names(sock, parent + "/")
            check = out() / ("restore-%03d.bin" % i)
            if present:
                sock.execute("get", dest, str(check))
                assert sha(check) == row["deployed_sha256"], \
                    "unexpected file before restore " + dest
            if row["existed"]:
                backup = Path(row["backup"])
                assert sha(backup) == row["before_sha256"]
                sock.execute("put", dest, str(backup))
                sock.execute("get", dest, str(check))
                assert sha(check) == row["before_sha256"]
                row["restored"] = True
            elif dest in owned:
                if present:
                    remove_owned(sock, dest)
                row["restored"] = "originally absent marker removed"
            else:
                row["restored"] = "new additive AMR asset retained"
            row.pop("retained", None)
            save(r)
    if kept:
        r["install_retained"] = {
            "mode": "retained",
            "pack_id": r.get("pack_id"),
            "candidate": (r.get("installed") or {}).get("binary"),
            "eboot_sha256": (r.get("installed") or {}).get("eboot_sha256"),
            "files": kept,
            "count": len(kept),
            "note": ("the verified install stays on the device; only run.cfg and "
                     "the autoexit marker were returned. `restore --full` puts the "
                     "old install back."),
        }
    else:
        r.pop("install_retained", None)
    r["restore_mode"] = "full" if full else "install-retained"
    r["phase"] = "restored"
    r["after_exit_observed"] = False
    r["restored_rounds"] = r.get("restored_rounds", 0) + 1
    save(r)
    print("RESTORED", r["restored_rounds"], r["restore_mode"],
          "%d file(s) retained" % len(kept), flush=True)
    return r


def summary() -> None:
    """Host only: the arms side by side with the measurements each one made."""
    s = S()
    r = state()
    res = r.get("results", {})
    print("%-9s %-13s %-5s %7s %8s %8s %9s" %
          ("arm", "audit", "scale", "elapse", "startup", "draws", "bit_rows"))
    for arm in s.arms:
        row = res.get(arm.name)
        audit = "%s/%d/%d" % tuple(arm.audit) if arm.audit else "-"
        if not row:
            print("%-9s %-13s %-5s %7s" % (arm.name, audit, arm.get("scale", "-"), "-"))
            continue
        bm = row.get("bit_match") or {}
        print("%-9s %-13s %-5s %7.1f %8.1f %8d %9s" %
              (arm.name, audit, arm.get("scale", "-"),
               row.get("elapsed_seconds", 0.0),
               row.get("startup_to_first_tick_ms", 0.0),
               row.get("submitted_draws", 0),
               "%d" % bm.get("frames", 0) if bm.get("identical") or
               bm.get("against") is None else "FAILED"))
        if row.get("failure"):
            print("%s failure: %s" % (arm.name, row["failure"]))
        if row.get("measure_failures"):
            print("%s measure failures: %s" %
                  (arm.name, "; ".join(row["measure_failures"])))
        print("%s timing ms: frame %.2f/%.2f/%.2f tick %.2f/%.2f/%.2f "
              "skin %.2f/%.2f/%.2f gpu_wait %.2f/%.2f/%.2f" %
              (arm.name, row.get("frame_min", 0), row.get("frame_median", 0),
               row.get("frame_p99", 0), row.get("tick_min", 0),
               row.get("tick_median", 0), row.get("tick_p99", 0),
               row.get("skin_min", 0), row.get("skin_median", 0),
               row.get("skin_p99", 0), row.get("gpu_wait_min", 0),
               row.get("gpu_wait_median", 0), row.get("gpu_wait_p99", 0)))
        print("%s unknown lines %d, tolerated suffixes %d" %
              (arm.name, row.get("unknown_lines", 0), row.get("extras", 0)))
        if row.get("stills"):
            print("%s stills: %s" % (arm.name, " ".join(
                "%s@%s" % (st["still"], st.get("overlay") or ("F%s" % st["frame"]))
                for st in row["stills"])))
        if row.get("pad"):
            print("%s pad: %d samples, %s B from %s" % (
                arm.name, row["pad"]["samples"], row["pad"]["bytes"],
                Path(row["pad"]["local"]).name))
        if row.get("stopped_by_start") is not None:
            print("%s stopped by START: %s" % (arm.name, row["stopped_by_start"]))
    if r.get("time_refusals"):
        print("time refusals: %s" % "; ".join(
            "%s at %.1f s remaining" % (x["arm"], x["remaining_s"])
            for x in r["time_refusals"]))
    if r.get("restored_rounds"):
        print("restore rounds: %d" % r["restored_rounds"])


# ---------------------------------------------------------------------------
# plan / make-session
# ---------------------------------------------------------------------------
def plan(dry_run: bool = False) -> dict:
    """Host-only plan: check the pins and print every remote path in order.

    `--dry-run` also walks prepare against the injected session factory (the
    offline fake in tests) with byte transfers recorded, not made."""
    s = S()
    p = s.plan()
    s.verify()
    if dry_run:
        result = prepare(dry_run=True)
        p["dry_run_ops"] = result.pop("dry_run_ops", [])
        p["dry_run"] = result
    print(json.dumps({"session": p["session"], "files": p["files"],
                      "bytes": p["bytes"], "directories": p["directories"],
                      "dry_run": p.get("dry_run")}, indent=1))
    return p


def _git(repo: Path, *args) -> str:
    done = subprocess.run(["git", "-C", str(repo)] + [str(a) for a in args],
                          capture_output=True, text=True)
    if done.returncode:
        raise SystemExit("git %s failed: %s" % (" ".join(str(a) for a in args),
                                                done.stderr.strip()))
    return done.stdout.strip()


def _step(cmd, log_path: Path, env=None, cwd=None) -> Path:
    """Run one build or check command, log it, and fail loudly with the log."""
    log_path.parent.mkdir(parents=True, exist_ok=True)
    print("+ " + " ".join(str(c) for c in cmd), flush=True)
    with log_path.open("w") as f:
        done = subprocess.run([str(c) for c in cmd], stdout=f,
                              stderr=subprocess.STDOUT, env=env, cwd=cwd)
    if done.returncode:
        raise SystemExit("%s failed (%d): see %s" % (
            Path(str(cmd[0])).name, done.returncode, log_path))
    return log_path


def candidate_worktree(repo: Path, rev: str) -> Path:
    """A private detached worktree at `rev`; never the shared checkout."""
    stamp = time.strftime("%Y%m%dT%H%M%S")
    where = Path(tempfile.gettempdir()) / ("amr-cand-%s-%s" % (rev[:8], stamp))
    if where.exists():
        raise SystemExit("the worktree path already exists: %s" % where)
    _git(repo, "worktree", "add", "--detach", where, rev)
    return where


def host_env(base: Path) -> dict:
    """The environment the required-data host checks read their assets from.

    `AMR_BOUND_SCENE` and `AMR_OLD_SCENE` are the scene reader regression pair (the bound scene with its one binding, the
    earlier one without); they are not the scene this session stages, which the
    pack pins by hash instead.
    """
    assets = base / "amr-data"
    return dict(os.environ, PYTHONDONTWRITEBYTECODE="1",
                AMR_PACKAGE_DIR=str(assets / "packages"),
                AMR_TEXTURE_DIR=str(assets / "vita-textures"),
                AMR_ALICE_DIR=str(assets / "vita-skel"),
                AMR_LIGHTMAP_BASELINE=str(assets / "lightmap-baseline" / "Chapter1_L1.vsc"),
                AMR_BOUND_SCENE=str(assets / "vita-scene-an" / "Chapter1_L1.vsc"),
                AMR_OLD_SCENE=str(assets / "vita-scene-an-v2" / "Chapter1_L1.vsc"))


def build_candidate(worktree: Path, out_dir: Path, base: Path,
                    jobs: int = 8) -> Path:
    """Build the candidate in its own worktree and run the host checks.

    The host build then runs the unit tests, CTest, the 900-tick world, the
    two-run determinism check and the 900-row bit dump the measured arm is
    compared with in-slot.  The Vita build produces the eboot/velf/vpk the
    installs upload.  Every log lands in `<out>/build`, next to the archive.
    """
    logs = out_dir / "build"
    env = host_env(base)
    host = worktree / "build/session-host"
    _step(["cmake", "-S", worktree, "-B", host, "-DCMAKE_BUILD_TYPE=Release"],
          logs / "host-config.log", env)
    _step(["cmake", "--build", host, "-j", jobs], logs / "host-build.log", env)
    _step([host / "amr_unit_tests"], logs / "unit.log", env)
    _step(["ctest", "--test-dir", host, "--output-on-failure"],
          logs / "ctest.log", env)
    packages = base / "amr-data/packages"
    _step([host / "amr_world", packages, "--ticks", "900"],
          logs / "world-900.log", env)
    _step([host / "amr_run", packages, "Core", "Engine", "GameFramework", "IpDrv",
           "GFxUI", "Kynapse", "AliceGame", "Chapter1_L1_P",
           "Chapter1_L1_Doctor_Ins"], logs / "amr-run.log", env)
    # The 900-row dump of the paced default config: same route, every 30, dt
    # 1/30 and the build's default input window, which is what the device's
    # run.cfg leaves in place (att15's fixed.log is bit-identical to this).
    bits = dict(env, AMR_BITDUMP="1")
    _step([host / "amr_world", packages, "--ticks", "900", "--start", "checkpoint",
           "--route", "chapter1_progress", "--input", "forward:30-150",
           "--every", "30", "--dt", "1/30", "--release-packages"],
          logs / "bit-run.log", bits)
    vita = worktree / "build/session-vita"
    venv = dict(env, VITASDK=os.environ.get("VITASDK") or str(Path.home() / "vitasdk"))
    _step(["cmake", "-S", worktree, "-B", vita, "-DAMR_VITA=ON",
           "-DCMAKE_BUILD_TYPE=Release"], logs / "vita-config.log", venv)
    _step(["cmake", "--build", vita, "-j", jobs], logs / "vita-build.log", venv)
    return vita


LONDON_MESHES = ("alice.vsk", "alice_skirt.vsk", "alice_bow.vsk",
                 "alice_ribbon.vsk", "alice_hair.vsk")
LONDON_ANIMS = ("alice_idle.van", "alice_run.van", "alice_walk.van")


def _vsk_textures(path: Path) -> list:
    """The texture names a VSK1 mesh carries (header offset table only)."""
    data = Path(path).read_bytes()
    if data[:4] != b"VSK1":
        raise SystemExit("%s is not a VSK1 mesh" % path)
    u32 = lambda at: struct.unpack_from("<I", data, at)[0]
    count, table, pool = u32(32), u32(80), u32(84)
    names = []
    for i in range(count):
        at = pool + u32(table + 4 * i)
        names.append(data[at:data.find(b"\0", at)].decode("ascii", "replace"))
    return names


def _set_id(entries) -> str:
    """The content id the pack tool uses: sorted path, NUL, hash, newline."""
    h = hashlib.sha256()
    for e in sorted(entries, key=lambda x: x["path"]):
        h.update(e["path"].encode("ascii") + b"\0" +
                 bytes.fromhex(e["sha256"]) + b"\n")
    return h.hexdigest()


def _tree_role(rel: str) -> str:
    if rel.endswith(".vsk"):
        return "mesh.vsk"
    if rel.endswith(".van"):
        return "anim.van"
    if rel.endswith(".vtex"):
        return "texture.vtex"
    return "manifest"


def stage_tree(out_dir: Path, base: Path, name: str, revision: str,
               worktree: Path = None) -> dict:
    """Stage one declared set the pack tool has no role for.

    Four sets ride beside the pack, each with one manifest record per file and a
    set id, the shape the session verifies:

    * `london` — the five meshes, the three clips and only the textures the
      meshes name (docs/DEPLOYMENT.md "London costume data");
    * `npc` — the converter output whole (npc.manifest, meshes, clips, textures);
    * `shaders` — the application shaders the tracked `amr_stage_pack.py` does
      not stage (it knows the five base ones; the console runtime also loads the
      character, pre-grade, lean and post programs, and refuses to start without
      them).  They are the candidate's own `shaders/*.gxp`, so a candidate that
      changed a program uploads it;
    * `probes` — the baked `irradiance.probes` character light grid that sits
      beside the irradiance atlas (src/vita/npc_light.cpp reads it from the
      texture directory).

    Every file is read from the checkout or from the shared read-only game data
    and copied into `<out>/<name>/`; nothing is written outside the session.
    """
    if name == "london":
        src = base / "amr-data/vita-skel-london"
        prefix, destination = "data/amr/alice-london/", "ux0:/data/amr/alice-london"
        role = "alice.london"
    elif name == "npc":
        src = base / "amr-data/vita-npc"
        prefix, destination = "data/amr/vita-npc/", "ux0:/data/amr/vita-npc"
        role = "npc"
    elif name == "shaders":
        if worktree is None:
            raise SystemExit("the shaders set needs the candidate worktree")
        src = Path(worktree) / "shaders"
        prefix, destination = "app/shaders/", "ux0:/app/AMRV00001/shaders"
        role = "shader.app"
    elif name == "probes":
        src = base / "amr-data/vita-textures"
        prefix, destination = "data/amr/vita-textures/", "ux0:/data/amr/vita-textures"
        role = "scene.probes"
    else:
        raise SystemExit("unknown tree %r (london, npc, shaders, probes)" % name)
    if not src.is_dir():
        raise SystemExit("the %s source is missing: %s" % (name, src))
    root = out_dir / name
    dest = root / prefix
    dest.mkdir(parents=True, exist_ok=True)
    omitted = []
    if name == "london":
        (dest / "textures").mkdir(parents=True, exist_ok=True)
        for rel in LONDON_MESHES + LONDON_ANIMS:
            if not (src / rel).is_file():
                raise SystemExit("missing London file: %s" % (src / rel))
        named = set()
        for mesh in LONDON_MESHES:
            named.update(n for n in _vsk_textures(src / mesh) if n)
        files = list(LONDON_MESHES + LONDON_ANIMS)
        present = sorted(p.name for p in (src / "textures").glob("*.vtex"))
        textures = [t for t in present if t[:-5] in named]
        omitted = [t for t in present if t[:-5] not in named]
        missing = sorted(named - {t[:-5] for t in textures})
        if missing:
            raise SystemExit("a London mesh names a texture that is not staged: %s"
                             % missing)
        files += ["textures/" + t for t in textures]
    elif name == "npc":
        (dest / "textures").mkdir(parents=True, exist_ok=True)
        files = sorted(p.name for p in src.glob("*")
                       if p.is_file() and not p.name.startswith("."))
        files += ["textures/" + p.name
                  for p in sorted((src / "textures").glob("*.vtex"))]
    elif name == "shaders":
        # Only the programs the pack does not already carry: the tool's own five
        # stay pack entries (they are pinned there), and prepare uploads both.
        staged = set()
        manifest_path = out_dir / "pack/manifest.json"
        if manifest_path.exists():
            staged = {e["path"].rsplit("/", 1)[1]
                      for e in json.loads(manifest_path.read_text())["entries"]
                      if e["role"] == "shader.app"}
        files = [p.name for p in sorted(src.glob("*.gxp"))
                 if p.name not in staged]
        if not files:
            raise SystemExit("every staged shader is already a pack entry")
    else:  # probes
        files = ["irradiance.probes"]
        if not (src / files[0]).is_file():
            raise SystemExit("the probe grid is missing: %s" % (src / files[0]))
    for rel in files:
        (dest / rel).parent.mkdir(parents=True, exist_ok=True)
        (dest / rel).write_bytes((src / rel).read_bytes())
    entries = []
    for rel in files:
        local = dest / rel
        entries.append({"path": prefix + rel,
                        "remote": destination + "/" + rel,
                        "role": (role if name != "npc" else "npc." + _tree_role(rel)),
                        "size": local.stat().st_size,
                        "sha256": sessions.sha256(local)})
    manifest = {
        "generated": time.strftime("%Y-%m-%d"),
        "source": {"directory": str(src), "revision_source": "git",
                   "revision": revision, "worktree_dirty": False},
        "destination": destination,
        "note": ("staged outside tools/amr_stage_pack.py because that tool has no "
                 "%s role (docs/DEPLOYMENT.md)" % name),
        "files": len(entries), "bytes": sum(e["size"] for e in entries),
        "set_id": _set_id(entries), "entries": entries,
    }
    if name == "london":
        manifest["omitted"] = omitted
        manifest["textures"] = [e["path"].rsplit("/", 1)[1] for e in entries
                                if e["path"].endswith(".vtex")]
    (root / (name + "-manifest.json")).write_text(json.dumps(manifest, indent=1))
    print("staged %s: %d files, %d B, set %s" % (
        name, manifest["files"], manifest["bytes"], manifest["set_id"][:12]))
    return manifest


def _log_grab(path: Path, pattern: str, group: int = 1):
    if not path.exists():
        return None
    m = re.search(pattern, path.read_text(errors="replace"), re.M)
    return m.group(group) if m else None


def _acc1_revision(raw: bytes) -> str:
    """The core revision an ACC1 v3 header carries (its identity prefix)."""
    return sessions.acc1_identity(raw)[0]


def cook_caches(out_dir: Path, base: Path, host: Path, packages: Path) -> dict:
    """Cook the two caches whose identity carries the core revision.

    `collision/world.acc` (ACC1 v3) and the AMB1 body blobs (`<pack>.amb`) are
    both refused by the candidate when they were cooked for another revision,
    and the app then takes the slow path (the collision builder, the package
    file) instead of failing loudly.  att16 failed on exactly this: CK moved
    src/core, make-session did not re-cook, and every run logged `path build
    fallback`.  The candidate's own host tools cook here, so the drafts carry
    the revision the eboot was built with; they are unbound drafts and
    tools/amr_stage_pack.py stamps the staged content id, as att15 did by hand.
    """
    logs = out_dir / "build"
    cook = out_dir / "cook"
    cook.mkdir(parents=True, exist_ok=True)
    draft = cook / "draft.acc"
    bodies = cook / "body-cache"
    for tool in ("amr_world", "amr_body_cook"):
        if not (host / tool).exists():
            raise SystemExit("the candidate host build has no %s: %s (build it first)"
                             % (tool, host / tool))
    env = host_env(base)
    _step([host / "amr_world", packages, "--ticks", "0", "--start", "checkpoint",
           "--cook-collision", draft], logs / "collision-cook.log", env)
    raw = draft.read_bytes()
    revision = _acc1_revision(raw)
    version = struct.unpack_from("<I", raw, 4)[0] if raw[:4] == b"ACC1" else 0
    if version != 3 or not revision:
        raise SystemExit("the collision cook is not an ACC1 v3 draft: %s (v%d, "
                         "revision %r)" % (draft, version, revision))
    _step([host / "amr_body_cook", "--packages", packages, "--out", bodies],
          logs / "body-cook.log", env)
    cooked = sorted(p.name for p in bodies.glob("*.amb"))
    if not cooked:
        raise SystemExit("the body cook wrote nothing under %s" % bodies)
    for name in cooked:
        head = (bodies / name).read_bytes()[:136]
        if head[:4] != b"AMB1" or head[8:72].decode("ascii", "replace") != revision:
            raise SystemExit("the body draft %s was cooked for another core revision"
                             % name)
    summary = _log_grab(logs / "body-cook.log", r"(cooked [^\n]*)") or ""
    print("cooked caches: ACC1 v3 revision %s (%d B), %d AMB1 draft(s)"
          % (revision[:12], len(raw), len(cooked)), flush=True)
    return {"collision": draft, "bodies": bodies, "core_revision": revision,
            "collision_bytes": len(raw), "blobs": len(cooked),
            "body_summary": summary}


def check_staged_caches(out_dir: Path, host: Path, base: Path) -> dict:
    """Run the candidate's own game path against the staged pack.

    The staged tree is a device data root (`<pack>/data/amr` with `pack-id`,
    `collision/world.acc` and `packages/*.upk` + `*.amb`), so the host reads it
    exactly as the device does: the collision cache must log `path cooked` and
    the loader must log the AMB1 path line with every startup package using its
    blob and no fallback.  This is the offline half of att16's lesson; the arm
    assertions still re-check the same two lines on the device.
    """
    log = out_dir / "build/cache-check.log"
    packages = out_dir / "pack/data/amr/packages"
    _step([host / "amr_world", packages, "--ticks", "0"], log, host_env(base))
    text = log.read_text(errors="replace")
    cooked = re.search(r"; path cooked (\S+)", text)
    blob = re.search(r"body blob: (\d+)/(\d+) packages use AMB1 \(pack id ([0-9a-f]{8}), "
                     r"core revision ([0-9a-f]{8})\)(.*)", text)
    if not cooked:
        raise SystemExit("the candidate did not accept the staged collision cache "
                         "(%s); att16 failed exactly here" % log)
    if not blob:
        raise SystemExit("the staged pack has no AMB1 path line (%s)" % log)
    used, total = int(blob.group(1)), int(blob.group(2))
    if used != total or "no fallbacks" not in blob.group(5):
        raise SystemExit("not every startup package used its AMB1 blob: %s"
                         % blob.group(0))
    if total < 9:
        raise SystemExit("the staged check loaded %d packages, the startup set is 9"
                         % total)
    revision = _acc1_revision((out_dir / "pack/data/amr/collision/world.acc").read_bytes())
    out = {"collision": cooked.group(1), "body_blob": blob.group(0),
            "blob_used": used, "blob_packages": total,
            "core_revision": revision, "log": str(log)}
    print("staged caches accepted: path cooked, body blob %d/%d, revision %s"
          % (used, total, revision[:12]), flush=True)
    return out


def write_result(out_dir: Path, worktree: Path, rev: str, base: Path,
                 repo: Path) -> dict:
    """The archive record the session pins and the installs read.

    Every value is read from the build logs and the built files, never typed in:
    the candidate sha, the eboot/velf/vpk digests, the unit/CTest counts, the
    world's script error groups and steps per tick, and the two-run determinism
    line.  A missing log leaves the field null rather than a guess.
    """
    logs = out_dir / "build"
    vita = logs / "vita"
    eboot = vita / "eboot.bin"
    velf = vita / "amr_vita.velf"
    vpk = vita / "amr_vita.vpk"
    shaders = sorted((worktree / "shaders").glob("*.gxp")) if worktree else []
    subjects = _git(repo, "log", "-1", "--format=%s", rev).splitlines()
    parents = _git(repo, "log", "-1", "--format=%h %s", rev + "^").splitlines() \
        if _git(repo, "rev-parse", rev + "^") else []
    info = {
        "source": rev,
        "snapshot": str(worktree) if worktree else None,
        "worktree": ("git worktree add --detach %s %s" % (worktree, rev[:7])
                     if worktree else None),
        "subject": subjects[0] if subjects else None,
        "parent": parents[0] if parents else None,
        "eboot_sha256": sessions.sha256(eboot) if eboot.exists() else None,
        "eboot_bytes": eboot.stat().st_size if eboot.exists() else None,
        "self_sha256": sessions.sha256(velf) if velf.exists() else None,
        "self_bytes": velf.stat().st_size if velf.exists() else None,
        "vpk_sha256": sessions.sha256(vpk) if vpk.exists() else None,
        "vpk_bytes": vpk.stat().st_size if vpk.exists() else None,
        "vpk_shaders": len(shaders) if shaders else None,
        "host_build_type": "Release",
        "vita_build_type": "Release",
        "unit_case_count": _log_grab(logs / "unit.log",
                                     r"(\d+) cases, \d+ failed"),
        "unit_failures": _log_grab(logs / "unit.log",
                                   r"\d+ cases, (\d+) failed"),
        "ctest_passed": _log_grab(logs / "ctest.log",
                                  r"(\d+)% tests passed out of (\d+)", 2),
        "ctest_targets": re.findall(r"Test\s+#\d+: (\S+) \.+",
                                    (logs / "ctest.log").read_text(
                                        errors="replace")
                                    if (logs / "ctest.log").exists() else ""),
        "world_900_script_error_groups": _log_grab(
            logs / "world-900.log", r"script error groups (\d+)"),
        "world_900_steps_per_tick": _log_grab(
            logs / "world-900.log",
            r"\d+ ticks of [\d.]+ s: [\d.]+ ms total, [\d.]+ ms per tick, "
            r"(\d+) steps per tick"),
        "amr_run": _log_grab(logs / "amr-run.log", r"determinism: (.+)$"),
        "bit_frames": len([l for l in (logs / "bit-run.log").read_text(
            errors="replace").splitlines() if l.startswith("bits ")])
        if (logs / "bit-run.log").exists() else None,
    }
    (logs / "result.json").write_text(json.dumps(info, indent=1) + "\n")
    return info


def _copy_archive(archive_src: Path, out_dir: Path) -> None:
    """Copy the three archive records the installs read into <out>/build."""
    dest = out_dir / "build"
    (dest / "vita").mkdir(parents=True, exist_ok=True)
    for rel in ("result.json", "vita/eboot.bin", "vita/amr_vita.velf"):
        src = archive_src / rel
        if not src.exists():
            raise SystemExit("the candidate archive has no %s: %s" % (rel, src))
        if src.resolve() != (dest / rel).resolve():
            shutil.copyfile(src, dest / rel)


def _copy_vita_archive(vita: Path, out_dir: Path) -> None:
    """The Vita build directory -> the archive layout install() reads."""
    dest = out_dir / "build/vita"
    dest.mkdir(parents=True, exist_ok=True)
    for rel in ("eboot.bin", "amr_vita.velf", "amr_vita.vpk"):
        src = vita / rel
        if src.exists():
            shutil.copyfile(src, dest / rel)


def operator_sequence(session_rel: str, arms) -> list:
    """One slot with tools/console only, in the session's arm order."""
    run = "python3 tools/console/driver.py %s" % session_rel
    out = [run + " bind",
           run + " prepare"]
    for arm in arms:
        out += [run + " install " + arm, run + " run " + arm]
        if arm in ("fixed", "nomips"):
            out.append("root inspects %s-s1/s2/s3.png (the landed frame is in "
                       "receipt.json and on each overlay) and %s-after-exit.png"
                       % (arm, arm))
        else:
            out.append("root inspects %s-after-exit.png and %s"
                       % (arm, "attended-pad.txt"))
    out += ["# restore keeps the verified install for the next slot and returns "
            "run.cfg and autoexit; `restore --full` puts the old install back. "
            "The startup phase lines are in receipt.json startup_phases_ms",
            "set receipt.json after_exit_observed = true",
            run + " restore",
            run + " summary"]
    return out


def _as_int(value):
    try:
        return int(value)
    except (TypeError, ValueError):
        return value


def write_ready(out_dir: Path, session_path: Path, data: dict, checks: dict,
                bindings: dict, base: Path) -> dict:
    """READY.json: what is staged, what was checked, and the slot to run."""
    info = json.loads((out_dir / "build/result.json").read_text()) \
        if (out_dir / "build/result.json").exists() else {}
    checks = {
        "unit_case_count": _as_int(info.get("unit_case_count")),
        "unit_failures": _as_int(info.get("unit_failures")),
        "ctest_passed": _as_int(info.get("ctest_passed")),
        "ctest_targets": info.get("ctest_targets"),
        "world_900_script_error_groups": _as_int(
            info.get("world_900_script_error_groups")),
        "world_900_steps_per_tick": _as_int(
            info.get("world_900_steps_per_tick")),
        "amr_run": info.get("amr_run"),
        "bit_frames": info.get("bit_frames"),
        "host_bit_identity": info.get("host_bit_identity"),
        "cache_identity": info.get("cache_identity"),
        "console_tests": checks.get("console_tests"),
        "bind": checks.get("bind"),
    }
    cache = info.get("cache_identity") or {}
    identity = info.get("host_bit_identity") or {}
    # The 900-row dump is the arm's in-slot reference; a reference log is extra
    # evidence when one is given (a candidate that moved movement, like CO's
    # door-jamb slide, has no earlier row set to match and says so here).
    bit_ok = info.get("bit_frames") == 900
    if identity.get("against"):
        bit_ok = bit_ok and identity.get("identical", False)
    ready = bool(
        info.get("eboot_sha256") and info.get("unit_failures") == "0"
        and info.get("ctest_passed") == str(len(info.get("ctest_targets") or []))
        and info.get("world_900_script_error_groups") == "0"
        and str(info.get("amr_run") or "").startswith("two runs identical")
        and checks.get("console_tests", {}).get("failed") == 0
        and checks.get("bind")
        and bit_ok
        and cache.get("collision")
        and cache.get("blob_used") == cache.get("blob_packages") > 0)
    # About four minutes of prepare, two and a half per paced arm, the attended
    # session's own 900 s window and one restore.
    slot_seconds = 300 + sum(int(a.get("slot_reserve", 0))
                             for a in data.get("arms", [])) + 180
    arms = {name: {"kind": b["kind"], "ticks": b["ticks"],
                   "bitdump": b["bitdump"],
                   "config": name + "-run.cfg",
                   "config_sha256": b["config_sha256"],
                   "keys": b["keys"], "grade_mode": b["grade_mode"],
                   "render_scale": b["render_scale"],
                   "audit": b["audit"], "stills": b["stills"],
                   "expected_shader_sizes": b["expected_shader_sizes"]}
            for name, b in (bindings or {}).items()}
    rel_session = str(session_path.resolve().relative_to(base.resolve()))
    doc = {
        "ready": ready,
        "session": rel_session,
        "candidate": {k: info.get(k) for k in (
            "source", "snapshot", "worktree", "subject", "parent",
            "eboot_sha256", "eboot_bytes", "self_sha256", "self_bytes",
            "vpk_sha256", "vpk_bytes", "vpk_shaders")},
        "checks": checks,
        "pack": {k: v for k, v in (data.get("pack") or {}).items()
                 if k not in ("shaders", "mode_fragments", "shader_sizes")},
        "sets": {t["name"]: {"destination": t["destination"],
                             "files": t["files"], "bytes": t["bytes"],
                             "set_id": t["set_id"]}
                 for t in data.get("trees", [])},
        "arms": arms,
        "arm_order": [a["name"] for a in data.get("arms", [])],
        "stills": data.get("stills", []),
        "one_slot": {
            "sequence": operator_sequence(rel_session,
                                          [a["name"] for a in data.get("arms", [])]),
            "restore_policy": ("restore returns run.cfg and the autoexit marker with a "
                               "read-back and keeps the verified install (eboot, "
                               "shaders, scene, caches, trees, pack-id); it records "
                               "`install_retained` with the hashes, so the next "
                               "prepare resumes in seconds. `restore --full` is the "
                               "old full revert."),
            "time_guard_seconds": data.get("time_guard"),
            "time_guard": ("run() refuses to launch when fewer than %s s remain "
                           "before slot.json deadline_epoch, records the refusal "
                           "and goes straight to restore"
                           % data.get("time_guard")),
            "record_fallback": "python3 tools/console/driver.py %s record <arm>"
                               % rel_session,
            "slot_seconds": slot_seconds,
        },
        "unverified": [
            "the three stills, their landed frames and the after-exit images",
            "that the device accepts the two staged caches the host already "
            "accepted (arms assert `path cooked` and the `body blob n/n` line)",
            "the attended session and the owner's pad transcript",
            "device-side split waits and notification latencies (-1 means "
            "unavailable)",
        ],
    }
    if not identity.get("against"):
        doc["unverified"].append(
            "the 900 bit rows as a new reference: no earlier device log shares this "
            "candidate's movement, so the slot compares the device against "
            "build/bit-run.log (the arm's own host dump)")
    path = out_dir / "READY.json"
    path.write_text(json.dumps(doc, indent=1) + "\n")
    print("wrote", path, "ready=%s" % ready, flush=True)
    return doc



def make_session(args) -> Path:
    """Build a session file from a candidate and stage everything it pins.

    This is the work the AW tasks did by hand: a private worktree at the
    candidate sha, the host and Vita builds with their checks, the pack tool run
    against the candidate's shaders, the London and NPC trees, then the session
    JSON and READY.json with every pin derived from what was actually staged.
    Without --candidate the staged tree is taken as it stands (the offline tests
    use that path with a stub tool).
    """
    if args.template and json.loads(Path(args.template).read_text()).get("headless"):
        from headless import make_session as make_headless_session
        return make_headless_session(args)
    base = Path(args.base).resolve()
    out_dir = (base / args.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    repo = Path(args.repo).resolve() if args.repo else HERE.parents[1]
    template = Path(args.template) if args.template else None
    data = json.loads(template.read_text()) if template else {}
    if data.get("scene_qualification"):
        import scene_session
        return scene_session.make(args, data, sys.modules[__name__])
    rev = None
    worktree = None
    host = None
    cooks = None
    scene_path = None
    assets_root = Path(args.assets_root).resolve() if args.assets_root else base / "amr-data"
    if args.candidate:
        rev = _git(repo, "rev-parse", args.candidate)
        worktree = Path(args.worktree).resolve() if args.worktree else \
            candidate_worktree(repo, rev)
        print("candidate %s in %s" % (rev, worktree), flush=True)
        scene = args.scene or (data.get("scene") or {}).get("path")
        if scene:
            scene_path = Path(scene)
            if not scene_path.is_absolute():
                scene_path = base / scene_path
            if not scene_path.is_file():
                raise SystemExit("the scene to stage is missing: %s" % scene_path)
        if args.no_build:
            vita = Path(args.vita_build).resolve() if args.vita_build else \
                worktree / "build/session-vita"
        else:
            vita = build_candidate(worktree, out_dir, base, args.jobs)
        _copy_vita_archive(vita, out_dir)
        host = Path(args.host_build).resolve() if args.host_build else \
            worktree / "build/session-host"
        if not args.no_cook:
            # Both caches carry the core revision in their identity; a candidate
            # that moved src/core must re-cook them with its own tools.
            cooks = cook_caches(out_dir, base, host, assets_root / "packages")
    else:
        # No candidate: the caller already built the archive (the tests).
        if not args.archive:
            raise SystemExit("pass --candidate <sha> or --archive <built dir>")
        _copy_archive(Path(args.archive).resolve(), out_dir)
    if args.stage_pack and not (args.reuse_pack and
                                (out_dir / args.pack_root / "manifest.json").exists()):
        tool = Path(args.stage_tool) if args.stage_tool else \
            repo / "tools" / "amr_stage_pack.py"
        staged_tool = out_dir / "stage-pack.py"
        shutil.copyfile(tool, staged_tool)
        # The staging tool imports its sibling module; the session directory is
        # self-contained, so the module travels with it.
        for sibling in (tool.parent / "collision_cook_format.py",
                        tool.parent / "body_blob_format.py",
                        tool.parent / "amr_unpack.py"):
            if sibling.exists():
                shutil.copyfile(sibling, out_dir / sibling.name)
        cmd = ["python3", str(staged_tool)]
        if args.stage_args:
            cmd += args.stage_args.split()
        elif rev:
            if not scene_path:
                raise SystemExit("--candidate needs --scene (or a scene in the "
                                 "template) so the pack is not staged from a guess")
            collision = args.collision or (cooks or {}).get("collision") or \
                (data.get("collision") or {}).get("draft")
            cmd += ["stage", "--out", str(out_dir / args.pack_root),
                    "--assets-root", str(assets_root),
                    "--scene", str(scene_path),
                    "--textures-dir", str(base / "amr-data/vita-textures"),
                    "--shaders-dir", str(worktree / "shaders"),
                    "--revision", rev]
            if collision:
                collision_path = Path(collision)
                if not collision_path.is_absolute():
                    collision_path = base / collision_path
                if not collision_path.is_file():
                    raise SystemExit("the collision draft is missing: %s"
                                     % collision_path)
                cmd += ["--collision", str(collision_path)]
            bodies = args.bodies_dir or (cooks or {}).get("bodies")
            if bodies:
                bodies_path = Path(bodies)
                if not bodies_path.is_absolute():
                    bodies_path = base / bodies_path
                if not bodies_path.is_dir():
                    raise SystemExit("the AMB1 draft directory is missing: %s"
                                     % bodies_path)
                cmd += ["--bodies-dir", str(bodies_path)]
        print("+ " + " ".join(cmd), flush=True)
        subprocess.run(cmd, check=True)
    if args.stage_trees:
        for name in args.stage_trees.split(","):
            stage_tree(out_dir, base, name.strip(), rev or "unstated", worktree)
    if rev:
        info = write_result(out_dir, worktree, rev, base, repo)
        if cooks and (out_dir / "pack/data/amr/packages").is_dir():
            # att16's lesson, offline: the candidate must accept the staged
            # caches itself before a slot opens.
            info["cache_identity"] = check_staged_caches(out_dir, host, base)
            (out_dir / "build/result.json").write_text(
                json.dumps(info, indent=1) + "\n")
        if args.bit_ref:
            ref = Path(args.bit_ref)
            if not ref.is_absolute():
                ref = base / ref
            host = [l for l in (out_dir / "build/bit-run.log").read_text(
                errors="replace").splitlines() if l.startswith("bits ")]
            device = [l for l in ref.read_text(errors="replace").splitlines()
                      if l.startswith("bits ")]
            info["host_bit_identity"] = {
                "against": str(ref), "frames": len(host),
                "reference_frames": len(device), "identical": host == device}
            (out_dir / "build/result.json").write_text(
                json.dumps(info, indent=1) + "\n")
            print("host bit rows vs %s: %s (%d frames)" % (
                ref.name, "identical" if host == device else "DIFFER", len(host)),
                flush=True)
    pack_root = out_dir / args.pack_root
    if not (pack_root / "manifest.json").exists():
        if not args.stage_pack:
            raise SystemExit("no staged pack at %s (pass --stage-pack)" % pack_root)
    manifest = json.loads((pack_root / "manifest.json").read_text())
    info = json.loads((out_dir / "build/result.json").read_text())
    # Candidate digests, straight from the archive the installs upload.
    candidate = {"revision": info["source"], "archive": "build",
                 "eboot_sha256": sessions.sha256(out_dir / "build/vita/eboot.bin"),
                 "self_sha256": info["self_sha256"]}
    # Pack pins: the staged content id, the scene, the shaders, the cache.
    entries = [e for e in manifest["entries"] if e["role"] != "config.run"]
    by_role = {}
    for e in entries:
        by_role.setdefault(e["role"], []).append(e)
    scene = by_role["scene.vsc"][0]
    pid = by_role["config.pack_id"][0]
    coll = by_role["collision.cooked"][0]
    raw = (pack_root / coll["path"]).read_bytes()
    core = None
    if raw[:4] == b"ACC1":
        core, bound = sessions.acc1_identity(raw)
        if bound != manifest["pack_id"]:
            raise SystemExit("the staged collision cache is bound to %r, not the "
                             "staged pack id" % bound)
    shaders = {e["path"]: {"sha256": e["sha256"], "bytes": e["size"]}
               for e in entries if e["role"] == "shader.app"}
    atlas = by_role.get("scene.texture", [None])[0]
    probes = by_role.get("scene.probes", [None])[0]
    blobs = by_role.get("cache.body", [])
    bodies = None
    if blobs:
        # One AMB1 draft per staged package, bound to this pack id and cooked
        # for this core revision; a missing or stale one never reaches a slot.
        bodies = {"count": len(blobs),
                  "bytes": sum(e["size"] for e in blobs),
                  "core_revision": core or "",
                  "packages": sorted(e["path"].rsplit("/", 1)[1][:-4]
                                     for e in blobs)}
    trees = []
    for spec in args.tree or []:
        # --tree name=root[:manifest.json]; the manifest defaults to
        # manifest.json and may be any name the staging tool wrote.
        name, rest = spec.split("=", 1)
        root, _, manifest_name = rest.partition(":")
        manifest_name = manifest_name or "manifest.json"
        for where in (out_dir / root / manifest_name, Path(root) / manifest_name):
            if where.exists():
                tm = json.loads(where.read_text())
                break
        else:
            raise SystemExit("no %s under %s" % (manifest_name, root))
        trees.append({"name": name, "root": root, "manifest": manifest_name,
                      "destination": tm["destination"], "set_id": tm["set_id"],
                      "files": tm["files"], "bytes": tm["bytes"]})
    # The console layout does not change between AW slots; a template supplies
    # the arms, stills and expectations that are specific to the slot.
    data.setdefault("device", {
        "host": "192.168.1.23", "ftp_port": 1337, "launch_port": 1338,
        "app": "AMRV00001", "data_root": "ux0:/data/amr",
        "app_root": "ux0:/app/AMRV00001", "log": "ux0:/data/amr/amr.log",
        "config": "ux0:/data/amr/run.cfg", "marker": "ux0:/data/amr/autoexit"})
    data.setdefault("slot", {"file": "slot.json", "owner": "AMR"})
    data.setdefault("state", "receipt.json")
    data.setdefault("defaults", {"cfg": (
        "mode game\nautopilot paced\nstart checkpoint\nticks 900\nevery 30\n"
        "dt 1/30\nprofile 0\nroute chapter1_progress\nbitdump 1\n")})
    data.setdefault("stills", [])
    data.setdefault("bit", {"ref_arm": "normal", "rows": 900,
                            "host_ref": "build/bit-run.log"})
    data.setdefault("time_guard", 240)
    data.setdefault("expect", {"still_tolerance": 150})
    data.setdefault("arms", [])
    data.setdefault("prior_receipts", [])
    data.pop("scene", None)  # the pin below is the staged file, not the intent
    data.update({
        "session": args.session_name,
        "base": str(base),
        "out": args.out,
        "candidate": candidate,
        "pack": {"root": args.pack_root, "manifest": "manifest.json",
                 "revision": manifest["source"]["revision"],
                 "pack_id": manifest["pack_id"], "verified": len(entries),
                 "core_revision": core or "",
                 "scene": {"sha256": scene["sha256"], "bytes": scene["size"]},
                 "shaders": shaders, "shader_entries": len(shaders),
                 "pack_id_file": {"path": pid["path"], "sha256": pid["sha256"]},
                 "collision": {"path": coll["path"], "sha256": coll["sha256"],
                               "bytes": coll["size"],
                               "pack_id": manifest["pack_id"],
                               "core_revision": core or "",
                               "version": struct.unpack_from("<I", raw, 4)[0]
                               if raw[:4] == b"ACC1" else 0}},
        "trees": trees,
    })
    if bodies:
        data["pack"]["bodies"] = bodies
    if atlas:
        data["pack"]["atlas"] = {"path": atlas["path"], "sha256": atlas["sha256"],
                                 "bytes": atlas["size"]}
    if probes:
        data["pack"]["probes"] = {"path": probes["path"], "sha256": probes["sha256"],
                                  "bytes": probes["size"]}
    elif "probes" in (args.stage_trees or "").split(","):
        # The tracked pack tool has no scene.probes role, so the baked probe grid
        # rides in the declared probes tree; the pin names the tree it lives in.
        doc = json.loads((out_dir / "probes/probes-manifest.json").read_text())
        grid = next((e for e in doc["entries"]
                     if e["path"].endswith("/irradiance.probes")), None)
        if grid is None:
            raise SystemExit("the probes tree has no irradiance.probes entry")
        data["pack"]["probes"] = {"path": grid["path"], "sha256": grid["sha256"],
                                  "bytes": grid["size"], "tree": "probes"}
    # A template's per-arm shader sizes are a claim about the staged bytes: a
    # candidate that changed a pinned shader must not reach a slot silently. The
    # five base programs live in the pack and the rest in the shaders tree, so
    # both are searched.
    staged_shaders = {e["path"].rsplit("/", 1)[1]: e["size"] for e in entries
                      if e["role"] == "shader.app"}
    for tree in data["trees"]:
        if tree.get("root") and (out_dir / tree["root"] / tree["manifest"]).exists():
            for e in json.loads((out_dir / tree["root"] / tree["manifest"]).read_text())["entries"]:
                if e["path"].endswith(".gxp"):
                    staged_shaders[e["path"].rsplit("/", 1)[1]] = e["size"]
    for arm in data["arms"]:
        for path, want in ((arm.get("expect") or {}).get("expected_shader_sizes")
                           or {}).items():
            got = staged_shaders.get(path + ".gxp")
            if got is None:
                raise SystemExit("arm %s expects shader %s, nothing staged it"
                                 % (arm["name"], path))
            if got != want:
                raise SystemExit("arm %s expects %s at %d B, the staged shader is "
                                 "%d B" % (arm["name"], path, want, got))
    data["expected_files"] = data.get("expected_files") or (
        len(entries) + sum(t["files"] for t in trees))
    path = sessions.write_session(out_dir / (args.session_name + ".json"),
                                  sessions.normalise(data))
    print("wrote", path, flush=True)
    checks = {}
    # The offline tests run for a real candidate only; the tests themselves call
    # make-session, so the env guard keeps one run from starting another.
    run_tests = args.tests if args.tests is not None else bool(args.candidate)
    if run_tests and not os.environ.get("AMR_CONSOLE_TESTS"):
        # The offline driver tests, on the tree this make-session came from.
        tests = HERE.parents[1] / "tests" / "console"
        log = out_dir / "build/console-tests.log"
        test_env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1",
                        AMR_CONSOLE_TESTS="1")
        # The parser regression reads the five real att9..att14 logs; without
        # the data root it skips, and a skip is not a pass.
        if (base / "amr-data").is_dir():
            test_env["AMR_DATA"] = str(base / "amr-data")
        ok = True
        try:
            _step([sys.executable, "-m", "unittest", "discover", "-s", tests],
                  log, test_env)
        except SystemExit:
            ok = False
        text = log.read_text(errors="replace") if log.exists() else ""
        m = re.search(r"Ran (\d+) tests?", text)
        checks["console_tests"] = {"ran": int(m.group(1)) if m else None,
                                   "failed": 0 if ok else 1,
                                   "log": str(log), "ok": ok}
    if data["arms"]:
        global SESSION
        SESSION = sessions.Session.load(path)
        try:
            summary = bind(write=True)
            checks["bind"] = {"files": summary["files"], "shaders": summary["shaders"],
                              "trees": summary["trees"], "ok": True}
        except AssertionError as e:
            checks["bind"] = {"ok": False, "why": str(e)}
            print("BIND REFUSED:", e, flush=True)
    if args.ready:
        write_ready(out_dir, path, data, checks,
                    json.loads((out_dir / "bindings.json").read_text())
                    if (out_dir / "bindings.json").exists() else {}, base)
    return path


# ---------------------------------------------------------------------------
def main(argv=None) -> int:
    global SESSION
    argv = list(sys.argv[1:] if argv is None else argv)
    if not argv:
        raise SystemExit(__doc__)
    action = argv[0]
    if action == "make-session":
        import argparse
        p = argparse.ArgumentParser(prog="driver.py make-session")
        p.add_argument("--base", default="/Users/anezium/vita-j0/madness-spike")
        p.add_argument("--out", required=True)
        p.add_argument("--session-name", required=True)
        p.add_argument("--candidate",
                       help="a sha to build in a private worktree (make-session "
                            "does the build, the checks and the staging)")
        p.add_argument("--repo", help="the checkout to branch the worktree from")
        p.add_argument("--worktree", help="an existing build worktree to reuse")
        p.add_argument("--no-build", action="store_true",
                       help="reuse an existing Vita build instead of building")
        p.add_argument("--vita-build", help="the Vita build directory (--no-build)")
        p.add_argument("--host-build",
                       help="the candidate host build the cooks run (default "
                            "<worktree>/build/session-host)")
        p.add_argument("--no-cook", action="store_true",
                       help="stage a given --collision/--bodies-dir instead of "
                            "re-cooking the revision-bound caches")
        p.add_argument("--jobs", type=int, default=8)
        p.add_argument("--archive", help="a pre-built archive (without --candidate)")
        p.add_argument("--assets-root", help="default: <base>/amr-data")
        p.add_argument("--scene", help="the scene to stage (after --candidate)")
        p.add_argument("--collision",
                       help="an ACC1 v3 draft to re-bind instead of cooking one")
        p.add_argument("--bodies-dir",
                       help="AMB1 drafts to re-bind instead of cooking them")
        p.add_argument("--pack-root", default="pack")
        p.add_argument("--tree", action="append")
        p.add_argument("--stage-pack", action="store_true")
        p.add_argument("--reuse-pack", action="store_true",
                       help="keep an already staged (verified) pack in --out")
        p.add_argument("--stage-trees", help="e.g. london,npc: stage those trees")
        p.add_argument("--bit-ref",
                       help="a device log whose 900 bit rows the host dump must match")
        p.add_argument("--stage-tool")
        p.add_argument("--stage-args")
        p.add_argument("--template")
        p.add_argument("--no-tests", dest="tests", action="store_false",
                       help="skip the offline tools/console tests")
        p.set_defaults(tests=None)
        p.add_argument("--no-ready", dest="ready", action="store_false",
                       help="skip READY.json")
        p.set_defaults(ready=True)
        make_session(p.parse_args(argv[1:]))
        return 0
    # Both orders are accepted: `<action> <session.json>` reads like the per
    # session drivers this replaces, `<session.json> <action>` like a tool.
    ACTIONS = {"bind", "prepare", "install", "run", "record", "capture",
               "restore", "summary", "plan"}
    if argv[0] in ACTIONS:
        action = argv[0]
        session_path = argv[1]
        rest = argv[2:]
    else:
        session_path = argv[0]
        action = argv[1]
        rest = argv[2:]
    SESSION = sessions.Session.load(session_path)
    if action == "bind":
        bind()
    elif action == "prepare":
        prepare(dry_run="--dry-run" in rest)
    elif action == "install":
        install(rest[0])
    elif action == "run":
        run(rest[0])
    elif action == "record":
        record(rest[0], rest[1] if len(rest) > 1 else None)
    elif action == "capture":
        capture(rest[0])
    elif action == "restore":
        restore(full="--full" in rest)
    elif action == "summary":
        summary()
    elif action == "plan":
        plan(dry_run="--dry-run" in rest)
    else:
        raise SystemExit("unknown action %r" % action)
    return 0


if __name__ == "__main__":
    sys.exit(main())
