#!/usr/bin/env python3
"""Build a small ABIN containing one hierarchy and selected animation clips."""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR / "sk8anims"))

from abin_importer import AbinFile, SQT, decode_clip_frame  # noqa: E402
from abin_rename_clip import encode_fast_string36  # noqa: E402


def find_one(abin: AbinFile, name: str):
    matches = [clip for clip in abin.clips if clip.header.name == name]
    if len(matches) != 1:
        raise ValueError(f"Expected one clip named {name!r}, found {len(matches)}")
    return matches[0]


def verify_identity_export(
    source: bytes,
    abin: AbinFile,
    clip,
    json_path: Path,
    tolerance: float,
) -> float:
    """Gate VBR passthrough on an unchanged Blender-exported SQT sequence.

    This intentionally does not pretend to encode edited frames. It is the
    lossless identity path: if Blender's exported values agree with the source
    clip within tolerance, preserve the already valid native VBR payload and
    all codec-specific runtime metadata byte-for-byte.
    """
    document = json.loads(json_path.read_text(encoding="utf-8"))
    exported_frames = document.get("frames", [])
    exported_fps = float(document.get("fps", 0.0))
    if len(exported_frames) != clip.num_frames:
        raise ValueError(
            f"{json_path}: exported frame count {len(exported_frames)} "
            f"does not match {clip.header.name} ({clip.num_frames})"
        )
    if abs(exported_fps - clip.fps) > 1e-6:
        raise ValueError(
            f"{json_path}: exported FPS {exported_fps} does not match "
            f"{clip.header.name} ({clip.fps})"
        )

    decoders = {}
    maximum_error = 0.0
    worst = None
    for frame_index, exported_frame in enumerate(exported_frames):
        decoded = decode_clip_frame(
            source, clip, decoders, frame_index, abin.hierarchy
        )
        exported_bones = {int(key) for key in exported_frame}
        if exported_bones != set(decoded):
            missing = sorted(set(decoded) - exported_bones)
            extra = sorted(exported_bones - set(decoded))
            raise ValueError(
                f"{json_path}: frame {frame_index} channel mismatch; "
                f"missing={missing}, extra={extra}"
            )
        for bone_index, expected in decoded.items():
            value = exported_frame[str(bone_index)]
            actual = SQT(
                tuple(float(v) for v in value["scale"]),
                tuple(float(v) for v in value["quat"]),
                tuple(float(v) for v in value["trans"]),
            )
            for attribute in ("scale", "quat", "trans"):
                expected_values = getattr(expected, attribute)
                actual_values = getattr(actual, attribute)
                for component, (left, right) in enumerate(
                    zip(expected_values, actual_values)
                ):
                    error = abs(left - right)
                    if error > maximum_error:
                        maximum_error = error
                        worst = (
                            frame_index,
                            bone_index,
                            attribute,
                            component,
                            left,
                            right,
                        )
    if maximum_error > tolerance:
        raise ValueError(
            f"{json_path}: identity export error {maximum_error:.9g} exceeds "
            f"tolerance {tolerance:.9g}; worst={worst}"
        )
    return maximum_error


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--target", required=True, action="append")
    parser.add_argument("--output-name", action="append")
    parser.add_argument(
        "--verify-json",
        type=Path,
        action="append",
        help=(
            "Blender-exported SQT JSON corresponding to each --target. When "
            "provided, byte-preserved VBR output is allowed only if every "
            "exported component matches the source within --verify-tolerance."
        ),
    )
    parser.add_argument("--verify-tolerance", type=float, default=1e-5)
    args = parser.parse_args()

    source = args.input.read_bytes()
    abin = AbinFile(source)
    if abin.hierarchy is None:
        raise ValueError("Source ABIN has no hierarchy")
    targets = [find_one(abin, name) for name in args.target]
    if args.verify_json and len(args.verify_json) != len(targets):
        raise ValueError(
            "--verify-json must be omitted or supplied once per --target"
        )
    if args.output_name and len(args.output_name) != len(targets):
        raise ValueError(
            "--output-name must be omitted or supplied once per --target"
        )
    output_names = [
        name.upper()
        for name in (
            args.output_name
            if args.output_name
            else [target.header.name for target in targets]
        )
    ]
    if len(set(output_names)) != len(output_names):
        raise ValueError("Output clip names must be unique")

    identity_errors = []
    if args.verify_json:
        identity_errors = [
            verify_identity_export(
                source,
                abin,
                target,
                json_path,
                args.verify_tolerance,
            )
            for target, json_path in zip(targets, args.verify_json)
        ]

    hierarchy_offset = abin.hierarchy.skel_base - 0x30
    hierarchy_size = struct.unpack_from(">I", source, hierarchy_offset)[0]
    hierarchy_block = source[
        hierarchy_offset : hierarchy_offset + hierarchy_size
    ]
    clip_blocks = []
    for target, output_name in zip(targets, output_names):
        clip_block = bytearray(
            source[
                target.header.offset : target.header.offset + target.header.size
            ]
        )
        clip_block[0x10:0x28] = encode_fast_string36(output_name)
        clip_blocks.append(clip_block)

    # DataHeader blocks are internally relative and 16-byte aligned. Preserve
    # the outer wrapper metadata, replace its total size, then concatenate the
    # hierarchy and selected clip without carrying unrelated retail banks.
    output = bytearray(source[:0x30])
    output.extend(hierarchy_block)
    for clip_block in clip_blocks:
        output.extend(clip_block)
    struct.pack_into(">I", output, 0, len(output))

    verified = AbinFile(bytes(output))
    if verified.hierarchy is None:
        raise RuntimeError("Minimal ABIN lost its hierarchy")
    renamed_clips = [
        find_one(verified, output_name) for output_name in output_names
    ]
    if len(verified.clips) != len(targets):
        raise RuntimeError(
            f"Minimal ABIN contains {len(verified.clips)} clips instead of "
            f"{len(targets)}"
        )
    for target, renamed in zip(targets, renamed_clips):
        if (
            renamed.header.codec != target.header.codec
            or renamed.header.size != target.header.size
            or renamed.num_frames != target.num_frames
            or renamed.fps != target.fps
            or len(renamed.parts) != len(target.parts)
        ):
            raise RuntimeError(
                f"Selected clip metadata changed during extraction: "
                f"{target.header.name}"
            )

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(output)
    digest = hashlib.sha256(output).hexdigest().upper()
    print(f"Input ABIN:       {args.input} ({len(source):,} bytes)")
    for target, output_name, renamed in zip(
        targets, output_names, renamed_clips
    ):
        print(f"Selected clip:    {target.header.name} -> {output_name}")
        print(
            f"Codec / frames:   0x{renamed.header.codec:08X} / "
            f"{renamed.num_frames}"
        )
    if args.verify_json:
        for target, json_path, error in zip(
            targets, args.verify_json, identity_errors
        ):
            print(
                f"Identity verified: {target.header.name} <- {json_path} "
                f"(max error {error:.9g})"
            )
    print(f"Hierarchy block:  {hierarchy_size:,} bytes")
    print(
        "Clip blocks:      "
        + ", ".join(f"{target.header.size:,}" for target in targets)
        + " bytes"
    )
    print(f"Output ABIN:      {args.output} ({len(output):,} bytes)")
    print(f"SHA-256:          {digest}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
