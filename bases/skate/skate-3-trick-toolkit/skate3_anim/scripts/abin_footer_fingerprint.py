#!/usr/bin/env python3
"""Fingerprint RAW runtime stream-table tails independent of block offset."""

from __future__ import annotations

import argparse
import hashlib
import struct
import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR / "sk8anims"))

from abin_importer import AbinFile, CODEC_RAW  # noqa: E402


def runtime_tail(data: bytes, clip) -> tuple[bytes, int]:
    start = struct.unpack_from(">I", data, clip.base_off + 0x30)[0]
    end = struct.unpack_from(">I", data, clip.base_off + 0x2C)[0]
    if not 0 <= start <= end:
        return b"", start
    return data[clip.base_off + start : clip.base_off + end], start


def normalized_digest(data: bytes, start: int) -> str:
    normalized = bytearray(data)
    end = start + len(data)
    for offset in range(0, len(normalized) - 3, 4):
        value = struct.unpack_from(">I", normalized, offset)[0]
        if start <= value < end:
            struct.pack_into(">I", normalized, offset, value - start)
    return hashlib.sha256(normalized).hexdigest().upper()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", required=True, type=Path)
    parser.add_argument("--target")
    args = parser.parse_args()

    data = args.input.read_bytes()
    abin = AbinFile(data)
    clips = [
        clip
        for clip in abin.clips
        if clip.header.codec == CODEC_RAW
        and (args.target is None or clip.header.name == args.target)
    ]
    if args.target and len(clips) != 1:
        raise ValueError(
            f"Expected one RAW clip named {args.target!r}, found {len(clips)}"
        )
    for clip in clips:
        raw_tail, start = runtime_tail(data, clip)
        print(
            f"{clip.header.name}\tblock={clip.header.size}\t"
            f"runtime_tail={len(raw_tail)}\tstart=0x{start:X}\t"
            f"normalized_sha256={normalized_digest(raw_tail, start)}"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
