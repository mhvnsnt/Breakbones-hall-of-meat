#!/usr/bin/env python3
"""Audit ABIN blocks for words that look like file-relative addresses.

This is deliberately heuristic: many animation payload words are floats or
packed codec data. It is useful for finding candidate absolute offsets that
must be adjusted when selected DataHeader blocks move in a minimized bank.
"""

from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR / "sk8anims"))

from abin_importer import AbinFile  # noqa: E402


def find_one(abin: AbinFile, name: str):
    matches = [clip for clip in abin.clips if clip.header.name == name]
    if len(matches) != 1:
        raise ValueError(f"Expected one clip named {name!r}, found {len(matches)}")
    return matches[0]


def classify(
    value: int,
    file_size: int,
    clip_start: int,
    clip_end: int,
    hierarchy_start: int,
    hierarchy_end: int,
) -> str | None:
    if clip_start <= value < clip_end:
        return "clip"
    if hierarchy_start <= value < hierarchy_end:
        return "hierarchy"
    if 0x30 <= value < file_size:
        return "file"
    return None


def audit(path: Path, target_name: str) -> None:
    data = path.read_bytes()
    abin = AbinFile(data)
    if abin.hierarchy is None:
        raise ValueError(f"{path} has no hierarchy")
    clip = find_one(abin, target_name)
    hierarchy_start = abin.hierarchy.skel_base - 0x30
    hierarchy_size = struct.unpack_from(">I", data, hierarchy_start)[0]
    hierarchy_end = hierarchy_start + hierarchy_size
    clip_start = clip.header.offset
    clip_end = clip_start + clip.header.size

    print(f"File:      {path} ({len(data):,} bytes)")
    print(
        f"Hierarchy: 0x{hierarchy_start:X}..0x{hierarchy_end:X} "
        f"({hierarchy_size:,} bytes)"
    )
    print(
        f"Clip:      {clip.header.name} 0x{clip_start:X}..0x{clip_end:X} "
        f"({clip.header.size:,} bytes), base=0x{clip.base_off:X}"
    )
    print("Candidate file-relative words:")
    count = 0
    for relative in range(0, clip.header.size - 3, 4):
        value = struct.unpack_from(">I", data, clip_start + relative)[0]
        region = classify(
            value,
            len(data),
            clip_start,
            clip_end,
            hierarchy_start,
            hierarchy_end,
        )
        if region is None:
            continue
        print(
            f"  clip+0x{relative:05X} file@0x{clip_start + relative:08X} "
            f"=0x{value:08X} ({region})"
        )
        count += 1
    print(f"Candidates: {count}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", required=True, type=Path)
    parser.add_argument("--target", required=True)
    args = parser.parse_args()
    audit(args.input, args.target)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
