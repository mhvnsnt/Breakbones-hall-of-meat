#!/usr/bin/env python3
"""Encode edited samples into a native Skate 3 VBR clip.

The encoder first preserves the source clip's part layout and allocations. If
the edited coefficient stream does not fit, the default production path grows
the clip's native-VBR part allocations and retries. It never changes the clip
to RAW. Use ``--no-auto-expand`` only for strict in-place regression tests.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import sys
from pathlib import Path


SCRIPT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR / "sk8anims"))

from abin_importer import (  # noqa: E402
    AbinFile,
    VBRPartDecoder,
    _IDCT_COEF_TABLE,
    _INITIAL_QUANT_TABLES,
    decode_clip_frame,
    _is_vbr,
)
from vbr_encoder import pack_coefficient_block, quantize_scalar_block  # noqa: E402
from abin_rename_clip import encode_fast_string36  # noqa: E402
from abin_vbr_expander import (  # noqa: E402
    rebuild_expanded_vbr_clip,
    replace_clip_block,
)


CHANNEL_ATTRIBUTES = ("scale", "quat", "trans")


def _native_scalar_block(decoder, info, block_index, channel_index, entry):
    """Decode all eight mathematical samples, including an unused tail."""

    coefficients = decoder._scratch_for_block(info, block_index)[
        entry * 8 : entry * 8 + 8
    ]
    quant_index = decoder._channel_index(info, block_index, channel_index)
    scale = max(abs(info.dct_min), abs(info.dct_max))
    quant = [
        initial * scale * scale + scale * (1.0 / 32768.0)
        for initial in _INITIAL_QUANT_TABLES[quant_index]
    ]
    channel = info.channels[channel_index]
    return [
        (
            sum(
                coefficients[coefficient]
                * quant[coefficient]
                * _IDCT_COEF_TABLE[frame][coefficient]
                for coefficient in range(8)
            )
            + 0.5
        )
        * (channel.ch_max - channel.ch_min)
        + channel.ch_min
        for frame in range(8)
    ]


def _find_one(bank: AbinFile, name: str):
    matches = [clip for clip in bank.clips if clip.header.name == name]
    if len(matches) != 1:
        raise ValueError(f"expected one clip named {name!r}, found {len(matches)}")
    return matches[0]


def _load_frames(path: Path, clip) -> list[dict]:
    document = json.loads(path.read_text(encoding="utf-8"))
    frames = document.get("frames", [])
    if len(frames) != clip.num_frames:
        raise ValueError(
            f"{path}: {len(frames)} frames do not match {clip.num_frames}"
        )
    if abs(float(document.get("fps", 0.0)) - clip.fps) > 1.0e-6:
        raise ValueError(f"{path}: FPS does not match source clip")
    return frames


def _part_animated_frames(bank, clip, part, info, frames):
    if bank.hierarchy is None:
        raise ValueError("ABIN has no hierarchy")
    base = bank.hierarchy.parts[part.table_index].sqt_offset
    result = []
    for frame_index, frame in enumerate(frames):
        animated = []
        flag_cursor = 0
        for channel_index, channel in enumerate(info.channels):
            attribute = CHANNEL_ATTRIBUTES[channel_index]
            total = channel.num_ent + channel.num_const
            for local_bone in range(total):
                is_const = (
                    info.is_const[flag_cursor]
                    if flag_cursor < len(info.is_const)
                    else int(local_bone >= channel.num_ent)
                )
                flag_cursor += 1
                if is_const:
                    continue
                bone_index = base + local_bone
                try:
                    values = frame[str(bone_index)][attribute]
                except KeyError as error:
                    raise ValueError(
                        f"frame {frame_index} lacks bone {bone_index} "
                        f"{attribute} required by part {part.table_index}"
                    ) from error
                animated.extend(float(value) for value in values[: channel.size])
        if len(animated) != info.frame_offset:
            raise RuntimeError(
                f"part {part.table_index} produced {len(animated)} animated "
                f"scalars; expected {info.frame_offset}"
            )
        result.append(animated)
    return result


def _encode_part(
    output: bytearray,
    source: bytes,
    bank,
    clip,
    part,
    frames,
    quantization_tolerance: float,
):
    decoder = VBRPartDecoder(source, part)
    info = decoder._ensure()
    if info.frame_offset == 0:
        return {
            "part": part.table_index,
            "animated_scalar_entries": 0,
            "blocks": [],
        }

    animated_frames = _part_animated_frames(
        bank,
        clip,
        part,
        info,
        frames,
    )
    block_candidates = []
    selected_candidates = []
    block_reports = []
    block_count = (clip.num_frames + 7) // 8

    for block_index in range(block_count):
        original_quant_indices = [
            decoder._channel_index(info, block_index, channel_index)
            for channel_index in range(info.num_channels)
        ]
        channel_candidates = []
        channel_selection = []
        first_frame = block_index * 8
        available = min(8, clip.num_frames - first_frame)
        for channel_index, channel in enumerate(info.channels):
            start = info.block_starts[channel_index]
            end = info.block_ends[channel_index]
            if start == end:
                channel_candidates.append([
                    (
                        original_quant_indices[channel_index],
                        {},
                        0.0,
                        (0, 0.0),
                    )
                ])
                channel_selection.append(0)
                continue
            channel_samples = {}
            for entry in range(start, end):
                values = [
                    animated_frames[first_frame + offset][entry]
                    for offset in range(available)
                ]
                if available < 8:
                    values.extend(
                        _native_scalar_block(
                            decoder,
                            info,
                            block_index,
                            channel_index,
                            entry,
                        )[available:]
                    )
                channel_samples[entry] = values

            original_rows = {
                entry: [
                    int(value)
                    for value in decoder._scratch_for_block(
                        info,
                        block_index,
                    )[entry * 8 : entry * 8 + 8]
                ]
                for entry in range(start, end)
            }
            unchanged_error = max(
                (
                    abs(
                        channel_samples[entry][offset]
                        - _native_scalar_block(
                            decoder,
                            info,
                            block_index,
                            channel_index,
                            entry,
                        )[offset]
                    )
                    for entry in range(start, end)
                    for offset in range(available)
                ),
                default=0.0,
            )
            if unchanged_error <= 1.0e-5:
                channel_candidates.append([
                    (
                        original_quant_indices[channel_index],
                        original_rows,
                        unchanged_error,
                        (0, unchanged_error),
                    )
                ])
                channel_selection.append(0)
                continue

            candidates = []
            # Search every table. Coarser tables reduce magnitudes but can
            # turn formerly-zero coefficients into non-zero selectors, so the
            # largest table index is not necessarily the smallest bitstream.
            for quant_index in range(256):
                candidate_rows = {}
                candidate_error = 0.0
                try:
                    for entry, values in channel_samples.items():
                        quantized = quantize_scalar_block(
                            values,
                            channel_min=channel.ch_min,
                            channel_max=channel.ch_max,
                            dct_min=info.dct_min,
                            dct_max=info.dct_max,
                            quant_table_index=quant_index,
                        )
                        candidate_rows[entry] = list(
                            quantized.coefficients
                        )
                        candidate_error = max(
                            candidate_error,
                            quantized.max_abs_error,
                        )
                except ValueError:
                    continue
                if candidate_error <= quantization_tolerance:
                    candidate_widths = {
                        entry: [
                            abs(value).bit_length()
                            for value in row
                        ]
                        for entry, row in candidate_rows.items()
                    }
                    selector_bits = sum(
                        int(width != 0)
                        for row in candidate_widths.values()
                        for width in row
                    )
                    magnitude_bits = sum(
                        width + 1
                        for entry, row in candidate_rows.items()
                        for value, width in zip(
                            row,
                            candidate_widths[entry],
                        )
                        if value != 0
                    )
                    score = (
                        (selector_bits + 7) // 8
                        + (magnitude_bits + 7) // 8,
                        candidate_error,
                    )
                    candidates.append((
                        quant_index,
                        candidate_rows,
                        candidate_error,
                        score,
                    ))
            if not candidates:
                raise ValueError(
                    f"{clip.header.name} part {part.table_index} block "
                    f"{block_index} channel {channel_index}: no quant table "
                    f"meets error tolerance {quantization_tolerance}"
                )
            original_position = next(
                (
                    index
                    for index, candidate in enumerate(candidates)
                    if candidate[0] == original_quant_indices[channel_index]
                ),
                None,
            )
            if original_position is None:
                original_position = min(
                    range(len(candidates)),
                    key=lambda index: candidates[index][3],
                )
            channel_candidates.append(candidates)
            channel_selection.append(original_position)
        block_candidates.append(channel_candidates)
        selected_candidates.append(channel_selection)
        block_reports.append({
            "index": block_index,
            "available_frames": available,
        })

    capacities = [
        info.frame_block_sz[block] - info.num_channels
        for block in range(block_count)
    ]

    def evaluate(selection):
        coefficients = []
        quant_indices = []
        errors = []
        for block_index in range(block_count):
            rows = [[0] * 8 for _ in range(info.frame_offset)]
            indices = [0] * info.num_channels
            block_error = 0.0
            for channel_index in range(info.num_channels):
                candidate = block_candidates[block_index][channel_index][
                    selection[block_index][channel_index]
                ]
                indices[channel_index] = candidate[0]
                block_error = max(block_error, candidate[2])
                for entry, row in candidate[1].items():
                    rows[entry] = row
            coefficients.append(rows)
            quant_indices.append(indices)
            errors.append(block_error)
        shared_widths = [
            tuple(
                max(
                    abs(block[entry][coefficient]).bit_length()
                    for block in coefficients
                )
                for coefficient in range(8)
            )
            for entry in range(info.frame_offset)
        ]
        packed_blocks = [
            pack_coefficient_block(rows, bit_widths=shared_widths)
            for rows in coefficients
        ]
        payload_sizes = [
            len(packed.compressed) - 8
            for packed in packed_blocks
        ]
        total_overflow = max(
            0,
            sum(payload_sizes) - sum(capacities),
        )
        objective = (
            total_overflow,
            total_overflow,
            sum(payload_sizes),
            max(errors, default=0.0),
        )
        return (
            objective,
            coefficients,
            quant_indices,
            errors,
            shared_widths,
            packed_blocks,
            payload_sizes,
        )

    evaluated = evaluate(selected_candidates)
    # Retail quant choices are the stable starting point. If edited values no
    # longer fit, coordinate-search alternate per-block/channel tables while
    # accounting for the control widths shared by every block in this part.
    for _ in range(block_count * info.num_channels):
        if evaluated[0][0] == 0:
            break
        best = evaluated
        best_selection = None
        for block_index in range(block_count):
            for channel_index in range(info.num_channels):
                current = selected_candidates[block_index][channel_index]
                for candidate_index in range(
                    len(block_candidates[block_index][channel_index])
                ):
                    if candidate_index == current:
                        continue
                    trial = [list(row) for row in selected_candidates]
                    trial[block_index][channel_index] = candidate_index
                    trial_evaluated = evaluate(trial)
                    if trial_evaluated[0] < best[0]:
                        best = trial_evaluated
                        best_selection = trial
        if best_selection is None:
            break
        selected_candidates = best_selection
        evaluated = best

    (
        objective,
        block_coefficients,
        block_quant_indices,
        block_errors,
        widths,
        packed_blocks,
        payload_sizes,
    ) = evaluated
    if objective[0] != 0:
        raise ValueError(
            f"{clip.header.name} part {part.table_index}: no in-place quant "
            f"selection fits preserved total payload allocation; "
            f"payload={sum(payload_sizes)}, capacity={sum(capacities)}"
        )

    new_block_sizes = [
        payload_size + info.num_channels
        for payload_size in payload_sizes
    ]
    unallocated = sum(info.frame_block_sz) - sum(new_block_sizes)
    new_block_sizes[-1] += unallocated
    for block_index, block_size in enumerate(new_block_sizes):
        offset = info.frame_block_sz_off + block_index * 2
        output[offset : offset + 2] = block_size.to_bytes(2, "big")

    controls = bytearray()
    for row in widths:
        word = sum(width << (index * 4) for index, width in enumerate(row))
        controls.extend(word.to_bytes(4, "big"))
    control_offset = info.comp_data_off + info.num_bits_off
    output[control_offset : control_offset + len(controls)] = controls

    stream = info.comp_data_off + info.mem_hdr_size
    for block_index, rows in enumerate(block_coefficients):
        block_size = new_block_sizes[block_index]
        payload_capacity = block_size - info.num_channels
        packed = packed_blocks[block_index]
        # Guard bytes are needed only for standalone decoder tests. In an ABIN,
        # the fixed block allocation and following data provide safe lookahead.
        payload = packed.compressed[:-8]
        payload_offset = stream + info.num_channels
        output[stream : stream + info.num_channels] = bytes(
            block_quant_indices[block_index]
        )
        output[payload_offset : payload_offset + payload_capacity] = (
            payload + b"\x00" * (payload_capacity - len(payload))
        )
        block_reports[block_index].update({
            "max_quantization_error": block_errors[block_index],
            "payload_bytes": len(payload),
            "payload_capacity": payload_capacity,
            "selector_bits": packed.selector_bit_count,
            "magnitude_bits": packed.magnitude_bit_count,
            "quant_table_indices": block_quant_indices[block_index],
        })
        stream += block_size

    return {
        "part": part.table_index,
        "animated_scalar_entries": info.frame_offset,
        "blocks": block_reports,
    }


def _maximum_frame_error(data: bytes, bank: AbinFile, clip, frames):
    decoders = {}
    maximum = 0.0
    worst = None
    for frame_index, expected_frame in enumerate(frames):
        actual_frame = decode_clip_frame(
            data,
            clip,
            decoders,
            frame_index,
            bank.hierarchy,
        )
        for bone_index, actual in actual_frame.items():
            expected = expected_frame[str(bone_index)]
            for attribute in CHANNEL_ATTRIBUTES:
                for component, (left, right) in enumerate(
                    zip(getattr(actual, attribute), expected[attribute])
                ):
                    error = abs(float(left) - float(right))
                    if error > maximum:
                        maximum = error
                        worst = {
                            "frame": frame_index,
                            "bone": bone_index,
                            "attribute": attribute,
                            "component": component,
                            "decoded": float(left),
                            "requested": float(right),
                        }
    return maximum, worst


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--target", required=True)
    parser.add_argument("--frames-json", required=True, type=Path)
    parser.add_argument("--output-name")
    parser.add_argument("--report", type=Path)
    parser.add_argument("--verify-tolerance", type=float, default=0.005)
    parser.add_argument("--quantization-tolerance", type=float, default=0.001)
    parser.add_argument(
        "--no-auto-expand",
        action="store_true",
        help="Fail instead of expanding a native-VBR clip on payload overflow.",
    )
    parser.add_argument(
        "--expansion-step",
        type=int,
        default=512,
        help="Native-VBR bytes added to each part per overflow retry.",
    )
    parser.add_argument(
        "--max-expansion-per-part",
        type=int,
        default=2048,
    )
    parser.add_argument(
        "--max-quantization-tolerance",
        type=float,
        default=0.002,
        help=(
            "Maximum adaptive tolerance used when no native VBR quant table "
            "can represent an edited channel at the initial tolerance."
        ),
    )
    args = parser.parse_args()

    source = args.input.read_bytes()
    initial_bank = AbinFile(source)
    initial_clip = _find_one(initial_bank, args.target)
    if not _is_vbr(initial_clip.header):
        raise ValueError(f"{initial_clip.header.name} is not VBR")
    frames = _load_frames(args.frames_json, initial_clip)
    if args.expansion_step <= 0 or args.expansion_step % 16:
        raise ValueError("--expansion-step must be a positive multiple of 16")
    if args.max_expansion_per_part < 0:
        raise ValueError("--max-expansion-per-part cannot be negative")
    if args.max_quantization_tolerance < args.quantization_tolerance:
        raise ValueError(
            "--max-quantization-tolerance cannot be below "
            "--quantization-tolerance"
        )

    working_source = source
    quantization_tolerance = args.quantization_tolerance
    expansion_per_part = 0
    attempts = []
    while True:
        bank = AbinFile(working_source)
        clip = _find_one(bank, args.target)
        output = bytearray(working_source)
        try:
            part_reports = [
                _encode_part(
                    output,
                    working_source,
                    bank,
                    clip,
                    part,
                    frames,
                    quantization_tolerance,
                )
                for part in clip.parts
            ]
            break
        except ValueError as error:
            message = str(error)
            attempts.append(
                {
                    "quantization_tolerance": quantization_tolerance,
                    "expansion_per_part": expansion_per_part,
                    "failure": message,
                }
            )
            if (
                "no quant table meets error tolerance" in message
                and quantization_tolerance
                < args.max_quantization_tolerance
            ):
                quantization_tolerance = min(
                    args.max_quantization_tolerance,
                    quantization_tolerance * 1.5,
                )
                continue
            can_expand = (
                not args.no_auto_expand
                and "no in-place quant selection fits" in message
                and expansion_per_part + args.expansion_step
                <= args.max_expansion_per_part
            )
            if can_expand:
                replacement, _ = rebuild_expanded_vbr_clip(
                    working_source,
                    clip,
                    args.expansion_step,
                )
                working_source = replace_clip_block(
                    working_source,
                    clip,
                    replacement,
                )
                expansion_per_part += args.expansion_step
                continue
            raise

    output_name = (args.output_name or clip.header.name).upper()
    output[clip.header.offset + 0x10 : clip.header.offset + 0x28] = (
        encode_fast_string36(output_name)
    )
    encoded = bytes(output)
    verified_bank = AbinFile(encoded)
    verified_clip = _find_one(verified_bank, output_name)
    maximum_error, worst = _maximum_frame_error(
        encoded,
        verified_bank,
        verified_clip,
        frames,
    )
    report = {
        "schema": "skate3-vbr-replacement-v2",
        "input": str(args.input.resolve()),
        "input_sha256": hashlib.sha256(source).hexdigest().upper(),
        "output": str(args.output.resolve()),
        "output_sha256": hashlib.sha256(encoded).hexdigest().upper(),
        "target": initial_clip.header.name,
        "output_name": output_name,
        "frames": clip.num_frames,
        "codec": "VBR",
        "auto_expand": not args.no_auto_expand,
        "expansion_per_part": expansion_per_part,
        "initial_quantization_tolerance": args.quantization_tolerance,
        "selected_quantization_tolerance": quantization_tolerance,
        "attempts": attempts,
        "parts": part_reports,
        "maximum_sqt_component_error": maximum_error,
        "worst": worst,
        "verify_tolerance": args.verify_tolerance,
        "passed": maximum_error <= args.verify_tolerance,
    }
    if not report["passed"]:
        raise ValueError(
            f"decoded output error {maximum_error:.9g} exceeds tolerance "
            f"{args.verify_tolerance:.9g}; worst={worst}"
        )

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
