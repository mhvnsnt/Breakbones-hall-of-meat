#!/usr/bin/env python3
"""Compare Chapter 1 from raw console UPKs with independent ALC3 cooks on Linux.

Only steering settings come from the Gate-3g kit. The output contains private
data. Keep it outside the checkout. The report distinguishes per-frame equality
from matching event content when package sizes change the streaming schedule.
"""
import argparse
from collections import Counter
import hashlib
from itertools import zip_longest
import json
import os
from pathlib import Path
import re
import sys

from replay_chapter1 import PROFILES, run


CONTROLS = ("level", "start", "dt", "ticks", "every", "collision_source", "input",
            "vm_fastpath", "audio_thread", "stream_request", "route")


def stage(root, packages, config):
    """Isolate the original UPKs and configuration from sibling caches and sidecars."""
    target = root / "packages"
    target.mkdir(parents=True)
    (root / "Coalesced_INT.bin").symlink_to(config.resolve(strict=True))
    files = sorted(packages.glob("*.upk"))
    if not files:
        raise ValueError(f"No unpacked UPKs in {packages}")
    for path in files:
        (target / path.name).symlink_to(path.resolve(strict=True))
    return dict(upk_files=len(files), upk_bytes=sum(p.stat().st_size for p in files),
                config_bytes=config.stat().st_size, config_sha256=hashlib.sha256(config.read_bytes()).hexdigest())


def controls(kit, profile):
    arm, _, frames, _, _ = PROFILES[profile]
    cfg = dict(line.split(maxsplit=1) for line in (kit / f"{arm}.cfg").read_text(
        encoding="utf-8").splitlines() if line.strip())
    if cfg.get("ticks") != str(frames):
        raise ValueError(f"Unexpected replay length in {arm}.cfg")
    return [arg for key in CONTROLS if cfg.get(key, "none") != "none"
            for arg in ("--" + key.replace("_", "-"), cfg[key])]


def inspect(log, profile):
    """Validate a complete replay before comparing it with the other edition."""
    data = log.read_bytes()
    _, _, frames, _, activations = PROFILES[profile]

    def check(ok, message):
        if not ok:
            raise RuntimeError(f"{message} in {log}")

    def one(pattern):
        found = re.findall(pattern, data, re.M)
        check(len(found) == 1, f"Expected one match of {pattern!r}")
        return found[0]

    check(one(rb"^script error groups (\d+)$") == b"0", "Script errors")
    check(one(rb"^gameplay package reopens (\d+)$") == b"0", "Package reopens")
    check(b"COLLISION FALLBACK" not in data and b"per-level fallbacks 0" in data, "ALC fallback")
    failed, events = one(rb"^streaming .* loaded, (\d+) failed; .* requests, (\d+) events,")
    check(failed == b"0", "Streaming failures")
    rows, digest = one(rb"^pawn bit hash rows (\d+) digest ([0-9a-f]{16})$")
    check(int(rows) == frames, "Incomplete pawn digest")
    traces = {}
    for key, prefix in (("pawn", b"bits"), ("ui", b"ui-bits"), ("stream", b"stream")):
        traces[key] = re.findall(rb"^" + prefix + rb" f\d+ .*$", data, re.M)
        if key != "stream":
            ids = [int(line.split()[1][1:]) for line in traces[key]]
            check(ids == list(range(1, frames + 1)), f"Invalid {key} frame sequence")
    check(len(traces["stream"]) == int(events) > 0, "Incomplete stream trace")
    count, block = one(rb"^kismet trace \((\d+) lines,.*\n((?:  .*\n)*)kismet: ")
    traces["kismet"] = block.splitlines()
    check(len(traces["kismet"]) == int(count) > 0, "Incomplete Kismet trace")

    # The engine recalculates the corner hash after reading back each cook.
    # A level may be activated twice during a single replay.
    corners = re.findall(rb"^collision corner hash (\S+) stored=([a-f0-9]{16}) computed=([a-f0-9]{16})$", data, re.M)
    cooked = re.findall(rb"^collision level (\S+): cooked and verified triangles (\d+) ", data, re.M)
    sizes = re.findall(rb"^collision identity detail (\S+) .* package_bytes=(\d+) ", data, re.M)
    check(len(corners) == len(cooked) == len(sizes) == activations, "Missing ALC3 verification")
    levels = {}
    for (name, stored, computed), (level, triangles), (source, _) in zip(corners, cooked, sizes):
        check(name == level == source and stored == computed, "Inconsistent corner hash")
        record = dict(corners=stored.decode(), triangles=int(triangles))
        check(levels.setdefault(name.decode(), record) == record, "Inconsistent repeated activation")
    outputs = list((log.parent / "alc").glob("*.alc"))
    check(Counter(p.stem.rsplit("-", 1)[0] for p in outputs) == Counter(levels.keys()), "Unexpected ALC3 files")
    hashed = sum(int(n) for _, n in sizes)
    check(hashed > 0, "No package source reads")
    return dict(pawn_digest=digest.decode(), package_bytes_hashed=hashed, activations=activations,
                alc_bytes=sum(p.stat().st_size for p in outputs), levels=levels), traces


def replay(exe, root, profile, options):
    dest = root / profile
    (dest / "alc").mkdir(parents=True)
    cmd = [exe, root / "packages", "--coalesced", root / "Coalesced_INT.bin", "--no-audio",
           "--pawn-bit-hash", "--kismet-trace", "--cook-level-collision", dest / "alc",
           "--level-collision", "2", "--collision-cache-verify", *options]
    log = dest / "run.log"
    run(cmd, log, dump=True)
    return inspect(log, profile)


def check_packed_log(data, native, expected, asynchronous):
    """Make sure both cache consumers actually ran and preserved the raw trace."""
    for token in (b"script error groups 0\n", b"gameplay package reopens 0\n",
                  b"per-level fallbacks 0", b"native retention: " + os.fsencode(native) + b"\n"):
        if token not in data:
            raise RuntimeError(f"Missing packed replay marker {token!r}")
    if (b"COLLISION FALLBACK" in data or
            not re.search(rb"^streaming .* loaded, 0 failed\b", data, re.M) or
            not re.search(rb"^body blob: ([1-9]\d*)/\1 packages use AMB1 .*no fallbacks", data, re.M)):
        raise RuntimeError("Packed replay failed to use the generated sidecars")
    if (b"async loader core " in data) != asynchronous:
        raise RuntimeError("Unexpected collision loader mode")
    for key, prefix in (("pawn", b"bits"), ("ui", b"ui-bits"), ("stream", b"stream")):
        rows = re.findall(rb"^" + prefix + rb" f\d+ .*$", data, re.M)
        if rows != expected[key]:
            raise RuntimeError(f"Packed {key} trace differs from the original cook")


def verify_packed(build, kit, root, profile, options, traces):
    """Exercise a private host subset with AMB1, NRM1 and a rebuilt ALC3 catalog."""
    dest = root / profile / "packed"
    packages, native, levels = dest / "packages", dest / "native-retention", dest / "collision/levels"
    for folder in (packages, native, levels):
        folder.mkdir(parents=True)
    cfg = dest / "Coalesced_INT.bin"
    cfg.symlink_to(root / cfg.name)
    # Only the list of filenames comes from the kit. Use a fresh, local
    # identity for this host-only test. Do not copy the installed pack id.
    identity = hashlib.sha256(cfg.read_bytes())
    required = sorted((kit / "stage" / profile / "amr/packages").glob("*.upk"))
    if not required:
        raise ValueError(f"No package list in the staged kit for {profile}")
    for path in required:
        source = (root / "packages" / path.name).resolve(strict=True)
        (packages / path.name).symlink_to(source)
        identity.update(path.name.encode() + b"\0" + hashlib.sha256(source.read_bytes()).digest())
    for path in (root / profile / "alc").glob("*.alc"):
        (levels / path.name).symlink_to(path)
    pack = identity.hexdigest()
    (dest / "pack-id").write_text(pack + "\n", encoding="ascii")
    level = PROFILES[profile][1]
    run([build / "amr_body_cook", "--packages", packages, "--out", packages, "--pack-id", pack],
        dest / "body.log")
    run([build / "amr_native_retention_cook", root / "packages", cfg, dest / "pack-id", native, level],
        dest / "retention.log")
    catalog = Path(__file__).resolve().parents[1] / "async_level_catalog.py"
    run([sys.executable, "-B", catalog, "--caches", levels, "--packages", packages,
         "--coalesced", cfg, "--pack-id", pack, "--out", levels / "async.idx"], dest / "catalog.log")
    for mode in ("sync", "async"):
        cmd = [build / "amr_world", packages, "--coalesced", cfg, "--no-audio",
               "--level-collision-cache", levels, "--level-collision", "2", "--release-packages",
               "--pawn-bit-hash", "--kismet-trace", "--memory", "--root-profile", *options]
        if mode == "async":
            cmd.append("--async-load")
        log = dest / (mode + ".log")
        run(cmd, log, dump=True)
        check_packed_log(log.read_bytes(), native / (level + ".nrm"), traces, mode == "async")
    return dict(upk_bytes=sum(p.stat().st_size for p in packages.glob("*.upk")),
                amb_bytes=sum(p.stat().st_size for p in packages.glob("*.amb")),
                nrm_bytes=(native / (level + ".nrm")).stat().st_size, modes=["sync", "async"])


def compare_rows(ps3, xbox, *, events=False):
    mismatches = [i for i, (a, b) in enumerate(zip_longest(ps3, xbox), 1) if a != b]
    result = dict(ps3_rows=len(ps3), xbox_rows=len(xbox), mismatches=len(mismatches),
                  first_mismatch=mismatches[0] if mismatches else None)
    if events:
        # Keep ordering and multiplicity visible even when the frame alone changed.
        def strip_frame(lines):
            return [re.sub(rb"^(stream |  )f\d+ ", rb"\1", line) for line in lines]
        a, b = strip_frame(ps3), strip_frame(xbox)
        result["mismatches_without_frame"] = sum(x != y for x, y in zip_longest(a, b))
        result["ps3_only"] = sum((Counter(a) - Counter(b)).values())
        result["xbox_only"] = sum((Counter(b) - Counter(a)).values())
    return result


def compare(profile, ps3, xbox):
    a, left = ps3
    b, right = xbox
    traces = {key: compare_rows(rows, right[key], events=key in ("stream", "kismet"))
              for key, rows in left.items()}
    levels = a["levels"].keys() | b["levels"].keys()
    different = sorted(name for name in levels if a["levels"].get(name) != b["levels"].get(name))
    # A different loading schedule can shift or interleave Kismet callbacks.
    # Report every difference, including when both event multisets agree.
    failures = []
    if different:
        failures.append("collision")
    if a["pawn_digest"] != PROFILES[profile][3] or b["pawn_digest"] != PROFILES[profile][3]:
        failures.append("reference digest")
    for key in ("pawn", "ui"):
        if traces[key]["mismatches"]:
            failures.append(key)
    if traces["stream"]["mismatches_without_frame"]:
        failures.append("stream order or content")
    if traces["kismet"]["ps3_only"] or traces["kismet"]["xbox_only"]:
        failures.append("Kismet content")
    return dict(ps3=a, xbox=b, collision_differences=different, traces=traces, failures=failures,
                exact_traces=all(t["mismatches"] == 0 for t in traces.values()))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", required=True, type=Path, help="Host build containing amr_world")
    parser.add_argument("--kit", required=True, type=Path, help="Gate-3g directory with the three .cfg files")
    for edition in ("ps3", "xbox"):
        parser.add_argument(f"--{edition}-packages", required=True, type=Path, help="Unpacked .upk directory")
        parser.add_argument(f"--{edition}-coalesced", required=True, type=Path, help="Original Coalesced_INT.bin")
    parser.add_argument("--out", required=True, type=Path, help="New private output directory")
    parser.add_argument("--verify-packed", action="store_true",
                        help="Also test isolated AMB1/NRM1 and sync/async ALC3 using the kit's package lists")
    args = parser.parse_args()
    exe = (args.build / "amr_world").resolve(strict=True)
    if args.ps3_packages.samefile(args.xbox_packages) or args.ps3_coalesced.samefile(args.xbox_coalesced):
        parser.error("Provide independent package directories and configurations for the two editions")
    out = args.out.resolve()
    out.mkdir(mode=0o700, parents=True, exist_ok=False)
    report = dict(world_sha256=hashlib.sha256(exe.read_bytes()).hexdigest(), inputs={}, profiles={})
    report["inputs"]["ps3"] = stage(out / "ps3", args.ps3_packages, args.ps3_coalesced)
    report["inputs"]["xbox"] = stage(out / "xbox", args.xbox_packages, args.xbox_coalesced)
    for profile in PROFILES:
        options = controls(args.kit, profile)
        runs = []
        for edition in ("ps3", "xbox"):
            result, traces = replay(exe, out / edition, profile, options)
            if args.verify_packed:
                result["packed"] = verify_packed(exe.parent, args.kit, out / edition, profile, options, traces)
            runs.append((result, traces))
        result = compare(profile, *runs)
        result["controls_sha256"] = hashlib.sha256(b"\0".join(arg.encode() for arg in options)).hexdigest()
        report["profiles"][profile] = result
        print(profile, json.dumps({k: v for k, v in result.items() if k not in ("ps3", "xbox")}), flush=True)
    (out / "summary.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    return int(any(p["failures"] for p in report["profiles"].values()))


if __name__ == "__main__":
    raise SystemExit(main())
