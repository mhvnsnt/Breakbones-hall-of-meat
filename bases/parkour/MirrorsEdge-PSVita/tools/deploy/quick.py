#!/usr/bin/env python3
"""Offline trial builder and explicit, reversible console steps for the console owner."""
import argparse
import contextlib
import os
import re
import shlex
import subprocess
import sys
import time
from pathlib import Path

import install
import quick_console as qa
import release
import trial_cook
from quick_console import require
from release import Refused


@contextlib.contextmanager
def timed(name):
    start = time.monotonic()
    try:
        yield
    finally:
        print(f"{name} {time.monotonic()-start:.1f} s", flush=True)


def run(work, name, args, env):
    with timed(name), (work / f"{name}.log").open("wb") as log:
        proc = subprocess.run(args, cwd=work, stdout=log, stderr=subprocess.STDOUT, env=env)
    if proc.returncode:
        raise Refused(f"{name} failed, see {log.name}\n" +
                      Path(log.name).read_text(encoding="utf-8", errors="replace")[-1200:])


def build(work, rev, data, out, tests, options=()):
    sdk = Path(os.environ.get("VITASDK", Path.home() / "vitasdk")).resolve()
    env = dict(os.environ, VITASDK=str(sdk), PATH=f"{sdk}/bin:{os.environ['PATH']}",
               ME_SP01_DATA=str(data), ME_SP01_STAGE=str(data / "sp01_z0"),
               ME_SP00_DATA=str(data / "sp00"), ME_SP00_ALC=str(out / "sp00/collision"),
               ME_FLIGHT_STAGE=str(out / "sp01b"), ME_SP01_SCENE_ROOT=str(out),
               ME_SCENE_DIR=str(out / "sp00"), ME_FLIGHT_AUDIO_BANKS=str(out / "sp01b/audio"),
               ME_CAST_CHARACTERS=str(out / "sp01b/characters"))
    jobs = str(int(env.get("JOBS", "2")))
    require(int(jobs) > 0, "JOBS must be positive")
    common = ["cmake", "-S", "src", "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
              "-DME_TRIAL_REVISION=" + rev.decode(), *("-D" + option for option in options)]
    run(work, "host-config", common + ["-B", "host"], env)
    run(work, "vita-config", common + ["-B", "vita", "-DME_VITA=ON", "-DME_AUTO_PLAYER=ON",
        "-DAMR_VITA_HEAP_MIB=272", f"-DCMAKE_TOOLCHAIN_FILE={sdk}/share/vita.toolchain.cmake"], env)
    host, vita = work / "host", work / "vita"
    for b in (host, vita):
        require(trial_cook.revision(b, "ME_TRIAL_REVISION") == rev, "wrong installed revision in " + str(b))
    require(trial_cook.revision(host) == trial_cook.revision(vita), "host and Vita revisions differ")
    run(work, "host-build", ["ninja", "-C", "host", "-j", jobs, "amr_unit_tests", "amr_body_cook",
                             "me_cook_collision", "me_sp01_cook"], env)
    for i, test in enumerate(tests):
        require(test and not test.startswith("-"), "expected a test name")
        run(work, f"test-{i}", [host / "amr_unit_tests", "--no-skip", test], env)
    counts = trial_cook.check(host, out, data)
    run(work, "vita-build", ["ninja", "-C", "vita", "-j", jobs], env)
    files = {name: release.digest(vita / name) for name in ("me_vita.vpk", "eboot.bin")}
    return counts, trial_cook.revision(host).decode(), release.read_app({}, vita, files)


def prepare(work, args):
    started = time.monotonic()
    cfg = args.config.resolve()
    config = qa.read(cfg)
    repo = str(Path(config["repo"]).expanduser().resolve())
    data = args.data.resolve() if args.data else Path(config["work"]).expanduser().resolve() / "stage/legacy"
    with timed("verify base receipt and files"):
        out, files, _, receipt, base = install.load(config)
        require(not receipt.get("override") and receipt.get("commit"), "a real release receipt is required")
        require("plain/Core.amb" in files, "no receipt-bound AMB1, full ME release required")
        rev = trial_cook.installed_revision(out)
        require(any("-DME_AUTO_PLAYER=ON" in s["command"] for s in receipt["steps"]),
                "installed release requires ME_AUTO_PLAYER")
        source = subprocess.check_output(["git", "-C", repo, "show", receipt["commit"] + ":src/vita/me_main.cpp"])
        require(b"Flight window complete" in source, "installed base needs timed checkpoint support")
    with timed("export"):
        commit = release.export(repo, args.commit, work / "src")
    seconds = round(args.minutes * 60)
    require(1 <= seconds <= 3600, "duration must be 1..3600 seconds")
    # Prefer the exact route of this installation, including its watch signals.
    route = (out / "flight.route" if "flight.route" in files else work / "src/tools/routes/flight.route").read_bytes()
    checks = re.findall(rb"^check\s+(\S+)", route, re.M)
    require(args.checkpoint.encode() in checks[:-1], "unknown or final Flight checkpoint")
    route = f"window {args.checkpoint} {seconds}\n".encode() + route
    counts, current, app = build(work, rev, data, out.resolve(), args.test, args.option)
    plan = dict(config=str(cfg), config_sha256=release.digest(cfg), base=receipt, installed=rev.decode(),
                created=time.time_ns(),
                current=current, commit=commit, proof=counts, tests=args.test, options=args.option,
                checkpoint=args.checkpoint, frames=seconds * 30)
    with timed("app plan"):
        qa.package(work, plan, base, app, route)
    print(f"ready in {time.monotonic()-started:.1f} s, base {receipt['id']}, trial {commit[:12]}")
    for name, info in plan["changed"].items():
        print(f"app0:/{name}  {info['size']} bytes")
    print("Console owner only. Allow each launch to exit before collecting. Restore even after an error.")
    tool = Path(__file__).with_name("quick.sh")
    for side in ("base", "trial"):
        print(shlex.join(["bash", str(tool), "arm", str(work), side]))
        print('(. "$HOME/wave6/deviceenv3.sh" && "$PY" -c ' +
              shlex.quote("from ops import d; d.own(); assert d.title == 'MEDGE0001'; print(d.vita_launch(d.title))") + ")")
        print(shlex.join(["bash", str(tool), "collect", str(work), side]))
    print(shlex.join(["bash", str(tool), "restore", str(work)]))


def main():
    import fcntl
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    p = commands.add_parser("prepare", help="offline only, creates or reuses a dedicated work directory")
    p.add_argument("config", type=Path)
    p.add_argument("commit")
    p.add_argument("work", type=Path)
    p.add_argument("--data", type=Path, help="legacy data root if outside the base work directory")
    p.add_argument("--checkpoint", required=True)
    p.add_argument("--minutes", type=float, required=True)
    p.add_argument("--test", action="append", required=True)
    p.add_argument("--option", action="append", default=[], metavar="NAME=VALUE",
                   help="a CMake option for the host and the Vita build, such as AMR_LTO=ON")
    for name in ("arm", "collect", "restore"):
        p = commands.add_parser(name)
        p.add_argument("work", type=Path)
        if name != "restore":
            p.add_argument("side", choices=["base", "trial"])
        if name == "arm":
            p.add_argument("--flag", action="append", default=[],
                           help="a switch of the trial program, cores for cores.flag; repeat for more")
            p.add_argument("--no-base", action="store_true",
                           help="open the session with the trial, when the base has been played already")
    args = parser.parse_args()
    work = args.work.expanduser().resolve()
    lock = work / ".me-quick"
    if args.action == "prepare":
        work.mkdir(parents=True, exist_ok=True)
        if not any(work.iterdir()):
            lock.touch(exist_ok=False)
    require(lock.is_file(), "use an empty directory or an existing quick workspace")
    with lock.open("r") as f:
        fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
        if args.action == "prepare":
            require(not (work / "active.json").exists(), "restore the active trial first")
            (work / "plan.json").unlink(missing_ok=True)
            prepare(work, args)
            return
        plan = qa.read(work / "plan.json")
        require(plan["id"] == release.identity(plan), "edited plan")
        require(release.digest(plan["config"]) == plan["config_sha256"], "base configuration changed")
        config = qa.read(Path(plan["config"]))
        if config.get("guard"):
            subprocess.run(["bash", "-c", config["guard"]], check=True)
        if args.action == "collect":
            qa.wait_closed(lambda: install.Console(config), work, plan)
        with timed(args.action):
            console = install.Console(config)
            if args.action == "restore":
                qa.restore(console, work, plan)
            elif args.action == "collect":
                qa.collect(console, work, plan, args.side)
            else:
                qa.arm(console, work, plan, args.side, args.flag, args.no_base)


if __name__ == "__main__":
    try:
        main()
    except (Refused, OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
        sys.exit(f"trial refused: {exc}")
