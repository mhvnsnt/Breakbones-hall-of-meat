"""Expand the native VBR part allocations of one ABIN animation clip.

The first VBR writer deliberately encoded in-place.  That is ideal for small
edits, but a strongly edited channel can require more coefficient bytes than
the retail part owns.  This utility rebuilds the clip block while preserving
the VBR codec, part headers, compression metadata, and runtime tail.  The
existing in-place encoder can then fill the enlarged frame-block allocations.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
import sys
from pathlib import Path


SCRIPT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR / "sk8anims"))

from abin_importer import AbinFile, VBRPartDecoder, _is_vbr  # noqa: E402
from abin_raw_replacer import relocate_runtime_tail  # noqa: E402


def align16(value: int) -> int:
    return (value + 15) & ~15


def pack_u16(data: bytearray, offset: int, value: int) -> None:
    if not 0 <= value <= 0xFFFF:
        raise ValueError(f"u16 value out of range: {value}")
    struct.pack_into(">H", data, offset, value)


def pack_u32(data: bytearray, offset: int, value: int) -> None:
    struct.pack_into(">I", data, offset, value)


def find_clip(bank: AbinFile, name: str):
    matches = [clip for clip in bank.clips if clip.header.name == name]
    if len(matches) != 1:
        raise ValueError(f"expected one clip named {name!r}, found {len(matches)}")
    return matches[0]


def rebuild_expanded_vbr_clip(
    data: bytes,
    clip,
    extra_per_part: int,
) -> tuple[bytes, list[dict]]:
    if not _is_vbr(clip.header):
        raise ValueError(f"{clip.header.name} is not native VBR")
    if extra_per_part <= 0 or extra_per_part % 16:
        raise ValueError("--extra-per-part must be a positive multiple of 16")

    block = data[clip.header.offset : clip.header.offset + clip.header.size]
    base_rel = clip.base_off - clip.header.offset
    compressed_end = struct.unpack_from(">I", block, base_rel + 0x30)[0]
    allocation_end = struct.unpack_from(">I", block, base_rel + 0x2C)[0]
    if allocation_end < compressed_end:
        raise ValueError("clip allocation end precedes compressed-data end")

    first_part_rel = clip.parts[0].abs_offset - clip.header.offset
    output = bytearray(block[:first_part_rel])
    part_reports: list[dict] = []

    for index, part in enumerate(clip.parts):
        part_rel = part.abs_offset - clip.header.offset
        if index + 1 < len(clip.parts):
            old_segment_end = (
                clip.parts[index + 1].abs_offset - clip.header.offset
            )
        else:
            old_segment_end = base_rel + compressed_end
        old_data_end = part_rel + part.comp_data_rel + part.csize
        if old_data_end > old_segment_end:
            raise ValueError(
                f"part {index} compressed data exceeds its allocation"
            )

        info = VBRPartDecoder(data, part)._ensure()
        if not info.frame_block_sz:
            raise ValueError(f"part {index} has no VBR frame blocks")
        old_part = bytearray(block[part_rel:old_segment_end])
        local_data_end = part.comp_data_rel + part.csize
        old_part[local_data_end:local_data_end] = b"\x00" * extra_per_part
        pack_u32(old_part, 4, part.csize + extra_per_part)
        frame_sizes_rel = info.frame_block_sz_off - part.abs_offset
        last_frame_size_offset = (
            frame_sizes_rel + (len(info.frame_block_sz) - 1) * 2
        )
        pack_u16(
            old_part,
            last_frame_size_offset,
            info.frame_block_sz[-1] + extra_per_part,
        )

        desired_part_rel = align16(len(output))
        output.extend(b"\x00" * (desired_part_rel - len(output)))
        table_rel = base_rel + 0x38 + index * 4
        pack_u32(output, table_rel, desired_part_rel - base_rel)
        output.extend(old_part)
        part_reports.append(
            {
                "part": index,
                "old_compressed_data_size": part.csize,
                "new_compressed_data_size": part.csize + extra_per_part,
                "old_last_frame_block_size": info.frame_block_sz[-1],
                "new_last_frame_block_size": (
                    info.frame_block_sz[-1] + extra_per_part
                ),
            }
        )

    new_compressed_end = len(output) - base_rel
    runtime_tail = block[
        base_rel + compressed_end : base_rel + allocation_end
    ]
    output.extend(
        relocate_runtime_tail(
            runtime_tail,
            compressed_end,
            new_compressed_end,
        )
    )
    new_allocation_end = len(output) - base_rel
    pack_u32(output, base_rel + 0x30, new_compressed_end)
    pack_u32(output, base_rel + 0x2C, new_allocation_end)
    output.extend(b"\x00" * (align16(len(output)) - len(output)))
    pack_u32(output, 0, len(output))
    return bytes(output), part_reports


def replace_clip_block(data: bytes, clip, replacement: bytes) -> bytes:
    output = bytearray(
        data[: clip.header.offset]
        + replacement
        + data[clip.header.offset + clip.header.size :]
    )
    pack_u32(output, 0, len(output))
    return bytes(output)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--target", required=True)
    parser.add_argument("--extra-per-part", type=int, default=256)
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()

    source = args.input.read_bytes()
    bank = AbinFile(source)
    target = find_clip(bank, args.target)
    replacement, parts = rebuild_expanded_vbr_clip(
        source,
        target,
        args.extra_per_part,
    )
    encoded = replace_clip_block(source, target, replacement)

    verify_bank = AbinFile(encoded)
    verify_target = find_clip(verify_bank, args.target)
    if len(verify_target.parts) != len(target.parts):
        raise RuntimeError("expanded VBR part count changed")
    if not _is_vbr(verify_target.header):
        raise RuntimeError("expanded clip is no longer native VBR")
    for old_part, new_part in zip(target.parts, verify_target.parts):
        if new_part.csize != old_part.csize + args.extra_per_part:
            raise RuntimeError(
                f"part {old_part.table_index} size did not expand correctly"
            )

    report = {
        "schema": "skate3-vbr-expanded-allocation-v1",
        "input": str(args.input.resolve()),
        "input_sha256": hashlib.sha256(source).hexdigest().upper(),
        "output": str(args.output.resolve()),
        "output_sha256": hashlib.sha256(encoded).hexdigest().upper(),
        "target": args.target,
        "codec": "VBR",
        "extra_per_part": args.extra_per_part,
        "old_clip_size": target.header.size,
        "new_clip_size": verify_target.header.size,
        "parts": parts,
        "passed": True,
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(encoded)
    report_text = json.dumps(report, indent=2)
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(report_text + "\n", encoding="utf-8")
    print(report_text)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
