#!/usr/bin/env python3
"""Clone an ABIN while assigning one clip a unique FastString36 name."""

from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR / "sk8anims"))

from abin_importer import AbinFile, _FS_CHARSET, _FS_SEED  # noqa: E402


def encode_fast_string36(name: str) -> bytes:
    normalized = name.upper()
    if not normalized or len(normalized) > 36:
        raise ValueError("ABIN clip names must contain 1..36 characters")
    unsupported = sorted(set(normalized) - set(_FS_CHARSET))
    if unsupported:
        raise ValueError(
            f"ABIN clip name contains unsupported characters: {unsupported}"
        )

    words = []
    for chunk_start in range(0, 36, 6):
        value = 0
        seed = _FS_SEED
        for character in normalized[chunk_start : chunk_start + 6]:
            value += (_FS_CHARSET.index(character) + 1) * seed
            seed //= 38
        words.append(value)
    return struct.pack(">6I", *words)


def find_one(abin: AbinFile, name: str):
    matches = [clip for clip in abin.clips if clip.header.name == name]
    if len(matches) != 1:
        raise ValueError(f"Expected one clip named {name!r}, found {len(matches)}")
    return matches[0]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--target", required=True)
    parser.add_argument("--output-name", required=True)
    args = parser.parse_args()

    data = bytearray(args.input.read_bytes())
    original = AbinFile(bytes(data))
    target = find_one(original, args.target)
    output_name = args.output_name.upper()
    if any(clip.header.name == output_name for clip in original.clips):
        raise ValueError(f"Output clip name already exists: {output_name}")

    name_offset = target.header.offset + 0x10
    data[name_offset : name_offset + 0x18] = encode_fast_string36(output_name)

    output = bytes(data)
    verified = AbinFile(output)
    renamed = find_one(verified, output_name)
    if any(clip.header.name == args.target for clip in verified.clips):
        raise RuntimeError("The original target name remains after rename")
    if (
        renamed.header.codec != target.header.codec
        or renamed.header.size != target.header.size
        or renamed.num_frames != target.num_frames
        or renamed.fps != target.fps
    ):
        raise RuntimeError("Renamed clip metadata changed unexpectedly")

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(output)
    print(f"Input ABIN:       {args.input} ({len(output):,} bytes)")
    print(f"Renamed clip:     {args.target} -> {output_name}")
    print(f"Codec / frames:   0x{renamed.header.codec:08X} / {renamed.num_frames}")
    print(f"Output ABIN:      {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
