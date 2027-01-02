"""Stage, measure and restore only the pre-existing AMR app and data roots."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import re
import shutil
import signal
import socket
import subprocess
import sys
import time

import manifest
from kit_config import arm_profile, read_config, session_plan

if not __debug__:
    raise RuntimeError("The AMR session driver requires Python assertion checks")

sys.path.insert(0, str(Path.home() / "vita-j0/bin"))


session = Path(__file__).resolve().parent
brief = session / "evidence"
staged_state = brief / "staged.json"
workspace = session.parents[2]
arms = {path.stem: arm_profile(path.stem) for path in session.glob("*.cfg")}

def complete(name, text, mode):
    if "loader TLS isolation FAIL" in text:
        return True
    if name.startswith("ee-cycles-"):
        return re.search(r"^loader lifecycle (?:PASS|FAIL) cycles 50 plus priming 1$", text, re.M)
    headless = mode != "game"
    result = "scenario result " if headless else "game result "
    return all(marker in text for marker in (result, "audio out:", "autoexit file present"))

host = "192.168.1.23"
title = "AMRV00001"
roots = {title: f"ux0:/app/{title}", "amr": "ux0:/data/amr"}
backup = brief / "backup"
manifest_path = backup / "manifest.json"
journal_path = brief / "changes.jsonl"
verify = brief / "transfer-readback"
log_path = "amr/amr.log"

def check_reservation(reservation, slot_lines):
    assert reservation.startswith("RESERVED ") and session.parent.name in reservation
    current = next((line.strip() for line in slot_lines
                    if line.strip().startswith(("RESERVED ", "RELEASED ", "No current reservation"))), "")
    assert reservation == current, "The latest slot entry must match our reservation on one physical line"

def preflight():
    reservation = (brief / "reservation.txt").read_text().strip()
    slot_lines = (workspace / "CONSOLE-SHARED-SLOT.md").read_text().splitlines()
    check_reservation(reservation, slot_lines)
    route = subprocess.check_output(["route", "-n", "get", host], text=True)
    assert re.search(r"interface: en0\s*$", route, re.MULTILINE), route
    power = subprocess.check_output(["pmset", "-g", "batt"], text=True)
    assert "AC Power" in power, power
    assert shutil.disk_usage(session).free >= 40 * 1024**3

def digest(path):
    result = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            result.update(chunk)
    return result.hexdigest()

def remote(key):
    root, *parts = Path(key).parts
    assert root in roots and parts and ".." not in parts, key
    return roots[root] + "/" + "/".join(parts)

def listed(ftp, parent):
    return {row.split(None, 8)[8] for row in ftp.execute("list", remote(parent) if "/" in parent else roots[parent]).splitlines()}

def record(key):
    remote(key)
    with journal_path.open("a") as out:
        out.write(json.dumps(key) + "\n")

def upload(ftp, key, src):
    expected = digest(src)
    record(key)
    ftp.execute("put", remote(key), str(src))
    ftp.execute("get", remote(key), str(verify))
    assert digest(verify) == expected, f"Transfer hash mismatch for {key}"
    print(f"verified {key} {expected}", flush=True)

def candidates(profile):
    source = session / "stage"
    folders = ["common", profile]
    files = {}
    for folder in folders:
        root = source / folder
        assert root.is_dir(), root
        for path in sorted(root.rglob("*")):
            if path.is_file():
                key = path.relative_to(root).as_posix()
                remote(key)
                files[key] = path
    return files

def check_stage(profile, baseline):
    status = json.loads((session / "STAGE-STATUS.json").read_text())
    assert len(status["core_revision"]) == 64, "Missing linked core revision"
    assert status.get(profile), f"{profile} is not ready to stage"
    files = candidates(profile)
    if profile != "london":
        scene = "W1Combat" if profile == "w1fight" else "Chapter1_W1_spawn"
        for name in (f"{scene}.vsc", f"{scene}.vsc.vsl", "vita-textures/irradiance.probes"):
            assert f"amr/{name}" in files, name
    if profile == "w1":
        assert "amr/bundles/bundles.idx" in files
    for key in files:
        parent = str(Path(key).parent)
        assert parent in roots or baseline.get(parent) == {"directory": True}, (
            f"Missing card directory {parent}. No directories may be created."
        )
    for key in ("amr/autoexit", log_path):
        assert baseline.get(key, {}).get("sha256"), f"Missing card file {key}"
    return files

def stage(ftp, baseline, profile, files):
    previous = json.loads(staged_state.read_text()) if staged_state.exists() else {}
    staged_state.unlink(missing_ok=True)
    touched = set()
    if journal_path.exists():
        touched = {json.loads(row) for row in journal_path.read_text().splitlines()}
    installed = {}
    for key, path in files.items():
        expected = digest(path)
        if previous.get("files", {}).get(key) != expected:
            if key in touched or baseline.get(key, {}).get("sha256") != expected:
                upload(ftp, key, path)
        installed[key] = expected
    staged_state.write_text(json.dumps({"profile": profile, "files": installed}) + "\n")

def fps_capture(output):
    return [
        "/opt/homebrew/bin/ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error", "-y",
        "-f", "avfoundation", "-framerate", "30", "-video_size", "960x544",
        "-pixel_format", "uyvy422", "-i", "0:none", "-r", "5", "-c:v",
        "libx264", "-preset", "ultrafast", "-crf", "23", str(output),
    ]

def command(verb):
    with socket.create_connection((host, 1338), timeout=5) as conn:
        conn.sendall(f"{verb} {title}\n".encode())
        conn.shutdown(socket.SHUT_WR)
        response = conn.recv(4096).decode(errors="replace").strip()
    print(f"{verb}: {response}", flush=True)
    return response

# Launch-to-exit-marker time on integ3 (QUAL-REPORT, 2026-12-02), fitted per
# kind of arm as startup seconds plus wall seconds per tick:
#   boot-workers 360 ticks 76.7 s; London 900 ticks with heap sampling 196 s;
#   W1 sampled 240 ticks 323 s and 18,630 ticks about 1,689 s (the soak);
#   W1 without sampling 3,000 paced ticks 232 s.
# Paced game mode never runs faster than 1/30 s per tick. The fight has no
# device measurement yet, so its arms use the slowest W1 rate as the bound.
ARM_RATES = {
    "boot": (65, 1 / 30),
    "london-sampled": (166, 1 / 30),
    "london": (65, 1 / 30),
    "w1-sampled": (305, 0.0743),
    "w1": (132, 1 / 30),
    "fight": (305, 0.0743),
}
DEADLINE_MARGIN = 2

def arm_deadline(name):
    config = read_config(session / f"{name}.cfg")
    ticks = int(config["ticks"])
    if ticks <= 0:
        raise ValueError(f"{name}: ticks must be positive")
    sampled = config.get("heap_high_water", "0") != "0"
    if name == "boot-workers":
        kind = "boot"
    elif name.startswith("w1-fight-"):
        kind = "fight"
    else:
        kind = ("london" if arms[name] == "london" else "w1") + ("-sampled" if sampled else "")
    startup, per_tick = ARM_RATES[kind]
    return math.ceil(DEADLINE_MARGIN * (startup + ticks * per_tick))

def run(name):
    from vita_ftp import Session

    config = session / f"{name}.cfg"
    assert config.is_file(), config
    deadline = arm_deadline(name)
    mode = read_config(config).get("mode")
    baseline = json.loads(manifest_path.read_text())
    assert baseline.get("amr/autoexit", {}).get("sha256"), "missing expected autoexit marker"
    assert baseline.get(log_path, {}).get("sha256"), "missing expected prior log"
    assert json.loads(staged_state.read_text())["profile"] == arms[name], "Stage the arm profile first"
    log = brief / f"{name}.log"
    video = brief / f"{name}.mp4"
    assert not log.exists() and not video.exists(), f"Arm already started: {name}"
    # A previous arm may have produced the exact same bytes, including on failure.
    # Journal and verify a distinct marker before launch so stale bytes cannot pass.
    marker = brief / f"{name}-prelaunch.txt"
    marker.write_text(f"AMR qualification pending {session.parent.name} {name}\n")
    with (brief / f"{name}-capture.log").open("w") as capture_log:
        capture = subprocess.Popen(fps_capture(video), stdout=capture_log, stderr=capture_log)
        try:
            time.sleep(2)
            assert capture.poll() is None, "AVFoundation capture failed"
            with Session(host, timeout=35, log=brief / "ftp.jsonl") as ftp:
                upload(ftp, "amr/run.cfg", config)
                upload(ftp, log_path, marker)
            response = command("launch").lower()
            assert response == "launched.", f"unexpected launch response {response!r}"
            started = time.monotonic()
            # Leave file I/O to AMR during startup and the timed arm.
            quiet = 75
            print(f"{name}: deadline {deadline} s after launch", flush=True)
            if name == "boot-workers":
                quiet = 35
            elif name == "w1-soak":
                quiet = 775
            elif name in ("c1-natural", "c2-natural", "c2-touch", "w1-memory"):
                quiet = 190
            elif name.startswith("london-"):
                quiet = 120
            elif name.startswith("w1-fight-"):
                # 3,950 ticks: paced for 132 s in game mode, unpaced with
                # per-frame bit and Kismet logging in the headless arm.
                quiet = 200
            elif name.startswith("ee-cycles-"):
                quiet = 150
            elif name.startswith("ee-"):
                quiet = 45
            time.sleep(min(quiet, deadline / 2))
            failures = 0
            pending = marker.read_bytes()
            while time.monotonic() - started < deadline:
                try:
                    with Session(host, timeout=15, log=brief / "ftp.jsonl") as ftp:
                        ftp.execute("get", remote(log_path), str(verify))
                    failures = 0
                except (OSError, EOFError) as error:
                    failures += 1
                    print(f"{name}: FTP read attempt failed: {error}", flush=True)
                    if failures >= 3:
                        raise
                    time.sleep(15)
                    continue
                raw = verify.read_bytes()
                if raw != pending:
                    log.write_bytes(raw)
                    text = raw.decode(errors="replace")
                    if complete(name, text, mode):
                        time.sleep(3)
                        with Session(host, timeout=15, log=brief / "ftp.jsonl") as ftp:
                            ftp.execute("get", remote(log_path), str(verify))
                        assert digest(verify) == digest(log), "Final device log still changing"
                        print(f"{name}: result and exit markers received ({time.monotonic()-started:.1f} s)", flush=True)
                        return
                time.sleep(15)
            raise RuntimeError(f"No {name} exit markers within {deadline} seconds")
        finally:
            if capture.poll() is None:
                capture.send_signal(signal.SIGINT)
                try:
                    capture.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    capture.kill()
                    capture.wait(timeout=5)

def restore(ftp, baseline):
    staged_state.unlink(missing_ok=True)
    if not journal_path.exists():
        return
    keys = list(dict.fromkeys(json.loads(row) for row in journal_path.read_text().splitlines()))
    for key in reversed(keys):
        path = backup / key
        dest = remote(key)
        old = baseline.get(key)
        if old is not None:
            assert digest(path) == old["sha256"], f"Backup hash mismatch for {key}"
            exists = Path(key).name in listed(ftp, str(Path(key).parent))
            if exists:
                ftp.execute("get", dest, str(verify))
            if not exists or digest(verify) != old["sha256"]:
                ftp.execute("put", dest, str(path))
                ftp.execute("get", dest, str(verify))
            assert digest(verify) == old["sha256"], f"Restore hash mismatch for {key}"
            print(f"restored {key} {old['sha256']}", flush=True)
        else:
            parent = str(Path(key).parent)
            if Path(key).name in listed(ftp, parent):
                ftp.execute("get", dest, str(verify))
                print(f"fetched {key} {digest(verify)}", flush=True)
                time.sleep(max(0, ftp.last + ftp.interval - time.monotonic()))
                try:
                    ftp.ftp.delete(dest)
                    ftp.record("operation", op="delete", remote=dest, ok=True)
                finally:
                    ftp.last = time.monotonic()
                assert Path(key).name not in listed(ftp, parent), f"Delete failed for {key}"
                print(f"deleted {key}", flush=True)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("plan", "stage", "run", "quit", "restore"))
    parser.add_argument("target", nargs="?")
    args = parser.parse_args()
    if args.action == "plan":
        try:
            for action, target in session_plan(arms):
                if action == "run":
                    arm_deadline(target)  # Reject a malformed arm before staging.
                print(action, target)
        except (ValueError, KeyError) as error:
            parser.error(str(error))
        return
    if args.action == "stage" and args.target not in set(arms.values()):
        parser.error("stage needs a profile: london, w1 or w1fight")
    if args.action == "run" and args.target not in arms:
        parser.error("run needs a named arm")
    if args.action in ("stage", "run"):
        manifest.verify()
        baseline = json.loads(manifest_path.read_text())
        profile = arms[args.target] if args.action == "run" else args.target
        files = check_stage(profile, baseline)
    from vita_ftp import Session, signal_safe

    preflight()
    with signal_safe():
        if args.action == "quit":
            command("quit")
        elif args.action == "run":
            run(args.target)
        else:
            baseline = json.loads(manifest_path.read_text())
            with Session(host, timeout=35, log=brief / "ftp.jsonl") as ftp:
                if args.action == "stage":
                    stage(ftp, baseline, profile, files)
                else:
                    restore(ftp, baseline)

if __name__ == "__main__":
    main()
