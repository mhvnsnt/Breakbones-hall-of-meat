#!/usr/bin/env python3
"""Replace one Skate 3 ABIN clip with a retail-compatible RAW animation.

It preserves every other block byte-for-byte and rebuilds only the selected
clip. RAW is much larger than VBR, but it supports arbitrary keyframes and the
game already contains a decoder for it.
"""

from __future__ import annotations

import argparse
import json
import math
import struct
import sys
from dataclasses import asdict
from pathlib import Path
from typing import Dict, Iterable, List, Sequence, Tuple

SCRIPT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR / "sk8anims"))

from abin_importer import (  # noqa: E402
    AbinFile,
    AnimClip,
    CODEC_RAW,
    _FS_CHARSET,
    _FS_SEED,
    SQT,
    decode_clip_frame,
)


def align16(value: int) -> int:
    return (value + 15) & ~15


def pack_u32(buffer: bytearray, offset: int, value: int) -> None:
    struct.pack_into(">I", buffer, offset, value)


def pack_f32(buffer: bytearray, offset: int, value: float) -> None:
    struct.pack_into(">f", buffer, offset, value)


def encode_fast_string36(name: str) -> bytes:
    """Encode an engine FastString36 name as six big-endian u32 words."""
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


def quat_mul(
    a: Sequence[float], b: Sequence[float]
) -> Tuple[float, float, float, float]:
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return (
        aw * bx + ax * bw + ay * bz - az * by,
        aw * by - ax * bz + ay * bw + az * bx,
        aw * bz + ax * by - ay * bx + az * bw,
        aw * bw - ax * bx - ay * by - az * bz,
    )


def axis_angle(
    axis: Sequence[float], radians: float
) -> Tuple[float, float, float, float]:
    length = math.sqrt(sum(component * component for component in axis))
    if length < 1e-8:
        return (0.0, 0.0, 0.0, 1.0)
    half = radians * 0.5
    scale = math.sin(half) / length
    return (
        axis[0] * scale,
        axis[1] * scale,
        axis[2] * scale,
        math.cos(half),
    )


def normalize_quat(
    quat: Sequence[float],
) -> Tuple[float, float, float, float]:
    length = math.sqrt(sum(component * component for component in quat))
    if length < 1e-8:
        return (0.0, 0.0, 0.0, 1.0)
    return tuple(component / length for component in quat)  # type: ignore[return-value]


def decode_frames(data: bytes, clip: AnimClip, abin: AbinFile) -> List[Dict[int, SQT]]:
    decoders = {}
    return [
        decode_clip_frame(data, clip, decoders, frame_index, abin.hierarchy)
        for frame_index in range(clip.num_frames)
    ]


def apply_corkscrew_demo(frames: List[Dict[int, SQT]]) -> None:
    """Make an unmistakable full-body test animation from an existing clip."""
    if len(frames) < 2:
        return

    for frame_index, frame in enumerate(frames):
        t = frame_index / (len(frames) - 1)
        envelope = math.sin(math.pi * t)

        # Hips: one full local-axis roll over the clip.
        if 1 in frame:
            sqt = frame[1]
            delta = axis_angle((0.0, 0.0, 1.0), math.tau * t)
            frame[1] = SQT(
                sqt.scale,
                normalize_quat(quat_mul(delta, sqt.quat)),
                sqt.trans,
            )

        # Arms: flare outward during the middle of the roll.
        for bone_index, sign in ((10, 1.0), (14, -1.0)):
            if bone_index not in frame:
                continue
            sqt = frame[bone_index]
            delta = axis_angle((1.0, 0.0, 0.0), sign * 1.35 * envelope)
            frame[bone_index] = SQT(
                sqt.scale,
                normalize_quat(quat_mul(delta, sqt.quat)),
                sqt.trans,
            )


def apply_onboard_board_flip_demo(frames: List[Dict[int, SQT]]) -> None:
    """Animate the inferred OnBoard board-root channel independently.

    OnBoard's 36-channel hierarchy partitions channels 25..35 into its final
    three parts. Channel 25 is the root of that subtree (its parent is channel
    0); changing it therefore drives the complete board/truck/wheel subtree
    while leaving the authored skater channels untouched.
    """
    if len(frames) < 2:
        return

    for frame_index, frame in enumerate(frames):
        if 25 not in frame:
            continue
        t = frame_index / (len(frames) - 1)
        sqt = frame[25]

        # Return to the source orientation at the final frame so the additive
        # clip can blend out cleanly. Combining a full local-axis flip with a
        # small mid-clip shuv makes the board track easy to distinguish in
        # decoded-frame evidence.
        flip = axis_angle((1.0, 0.0, 0.0), math.tau * t)
        shuv = axis_angle((0.0, 0.0, 1.0), 0.45 * math.sin(math.pi * t))
        delta = quat_mul(shuv, flip)
        frame[25] = SQT(
            sqt.scale,
            normalize_quat(quat_mul(delta, sqt.quat)),
            sqt.trans,
        )


def load_json_frames(path: Path) -> Tuple[float, List[Dict[int, SQT]]]:
    document = json.loads(path.read_text(encoding="utf-8"))
    fps = float(document["fps"])
    frames: List[Dict[int, SQT]] = []
    for source_frame in document["frames"]:
        frame: Dict[int, SQT] = {}
        for bone_key, value in source_frame.items():
            frame[int(bone_key)] = SQT(
                tuple(float(v) for v in value.get("scale", (1, 1, 1))),
                tuple(float(v) for v in value.get("quat", (0, 0, 0, 1))),
                tuple(float(v) for v in value.get("trans", (0, 0, 0))),
            )
        frames.append(frame)
    if not frames:
        raise ValueError("JSON animation has no frames")
    return fps, frames


def save_json_frames(path: Path, fps: float, frames: List[Dict[int, SQT]]) -> None:
    document = {
        "format": "skate3-sqt-animation-v1",
        "fps": fps,
        "frames": [
            {str(bone): asdict(sqt) for bone, sqt in sorted(frame.items())}
            for frame in frames
        ],
    }
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(document, indent=2), encoding="utf-8")


def normalize_frame_quaternions(frames: List[Dict[int, SQT]]) -> None:
    for frame in frames:
        for bone_index, sqt in list(frame.items()):
            frame[bone_index] = SQT(
                sqt.scale,
                normalize_quat(sqt.quat),
                sqt.trans,
            )


def full_mask(channel_count: int) -> int:
    if channel_count >= 32:
        return 0xFFFFFFFF
    return (1 << channel_count) - 1


def channel_mask(
    bone_indices: Sequence[int],
    frames: Sequence[Dict[int, SQT]],
    attribute: str,
    default: Sequence[float],
    epsilon: float = 1e-6,
) -> int:
    """Only store channels that differ from RAW's implicit default value."""
    mask = 0
    for channel_index, bone_index in enumerate(bone_indices):
        for frame in frames:
            values = getattr(frame.get(bone_index, SQT()), attribute)
            if any(abs(value - base) > epsilon for value, base in zip(values, default)):
                mask |= 1 << channel_index
                break
    return mask


def build_raw_part(
    m_header: int,
    bone_indices: Sequence[int],
    frames: Sequence[Dict[int, SQT]],
) -> bytes:
    channel_count = len(bone_indices)
    if not 1 <= channel_count <= 32:
        raise ValueError(f"RAW part channel count is unsupported: {channel_count}")

    scale_mask = channel_mask(bone_indices, frames, "scale", (1.0, 1.0, 1.0))
    quat_mask = channel_mask(bone_indices, frames, "quat", (0.0, 0.0, 0.0, 1.0))
    trans_mask = channel_mask(bone_indices, frames, "trans", (0.0, 0.0, 0.0))
    frame_size = (
        12 * scale_mask.bit_count()
        + 16 * quat_mask.bit_count()
        + 12 * trans_mask.bit_count()
    )
    frame_data = bytearray()
    for frame in frames:
        for channel_index, bone_index in enumerate(bone_indices):
            sqt = frame.get(bone_index, SQT())
            channel_bit = 1 << channel_index
            if scale_mask & channel_bit:
                frame_data.extend(struct.pack(">3f", *sqt.scale))
            if quat_mask & channel_bit:
                # VBR reconstruction introduces small length error (observed
                # up to ~0.6%). Retail RAW quaternions are unit-normalized to
                # float precision, and the game's fast interpolation path
                # assumes that invariant when indexing its acos/sine tables.
                frame_data.extend(struct.pack(">4f", *normalize_quat(sqt.quat)))
            if trans_mask & channel_bit:
                frame_data.extend(struct.pack(">3f", *sqt.trans))

    compression_header = bytearray(32)
    struct.pack_into(
        ">6IHBBB",
        compression_header,
        0,
        scale_mask,
        0,
        quat_mask,
        0,
        trans_mask,
        0,
        frame_size,
        channel_count - 1,
        0,
        0,
    )

    part = bytearray(0x30)
    struct.pack_into(
        ">4I",
        part,
        0,
        # Every retail RAW AnimationPart uses sizing/type flags 0x0002.
        # Keeping the source VBR flags makes the runtime allocate the wrong
        # per-part object even though a standalone decoder can read the data.
        (m_header & 0xFFFF) | 0x00020000,
        len(frame_data),
        0x10,
        0x30,
    )
    part[0x10:0x30] = compression_header
    part.extend(frame_data)
    return bytes(part)


def relocate_runtime_tail(
    runtime_tail: bytes,
    old_start: int,
    new_start: int,
) -> bytes:
    """Relocate relative pointers embedded in a retail stream-table tail."""
    output = bytearray(runtime_tail)
    old_end = old_start + len(runtime_tail)
    delta = new_start - old_start
    for offset in range(0, len(output) - 3, 4):
        value = struct.unpack_from(">I", output, offset)[0]
        if old_start <= value < old_end:
            pack_u32(output, offset, value + delta)
    return bytes(output)


def extract_clip_runtime_tail(data: bytes, clip: AnimClip) -> Tuple[bytes, int]:
    compressed_end = struct.unpack_from(">I", data, clip.base_off + 0x30)[0]
    allocated_end = struct.unpack_from(">I", data, clip.base_off + 0x2C)[0]
    if allocated_end < compressed_end:
        raise ValueError("Clip allocation end precedes its compressed-data end")
    return (
        data[clip.base_off + compressed_end : clip.base_off + allocated_end],
        compressed_end,
    )


def build_raw_clip_block(
    original_data: bytes,
    clip: AnimClip,
    abin: AbinFile,
    fps: float,
    frames: Sequence[Dict[int, SQT]],
    runtime_tail_template: bytes,
    runtime_tail_template_start: int,
    runtime_descriptor_template: bytes,
) -> bytes:
    if abin.hierarchy is None:
        raise ValueError("ABIN has no hierarchy")
    if len(clip.parts) != len(abin.hierarchy.parts):
        raise ValueError(
            f"Clip has {len(clip.parts)} parts but hierarchy has "
            f"{len(abin.hierarchy.parts)}"
        )

    original_block = original_data[
        clip.header.offset : clip.header.offset + clip.header.size
    ]
    base_relative = clip.base_off - clip.header.offset
    minimum_first_part = align16(base_relative + 0x38 + len(clip.parts) * 4)
    first_part_relative = max(
        clip.parts[0].abs_offset - clip.header.offset,
        minimum_first_part,
    )
    output = bytearray(original_block[:first_part_relative])
    if len(output) < first_part_relative:
        output.extend(b"\x00" * (first_part_relative - len(output)))

    # DataHeader codec and the common clip timing fields.
    pack_u32(output, 8, CODEC_RAW)
    pack_f32(output, base_relative + 0x20, fps)
    pack_f32(output, base_relative + 0x24, float(len(frames)))
    if len(runtime_descriptor_template) != 4:
        raise ValueError("RAW runtime descriptor template must be four bytes")
    # This word is codec-specific. Its low byte is consumed as the number of
    # chained runtime records at base + the 0x2C offset, while bits 8..12 are
    # the number of AnimationPart table entries patched during database load.
    # Keep the retail RAW flags/record count but encode this target's part
    # count; blindly copying a descriptor from a larger skeleton makes the
    # loader walk into the first part header and corrupt clip metadata.
    if len(clip.parts) > 0x1F:
        raise ValueError("RAW runtime descriptor supports at most 31 parts")
    runtime_descriptor = struct.unpack(">I", runtime_descriptor_template)[0]
    runtime_descriptor &= ~(0x1F << 8)
    runtime_descriptor |= len(clip.parts) << 8
    pack_u32(output, base_relative + 0x34, runtime_descriptor)

    table_offset = base_relative + 0x38
    table_capacity = (first_part_relative - (base_relative + 0x38)) // 4
    for index in range(table_capacity):
        pack_u32(output, table_offset + index * 4, 0)

    for part_index, (source_part, hierarchy_part) in enumerate(
        zip(clip.parts, abin.hierarchy.parts)
    ):
        desired_offset = align16(len(output))
        output.extend(b"\x00" * (desired_offset - len(output)))
        relative_to_base = desired_offset - base_relative
        pack_u32(output, table_offset + part_index * 4, relative_to_base)

        bone_indices = range(
            hierarchy_part.sqt_offset,
            hierarchy_part.sqt_offset + source_part.channel_count,
        )
        output.extend(
            build_raw_part(source_part.m_header, list(bone_indices), frames)
        )

    compressed_end_relative = len(output) - base_relative
    pack_u32(output, base_relative + 0x30, compressed_end_relative)

    runtime_tail = relocate_runtime_tail(
        runtime_tail_template,
        runtime_tail_template_start,
        compressed_end_relative,
    )
    output.extend(runtime_tail)
    allocated_end_relative = compressed_end_relative + len(runtime_tail)
    pack_u32(output, base_relative + 0x2C, allocated_end_relative)

    output.extend(b"\x00" * (align16(len(output)) - len(output)))
    pack_u32(output, 0, len(output))
    return bytes(output)


def replace_clip_block(data: bytes, clip: AnimClip, replacement: bytes) -> bytes:
    before = data[: clip.header.offset]
    after = data[clip.header.offset + clip.header.size :]
    output = bytearray(before + replacement + after)
    pack_u32(output, 0, len(output))
    return bytes(output)


def find_clip(abin: AbinFile, name: str) -> AnimClip:
    matches = [clip for clip in abin.clips if clip.header.name == name]
    if len(matches) != 1:
        raise ValueError(f"Expected one clip named {name!r}, found {len(matches)}")
    return matches[0]


def max_frame_error(
    expected: Sequence[Dict[int, SQT]],
    actual: Sequence[Dict[int, SQT]],
) -> float:
    error = 0.0
    for expected_frame, actual_frame in zip(expected, actual):
        for bone, expected_sqt in expected_frame.items():
            # RAW omits identity/default channels entirely. The runtime treats
            # absent channels as SQT(), so compare against that same default.
            actual_sqt = actual_frame.get(bone, SQT())
            for expected_values, actual_values in (
                (expected_sqt.scale, actual_sqt.scale),
                (expected_sqt.quat, actual_sqt.quat),
                (expected_sqt.trans, actual_sqt.trans),
            ):
                error = max(
                    error,
                    *(abs(a - b) for a, b in zip(expected_values, actual_values)),
                )
    return error


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--target", required=True)
    parser.add_argument(
        "--output-name",
        help=(
            "Rename the rebuilt target clip to a unique FastString36 name; "
            "useful when loading the output beside the retail database"
        ),
    )
    parser.add_argument(
        "--source",
        action="append",
        help=(
            "Source clip to decode; repeat to concatenate clips in order. "
            "Defaults to --target."
        ),
    )
    parser.add_argument(
        "--source-abin",
        type=Path,
        help=(
            "Optional ABIN supplying --source clips. Its hierarchy must "
            "exactly match the target bank."
        ),
    )
    parser.add_argument("--json-in", type=Path)
    parser.add_argument("--json-out", type=Path)
    parser.add_argument(
        "--raw-template-abin",
        type=Path,
        required=True,
        help="Retail RAW ABIN supplying the runtime stream-table-tail layout",
    )
    parser.add_argument(
        "--raw-template-clip",
        required=True,
        help="Retail RAW clip whose runtime tail is compatible with the target skeleton",
    )
    parser.add_argument(
        "--demo",
        choices=("none", "corkscrew", "onboard-board-flip"),
        default="none",
        help="Apply a conspicuous test motion after loading the source clip",
    )
    args = parser.parse_args()

    data = args.input.read_bytes()
    abin = AbinFile(data)
    target = find_clip(abin, args.target)

    if args.json_in:
        fps, frames = load_json_frames(args.json_in)
        source_name = str(args.json_in)
    else:
        source_path = args.source_abin or args.input
        source_data = source_path.read_bytes()
        source_abin = AbinFile(source_data)
        if (
            source_abin.hierarchy is None
            or abin.hierarchy is None
            or source_abin.hierarchy.parents != abin.hierarchy.parents
        ):
            raise ValueError(
                "Source and target ABIN hierarchies do not match exactly"
            )
        source_names = args.source or [args.target]
        sources = [find_clip(source_abin, name) for name in source_names]
        fps_values = {source.fps for source in sources}
        if len(fps_values) != 1:
            raise ValueError(
                "Concatenated source clips must use the same frame rate"
            )
        fps = sources[0].fps
        frames = []
        for source in sources:
            frames.extend(decode_frames(source_data, source, source_abin))
        source_name = "+".join(source.header.name for source in sources)

    if args.demo == "corkscrew":
        apply_corkscrew_demo(frames)
    elif args.demo == "onboard-board-flip":
        apply_onboard_board_flip_demo(frames)

    normalize_frame_quaternions(frames)

    if args.json_out:
        save_json_frames(args.json_out, fps, frames)

    template_data = args.raw_template_abin.read_bytes()
    template_abin = AbinFile(template_data)
    template_clip = find_clip(template_abin, args.raw_template_clip)
    if template_clip.header.codec != CODEC_RAW:
        raise ValueError("The runtime-tail template clip is not a retail RAW clip")
    runtime_tail_template, runtime_tail_template_start = extract_clip_runtime_tail(
        template_data,
        template_clip,
    )
    if not runtime_tail_template:
        raise ValueError("The retail RAW template clip has no runtime tail")

    runtime_descriptor_template = template_data[
        template_clip.base_off + 0x34 : template_clip.base_off + 0x38
    ]
    replacement = build_raw_clip_block(
        data,
        target,
        abin,
        fps,
        frames,
        runtime_tail_template,
        runtime_tail_template_start,
        runtime_descriptor_template,
    )
    output = bytearray(replace_clip_block(data, target, replacement))
    output_name = (args.output_name or args.target).upper()
    if args.output_name:
        output[target.header.offset + 0x10 : target.header.offset + 0x28] = (
            encode_fast_string36(output_name)
        )
    output = bytes(output)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(output)

    verify_abin = AbinFile(output)
    verify_target = find_clip(verify_abin, output_name)
    verify_descriptor = struct.unpack_from(
        ">I",
        output,
        verify_target.base_off + 0x34,
    )[0]
    template_descriptor = struct.unpack(">I", runtime_descriptor_template)[0]
    verify_part_count = (verify_descriptor >> 8) & 0x1F
    if verify_part_count != len(verify_target.parts):
        raise RuntimeError(
            "RAW runtime descriptor part-count verification failed: "
            f"descriptor={verify_part_count}, clip={len(verify_target.parts)}"
        )
    if (verify_descriptor & 0xFF) != (template_descriptor & 0xFF):
        raise RuntimeError(
            "RAW runtime descriptor record-count verification failed: "
            f"descriptor={verify_descriptor & 0xFF}, "
            f"template={template_descriptor & 0xFF}"
        )
    verify_frames = decode_frames(output, verify_target, verify_abin)
    error = max_frame_error(frames, verify_frames)
    if len(verify_frames) != len(frames) or error > 1e-5:
        raise RuntimeError(
            f"RAW round-trip verification failed: frames={len(verify_frames)}/"
            f"{len(frames)}, max_error={error}"
        )

    print(f"Source animation: {source_name}")
    print(f"Target clip:      {args.target}")
    print(f"Output clip name: {output_name}")
    print(f"Frames / FPS:     {len(frames)} / {fps:g}")
    print(f"Old block size:   {target.header.size:,} bytes")
    print(f"New block size:   {len(replacement):,} bytes")
    print(f"RAW runtime tail: {len(runtime_tail_template):,} bytes")
    print(f"Runtime descriptor: 0x{verify_descriptor:08X}")
    print(f"Runtime part count:  {verify_part_count}")
    print(f"Output ABIN:      {args.output} ({len(output):,} bytes)")
    print(f"Round-trip error: {error:.9g}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
