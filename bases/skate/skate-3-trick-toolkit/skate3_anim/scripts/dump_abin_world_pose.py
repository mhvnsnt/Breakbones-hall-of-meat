"""Dump viewer-equivalent ABIN world matrices for selected clip channels."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import blender_rx2_abin_export as EXPORT


def parse_args():
    argv = sys.argv
    argv = argv[argv.index("--") + 1 :] if "--" in argv else []
    parser = argparse.ArgumentParser()
    parser.add_argument("--abin", required=True)
    parser.add_argument("--rx2", required=True)
    parser.add_argument("--clip", required=True)
    parser.add_argument("--channel", type=int, action="append", required=True)
    parser.add_argument("--output", required=True)
    return parser.parse_args(argv)


def main():
    args = parse_args()
    source = EXPORT.AnimSource(str(Path(args.abin).resolve()))
    skeleton = EXPORT.SkeletonSet(str(Path(args.rx2).resolve()))
    matches = [
        (index, clip)
        for index, clip in enumerate(source.clips)
        if clip.header.name == args.clip
    ]
    if len(matches) != 1:
        raise RuntimeError(
            f"Expected one clip {args.clip!r}, found {len(matches)}"
        )
    clip_index, clip = matches[0]
    frames = []
    for frame_index in range(clip.num_frames):
        world = EXPORT.compute_world_pose(
            source, skeleton, clip_index, frame_index
        )
        frames.append(
            {
                str(channel): [
                    float(value)
                    for value in world[channel].reshape(-1)
                ]
                for channel in args.channel
                if channel in world
            }
        )
    output = {
        "format": "skate3-abin-world-matrices-v1",
        "clip": args.clip,
        "fps": float(clip.fps),
        "frames": frames,
    }
    output_path = Path(args.output).resolve()
    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_text(
        json.dumps(output, indent=2) + "\n", encoding="utf-8"
    )
    print(json.dumps({"output": str(output_path), "frames": len(frames)}))


if __name__ == "__main__":
    main()
