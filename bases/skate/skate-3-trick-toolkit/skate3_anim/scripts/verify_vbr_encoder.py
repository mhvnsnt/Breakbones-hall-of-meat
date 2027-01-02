#!/usr/bin/env python3
"""Differentially verify the VBR encoder against coefficients from an ABIN.

This is a local research tool.  It does not emit copyrighted animation data;
its JSON report contains only aggregate counts, errors, and source hashes.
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
    _is_vbr,
    _vbr_decode_block,
)
from vbr_encoder import pack_coefficient_block, quantize_scalar_block  # noqa: E402


def _control_widths(data: bytes, offset: int, entry_count: int):
    result = []
    for entry in range(entry_count):
        word = int.from_bytes(data[offset + entry * 4 : offset + entry * 4 + 4], "big")
        result.append(tuple((word >> (coefficient * 4)) & 0xF for coefficient in range(8)))
    return result


def _forward_samples(info, quant_index: int, coefficients):
    scale = max(abs(info.dct_min), abs(info.dct_max))
    quant = [
        initial * scale * scale + scale * (1.0 / 32768.0)
        for initial in _INITIAL_QUANT_TABLES[quant_index]
    ]
    return [
        sum(
            coefficients[coefficient]
            * quant[coefficient]
            * _IDCT_COEF_TABLE[frame][coefficient]
            for coefficient in range(8)
        )
        for frame in range(8)
    ]


def verify(path: Path) -> dict:
    data = path.read_bytes()
    bank = AbinFile(data)
    report = {
        "schema": "skate3-vbr-encoder-differential-v1",
        "source": str(path.resolve()),
        "source_bytes": len(data),
        "source_sha256": hashlib.sha256(data).hexdigest().upper(),
        "clips": [],
        "totals": {
            "parts": 0,
            "blocks": 0,
            "scalar_entries": 0,
            "coefficients": 0,
            "coefficient_mismatches": 0,
            "packed_decode_mismatches": 0,
            "max_reconstruction_error": 0.0,
        },
    }

    for clip in bank.clips:
        if not _is_vbr(clip.header):
            continue
        clip_report = {
            "name": clip.header.name,
            "frames": clip.num_frames,
            "parts": [],
        }
        for part_index, part in enumerate(clip.parts):
            decoder = VBRPartDecoder(data, part)
            info = decoder._ensure()
            part_report = {
                "index": part_index,
                "channels": info.num_channels,
                "animated_scalar_entries": info.frame_offset,
                "blocks": [],
            }
            report["totals"]["parts"] += 1
            widths = _control_widths(
                data,
                info.comp_data_off + info.num_bits_off,
                info.frame_offset,
            )

            for block_index in range((clip.num_frames + 7) // 8):
                original = decoder._scratch_for_block(info, block_index)
                recovered = [[0] * 8 for _ in range(info.frame_offset)]
                block_max_error = 0.0

                for channel_index, channel in enumerate(info.channels):
                    start = info.block_starts[channel_index]
                    end = info.block_ends[channel_index]
                    if start == end:
                        continue
                    quant_index = decoder._channel_index(
                        info,
                        block_index,
                        channel_index,
                    )
                    for entry in range(start, end):
                        original_row = original[entry * 8 : entry * 8 + 8]
                        normalized = _forward_samples(
                            info,
                            quant_index,
                            original_row,
                        )
                        physical = [
                            (value + 0.5) * (channel.ch_max - channel.ch_min)
                            + channel.ch_min
                            for value in normalized
                        ]
                        quantized = quantize_scalar_block(
                            physical,
                            channel_min=channel.ch_min,
                            channel_max=channel.ch_max,
                            dct_min=info.dct_min,
                            dct_max=info.dct_max,
                            quant_table_index=quant_index,
                        )
                        recovered[entry] = list(quantized.coefficients)
                        block_max_error = max(
                            block_max_error,
                            quantized.max_abs_error,
                        )

                coefficient_mismatches = sum(
                    int(float(recovered[entry][coefficient])
                        != original[entry * 8 + coefficient])
                    for entry in range(info.frame_offset)
                    for coefficient in range(8)
                )
                packed = pack_coefficient_block(recovered, bit_widths=widths)
                combined = packed.compressed + packed.controls
                decoded = _vbr_decode_block(
                    combined,
                    0,
                    len(packed.compressed),
                    info.frame_offset,
                )
                packed_mismatches = sum(
                    int(actual != expected)
                    for actual, expected in zip(decoded, original)
                )
                block_report = {
                    "index": block_index,
                    "scalar_entries": info.frame_offset,
                    "coefficients": info.frame_offset * 8,
                    "coefficient_mismatches": coefficient_mismatches,
                    "packed_decode_mismatches": packed_mismatches,
                    "max_reconstruction_error": block_max_error,
                    "selector_bits": packed.selector_bit_count,
                    "magnitude_bits": packed.magnitude_bit_count,
                }
                part_report["blocks"].append(block_report)

                totals = report["totals"]
                totals["blocks"] += 1
                totals["scalar_entries"] += info.frame_offset
                totals["coefficients"] += info.frame_offset * 8
                totals["coefficient_mismatches"] += coefficient_mismatches
                totals["packed_decode_mismatches"] += packed_mismatches
                totals["max_reconstruction_error"] = max(
                    totals["max_reconstruction_error"],
                    block_max_error,
                )

            clip_report["parts"].append(part_report)
        report["clips"].append(clip_report)

    totals = report["totals"]
    report["passed"] = (
        totals["blocks"] > 0
        and totals["coefficient_mismatches"] == 0
        and totals["packed_decode_mismatches"] == 0
    )
    return report


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("input", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()

    report = verify(args.input)
    encoded = json.dumps(report, indent=2)
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(encoded + "\n", encoding="utf-8")
    print(encoded)
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
