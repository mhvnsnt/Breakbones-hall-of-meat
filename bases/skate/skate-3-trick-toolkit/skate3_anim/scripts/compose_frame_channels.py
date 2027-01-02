"""Copy selected animation channels from one frame document into another.

The base document supplies the proven animation contract. Only explicitly
selected channels are overlaid from the edited Blender export.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser()
    parser.add_argument("--base", required=True, type=Path)
    parser.add_argument("--overlay", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--channel", required=True, action="append", type=int)
    return parser.parse_args()


def main() -> None:
    args = parse_args()
    base = json.loads(args.base.read_text(encoding="utf-8"))
    overlay = json.loads(args.overlay.read_text(encoding="utf-8"))
    base_frames = base["frames"]
    overlay_frames = overlay["frames"]
    if len(base_frames) != len(overlay_frames):
        raise RuntimeError(
            f"Frame count mismatch: {len(base_frames)} != "
            f"{len(overlay_frames)}"
        )
    if float(base["fps"]) != float(overlay["fps"]):
        raise RuntimeError(f"FPS mismatch: {base['fps']} != {overlay['fps']}")

    channels = sorted(set(args.channel))
    for frame_index, (base_frame, overlay_frame) in enumerate(
        zip(base_frames, overlay_frames)
    ):
        for channel in channels:
            key = str(channel)
            if key not in base_frame or key not in overlay_frame:
                raise RuntimeError(
                    f"Frame {frame_index} does not contain channel {channel}"
                )
            base_frame[key] = overlay_frame[key]

    base["composition"] = {
        "base": str(args.base),
        "overlay": str(args.overlay),
        "overlay_channels": channels,
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(
        json.dumps(base, indent=2) + "\n", encoding="utf-8"
    )
    print(
        f"Wrote {args.output}: {len(base_frames)} frames, "
        f"overlaid channels {channels}"
    )


if __name__ == "__main__":
    main()
