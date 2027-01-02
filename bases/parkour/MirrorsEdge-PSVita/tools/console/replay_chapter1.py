#!/usr/bin/env python3
"""Replay Chapter 1 from a private Gate-3g kit on a POSIX host. No device I/O."""
import argparse
import csv
import hashlib
import json
import math
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys


# Arm name, persistent map, pawn rows, digest and collision identity count.
PROFILES = {
    "w1fight": ("w1-fight-bits", "Chapter1_W1_P", 3950, "1325c0ef1c661beb", 14),
    "london": ("london-alc3-bits", "Chapter1_L1_P", 900, "34cf2385d773d61a", 17),
    "w2": ("w2-hub-smoke", "Chapter1_W2_P", 120, "0aa81c0ed72a4792", 12),
}
# Gate-3g has a stream.txt reference for W2 only. For the other two maps
# pin all "stream f" lines, including LF, from the e35c60c Linux control.
STREAM_SHA256 = {
    "w1fight": "5f486ea1082596a35e9ac325c6dee02f0d12dc154f9ab5fa380d2aaacf0cc4e0",
    "london": "9ee2d43c8e85456f6089982313eec3e2444c9d6f6d01d78f117dd130141dd62a",
}
SEED = b"AMR-ALC-SOURCE-SEED-1\n"
RECEIPT = b"AMR-ALC-SOURCE-RECEIPT-1\n"


def run(cmd, log, *, dump=False):
    env = {k: v for k, v in os.environ.items() if not k.startswith("AMR_")}
    if dump:
        env["AMR_BITDUMP"] = "1"
    with log.open("xb") as stream:
        result = subprocess.run(cmd, cwd=log.parent, stdout=stream, stderr=subprocess.STDOUT, env=env)
    if result.returncode:
        raise RuntimeError(f"{cmd[0]} exited {result.returncode}, see {log}")


def stage(args, profile):
    """Build fresh sidecars from the current revision. Never inherit a receipt."""
    src = args.kit / "stage" / profile / "amr"
    root = args.out / profile
    packages = root / "packages"
    levels = root / "collision" / "levels"
    packages.mkdir(parents=True)
    levels.mkdir(parents=True)
    for name in ("Coalesced_INT.bin", "pack-id"):
        (root / name).symlink_to((src / name).resolve(strict=True))
    inputs = [(packages, "*.upk")]
    if profile != "w2":
        inputs += [(levels, "*.alc"), (levels, "async.idx")]
    for directory, pattern in inputs:
        for path in (src / directory.relative_to(root)).glob(pattern):
            (directory / path.name).symlink_to(path.resolve(strict=True))

    if profile == "w1fight":
        assets = root / "combat"
        assets.mkdir()
        # The host reader expects the original cooker filename.
        for path in (src / "vita-npc").glob("*.vsk"):
            (assets / path.name).symlink_to(path.resolve(strict=True))
        (assets / "npc.manifest").symlink_to((src / "vita-npc/combat.manifest").resolve(strict=True))

    pack = (root / "pack-id").read_text(encoding="ascii").strip()
    if profile == "w2":
        # Gate-3g predates the unsigned index fix. Its HUB_01 cache lacks
        # valid faces. Bake in the new output tree, never through a symlink.
        run(command(args, profile, root, root / "cook.csv", cook=True), root / "cook.log")
        catalog = Path(__file__).resolve().parents[1] / "async_level_catalog.py"
        run([sys.executable, "-B", catalog, "--caches", levels, "--packages", packages,
             "--coalesced", root / "Coalesced_INT.bin", "--pack-id", pack,
             "--out", levels / "async.idx"], root / "catalog.log")
    run([args.build / "amr_body_cook", "--packages", packages, "--out", packages,
         "--pack-id", pack], root / "body.log")
    native = root / "native-retention"
    native.mkdir()
    run([args.build / "amr_native_retention_cook", args.packages, root / "Coalesced_INT.bin",
         root / "pack-id", native, PROFILES[profile][1]], root / "retention.log")
    return root


def command(args, profile, root, ticks, *, cook=False):
    arm = PROFILES[profile][0]
    cfg = dict(line.split(maxsplit=1) for line in
               (args.kit / f"{arm}.cfg").read_text(encoding="utf-8").splitlines() if line.strip())
    cmd = [args.build / "amr_world", root / "packages", "--coalesced", root / "Coalesced_INT.bin",
           "--cook-level-collision" if cook else "--level-collision-cache", root / "collision/levels",
           "--memory", "--no-audio" if cook else "--release-packages",
           "--pawn-bit-hash", "--kismet-trace", "--root-profile", "--tick-csv", ticks]
    # --level-collision-cache sets level_collision to 1, so apply the profile afterwards.
    for key in ("level", "start", "dt", "ticks", "every", "level_collision", "collision_source",
                "input", "vm_fastpath", "audio_thread", "stream_request", "route"):
        if cfg.get(key, "none") != "none":
            cmd += ["--" + key.replace("_", "-"), cfg[key]]
    if cook or cfg.get("collision_verify") == "1":
        cmd.append("--collision-cache-verify")
    if not cook and cfg.get("async_load") in ("1", "2"):
        cmd.append("--async-load" if cfg["async_load"] == "1" else "--async-load2")
    if not cook and args.collision_hash_pipeline:
        cmd.append("--collision-hash-pipeline")
    if profile == "w1fight":
        cmd += ["--combat-visual", root / "combat"]
    return cmd


def replay(args, profile, root, mode):
    arm, level, rows, digest, count = PROFILES[profile]
    receipt = root / "collision/levels/identity.receipt"
    if mode == "cold":
        receipt.write_bytes(SEED)
    if mode == "warm":
        old = receipt.read_bytes()
        if not old.startswith(RECEIPT):
            raise RuntimeError(f"No cold receipt in {root}")
    log, ticks = root / f"{mode}.log", root / f"{mode}.csv"
    run(command(args, profile, root, ticks), log, dump=True)
    data = log.read_bytes()

    def check(condition, message):
        if not condition:
            raise RuntimeError(f"{message} in {log}")

    expected = args.kit / "expected"
    bits = re.findall(rb"^bits f.*\n", data, re.M)
    check(len(bits) == rows and b"".join(bits) == (expected / f"{arm}.bits").read_bytes(),
          "Pawn trace differs")
    match = re.findall(rb"^pawn bit hash rows (\d+) digest ([0-9a-f]{16})$", data, re.M)
    check(match == [(str(rows).encode(), digest.encode())], "Pawn digest differs")
    check(b"script error groups 0\n" in data and b"gameplay package reopens 0\n" in data,
          "Script error or package reopen")
    check(b"COLLISION FALLBACK" not in data and b"per-level fallbacks 0" in data, "ALC fallback")
    check(re.search(rb"^streaming .* loaded, 0 failed\b", data, re.M), "Streaming failed")
    check(re.search(rb"^body blob: (\d+)/\1 packages use AMB1 .*no fallbacks", data, re.M),
          "AMB1 unavailable")
    check(b"native retention: " + os.fsencode(root / f"native-retention/{level}.nrm") + b"\n" in data,
          "NRM1 unavailable")
    events = b"".join(re.findall(rb"^stream f\d+ .*\n", data, re.M))
    if profile == "w2":
        check(events == (expected / arm / "stream.txt").read_bytes(), "Stream sequence differs")
        check(b"stream f2 Chapter1_W2_HUB_01 loaded 1 visible 1" in events, "Missing Hub at f2")
    else:
        check(hashlib.sha256(events).hexdigest() == STREAM_SHA256[profile], "Stream sequence differs")
    hits = re.findall(rb"^collision identity detail .* package_bytes=(\d+) .* receipt_hits=(\d+)", data, re.M)
    check(len(hits) == count, "Unexpected number of ALC identities")
    hashed = sum(int(n) for n, _ in hits)
    if mode == "warm":
        check(hashed == 0 and receipt.read_bytes() == old and any(int(h) for _, h in hits),
              "Receipt not reused intact")
    else:
        check(hashed > 0, "Expected real source verification")
    with ticks.open(encoding="utf-8", newline="") as f:
        times = []
        for frame, row in enumerate(csv.DictReader(f), 1):
            check(int(row["frame"]) == frame, "Unexpected tick order")
            times.append(float(row["tick_ms"]))
    check(len(times) == rows and all(math.isfinite(x) and x >= 0 for x in times), "Invalid timings")
    startup = re.search(rb"^phase collision +([\d.]+) ms", data, re.M)
    check(startup, "Missing collision startup timing")
    result = dict(profile=profile, mode=mode, rows=rows, digest=digest, package_bytes_hashed=hashed,
                  collision_startup_ms=float(startup[1]), tick_median_ms=statistics.median(times),
                  tick_p95_ms=sorted(times)[math.ceil(.95 * rows) - 1], tick_max_ms=max(times))
    if profile == "w1fight":
        unloads = re.findall(rb"^stream f(\d+) (\S+) loaded 0 visible 0 ", events, re.M)
        check(unloads == [(b"1080", b"Chapter1_W1_Cin_121b"), (b"1936", b"Chapter1_W1_VoT_04")],
              "Unexpected W1 unloads")
        result["unload_tick_ms"] = {frame.decode(): times[int(frame) - 1] for frame, _ in unloads}
    for metric in ("wall_us", "pipeline_bytes", "pipeline_overlap_us"):
        samples = re.findall(rb"^collision identity detail .* " + metric.encode() + rb"=(\d+)", data, re.M)
        if samples:
            check(len(samples) == count, f"Missing {metric} samples")
            result[f"identity_{metric}"] = sum(map(int, samples))
    if args.collision_hash_pipeline and mode != "warm":
        check(result.get("identity_pipeline_bytes", 0) > 0, "Hash pipeline not exercised")
    print(json.dumps(result), flush=True)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kit", required=True, type=Path, help="Gate-3g directory with stage and expected")
    parser.add_argument("--packages", required=True, type=Path, help="Full decompressed UPK set for NRM1")
    parser.add_argument("--build", required=True, type=Path, help="CMake host build directory")
    parser.add_argument("--out", required=True, type=Path, help="New directory for all generated files")
    parser.add_argument("--profiles", choices=PROFILES, nargs="+", default=list(PROFILES))
    parser.add_argument("--receipts", action="store_true", help="Also test cold and warm on W1 and London")
    parser.add_argument("--collision-hash-pipeline", action="store_true",
                        help="Use the optional read/hash worker and verify that it handled UPK bytes")
    args = parser.parse_args()
    args.kit = args.kit.resolve(strict=True)
    args.packages = args.packages.resolve(strict=True)
    args.build = args.build.resolve(strict=True)
    args.out = args.out.resolve()
    args.out.mkdir(parents=True, exist_ok=False)
    results = []
    for profile in args.profiles:
        root = stage(args, profile)
        if profile != "w2":
            results.append(replay(args, profile, root, "baseline"))
        if profile == "w2" or args.receipts:
            for mode in ("cold", "warm"):
                results.append(replay(args, profile, root, mode))
    (args.out / "summary.json").write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
