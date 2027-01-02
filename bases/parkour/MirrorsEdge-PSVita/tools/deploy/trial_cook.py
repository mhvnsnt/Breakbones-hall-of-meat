#!/usr/bin/env python3
"""Recook the staged ME AMB1 and ALC files into a temporary directory, then compare every byte."""
import argparse
import hashlib
import os
import re
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from collections import Counter
from pathlib import Path

from release import Refused

HEX = rb"[0-9a-f]{64}"
BODY_HEADERS = (b"AMB1\x02\0\0\0", b"AMB1\x03\0\0\0")


def revision(build, name="AMR_COLLISION_REVISION"):
    header = (build / "generated/collision_revision.h").read_bytes()
    line = re.search(rb'^#define ' + name.encode() + rb' "(' + HEX + rb')"$', header, re.M)
    if not line:
        raise Refused("missing " + name + " in " + str(build))
    return line[1]


def installed_revision(out):
    with (out / "plain/Core.amb").open("rb") as f:
        head = f.read(72)
    if not head.startswith(BODY_HEADERS) or not re.fullmatch(HEX, head[8:]):
        raise Refused("invalid installed AMB1 revision")
    return head[8:]


def inventory(root):
    result = {}
    for p in root.rglob("*"):
        if not p.is_file():
            continue
        if p.suffix.lower() in (".acc", ".nrm"):
            raise Refused(f"{p}: ACC/NRM requires a full cook")
        kind = {".amb": "AMB1", ".alc": "ALC"}.get(p.suffix.lower())
        if p.name == "alc3.sources":
            kind = "indices"
        if kind:
            result[p.relative_to(root)] = kind
    return result


def payload(path, kind, rev):
    data = path.read_bytes()
    if kind == "ALC":
        if not data.startswith(b"ALC3"):
            raise Refused(f"{path}: unsupported collision image")
        return data
    if kind == "AMB1":
        if len(data) < 236 or not data.startswith(BODY_HEADERS) or data[8:72] != rev:
            raise Refused(f"{path}: wrong AMB1 revision or format")
        size, length = struct.unpack_from("<II", data, 152)
        if length != len(data) or not 236 <= size <= length or zlib.crc32(
                data[:172] + bytes(4) + data[176:size]) != struct.unpack_from("<I", data, 172)[0]:
            raise Refused(f"{path}: AMB1 header integrity")
        # Keep pack id, source identity, every descriptor, block CRC and stored byte.
        return data[:8] + data[72:172] + data[176:]
    if data.startswith(b"@"):
        if not data.startswith(b"@" + rev + b"\n"):
            raise Refused(f"{path}: wrong sample revision")
        data = data[66:]
    if not data or len(data) % 193 or len(data) > 1024 * 193:
        raise Refused(f"{path}: bad sample count")
    rows = []
    for i in range(0, len(data), 193):
        row = data[i:i+128]
        sig = hashlib.sha256(b"ME-ALC-SAMPLES-1:" + rev + row).hexdigest().encode()
        if not re.fullmatch(HEX + HEX, row) or data[i+128:i+193] != sig + b"\n":
            raise Refused(f"{path}: wrong sample signature")
        rows.append(row)
    return rows


def compare(out, fresh, installed, current):
    before, after = inventory(out), inventory(fresh)
    if before != after:
        raise Refused("cook file set changed: " + ", ".join(map(str, sorted(before.keys() ^ after.keys()))))
    counts = Counter(before.values())
    if set(counts) != {"AMB1", "ALC", "indices"}:
        raise Refused("incomplete ME cook")
    for name, kind in sorted(before.items()):
        if payload(out / name, kind, installed) != payload(fresh / name, kind, current):
            raise Refused(f"{kind} payload changed: {name}, full recook required")
    return dict(counts)


def recook(build, out, data, fresh):
    def run(tool, *args, seed=None):
        env = os.environ.copy()
        env.pop("ME_ALC_SEED_OUT", None)
        if seed:
            env["ME_ALC_SEED_OUT"] = str(seed)
        result = subprocess.run([build / tool, *args], env=env, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT)
        if result.returncode:
            raise Refused(f"{tool} failed: " + result.stdout[-800:].decode(errors="replace"))

    def packages(rel):
        dst = fresh / rel
        dst.mkdir(parents=True)
        for src in (out / rel).glob("*.upk"):
            (dst / src.name).symlink_to(src)
        return dst

    # Legacy chapters and Flight have different staging and boot recipes.
    edge = Path("sp01_z0")
    for rel in (Path("plain"), edge / "plain"):
        dst = packages(rel)
        stamp = out / rel / "me-boot.id"
        (dst / stamp.name).symlink_to(stamp)
        run("amr_body_cook", "--packages", dst, "--out", dst, "--pack-id", stamp.read_text().strip())
    (fresh / "game").symlink_to(data / "sp00/game", target_is_directory=True)
    (fresh / "sp00").mkdir()
    directory = fresh / "sp00/collision"
    # The first full hash creates the seed. The SP00 cooker creates directory.
    run("me_cook_collision", fresh, directory, seed=directory / "alc3.sources")
    for name in ("zone0.levels", "zone2.levels"):
        (fresh / name).symlink_to(out / edge / name)
    run("me_sp01_cook", data, fresh, "--zone", "all", "--only", "collision",
        seed=fresh / edge / "alc3.sources")

    zones = sorted((out / "sp01b").glob("E[0-9]*"))
    if not zones:
        raise Refused("missing Flight zones")
    # Use the installed package bytes as the input even when the graph tree
    # has been discarded. stage_set checks every UPK and rebuilds the pack id.
    for zone in zones:
        rel = zone.relative_to(out)
        packages(rel / "plain")
        work = fresh / ("input-" + zone.name)
        work.mkdir()
        (work / "plain").symlink_to(zone / "plain", target_is_directory=True)
        (work / "sp01b").symlink_to(fresh / "sp01b", target_is_directory=True)
        run("me_sp01_cook", data, work, "--chapter", "sp01b", "--set", zone.name,
            "--only", "boot,collision")
        for name in ("plain/me-boot.id", "zone.levels"):
            if (zone / name).read_bytes() != (fresh / rel / name).read_bytes():
                raise Refused(f"{zone.name}/{name}: changed boot set")


def check(build, out, data):
    start = time.monotonic()
    installed, current = installed_revision(out), revision(build)
    with tempfile.TemporaryDirectory(dir=build, prefix="recook-") as directory:
        fresh = Path(directory)
        recook(build, out.resolve(), data.resolve(), fresh)
        counts = compare(out, fresh, installed, current)
    print(f"ME recook {time.monotonic()-start:.1f} s, identical {counts}, "
          f"installed={installed.decode()} current={current.decode()}", flush=True)
    return counts


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, help="host build directory")
    parser.add_argument("out", type=Path, help="accepted, unpacked stage/out")
    parser.add_argument("data", type=Path, help="stage/legacy containing game and sp00/game")
    args = parser.parse_args()
    try:
        check(args.build, args.out, args.data)
    except (OSError, Refused, ValueError) as e:
        sys.exit(f"recook refused: {e}")
