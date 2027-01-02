#!/usr/bin/env python3
"""Inventory and compare Skate 2/3 ABIN animation banks."""

from __future__ import annotations

import argparse
import csv
import json
import sys
from collections import Counter
from pathlib import Path


SCRIPT_DIR = Path(__file__).resolve().parent
IMPORTER_DIR = SCRIPT_DIR / "sk8anims"
sys.path.insert(0, str(IMPORTER_DIR))

from abin_importer import AbinFile, _is_raw, _is_vbr  # noqa: E402


def codec_name(clip) -> str:
    if _is_vbr(clip.header):
        return "VBR"
    if _is_raw(clip.header):
        return "RAW"
    return f"UNKNOWN_0x{clip.header.codec:08X}"


def load_bank(path: Path) -> tuple[AbinFile, list[dict]]:
    data = path.read_bytes()
    bank = AbinFile(data)
    rows = [
        {
            "index": index,
            "name": clip.header.name,
            "codec": codec_name(clip),
            "fps": clip.fps,
            "frames": clip.num_frames,
            "parts": len(clip.parts),
            "block_offset": clip.header.offset,
            "block_size": clip.header.size,
        }
        for index, clip in enumerate(bank.clips)
    ]
    return bank, rows


def bank_summary(path: Path, bank: AbinFile, rows: list[dict]) -> dict:
    hierarchy = bank.hierarchy
    codecs = Counter(row["codec"] for row in rows)
    duplicates = Counter(row["name"] for row in rows)
    return {
        "path": str(path),
        "bytes": path.stat().st_size,
        "clips": len(rows),
        "poses": len(bank.poses),
        "bones": hierarchy.num_bones if hierarchy else None,
        "parts": hierarchy.num_parts if hierarchy else None,
        "has_trajectory": hierarchy.has_traj if hierarchy else None,
        "codecs": dict(sorted(codecs.items())),
        "duplicate_clip_names": {
            name: count for name, count in sorted(duplicates.items()) if count > 1
        },
    }


def write_csv(path: Path, rows: list[dict]) -> None:
    with path.open("w", newline="", encoding="utf-8") as handle:
        writer = csv.DictWriter(handle, fieldnames=list(rows[0].keys()))
        writer.writeheader()
        writer.writerows(rows)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("skate2", type=Path)
    parser.add_argument("skate3", type=Path)
    parser.add_argument("--label", default="OnBoard")
    parser.add_argument("--output", type=Path, default=SCRIPT_DIR / "reports")
    args = parser.parse_args()

    args.output.mkdir(parents=True, exist_ok=True)
    skate2_bank, skate2_rows = load_bank(args.skate2)
    skate3_bank, skate3_rows = load_bank(args.skate3)

    label = args.label.lower()
    write_csv(args.output / f"skate2_{label}_clips.csv", skate2_rows)
    write_csv(args.output / f"skate3_{label}_clips.csv", skate3_rows)

    skate2_names = {row["name"] for row in skate2_rows}
    skate3_names = {row["name"] for row in skate3_rows}
    comparison = {
        "label": args.label,
        "skate2": bank_summary(args.skate2, skate2_bank, skate2_rows),
        "skate3": bank_summary(args.skate3, skate3_bank, skate3_rows),
        "shared_clip_names": len(skate2_names & skate3_names),
        "skate2_only_clip_names": len(skate2_names - skate3_names),
        "skate3_only_clip_names": len(skate3_names - skate2_names),
        "candidate_skate3_clips": [
            row
            for row in skate3_rows
            if any(
                term in row["name"].lower()
                for term in (
                    "recovery",
                    "unused",
                    "gesture",
                    "celebr",
                    "dance",
                    "special",
                    "hippy",
                )
            )
        ],
    }
    report_path = args.output / f"{label}_comparison.json"
    report_path.write_text(json.dumps(comparison, indent=2), encoding="utf-8")

    print(json.dumps(comparison, indent=2))
    print(f"\nWrote {report_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
