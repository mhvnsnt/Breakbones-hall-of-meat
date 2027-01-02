"""Differential analysis for compact OnBoard board/attachment channels.

The report keeps decoded clip deltas separate from pose-composed locals and
hierarchy world matrices.  That distinction is important for channels 32/33:
their RIG_TPOSE records are non-identity even though they are board-parented
runtime IK targets in the compact 36-channel hierarchy.
"""

from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
import sys
from typing import Iterable

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent / "sk8anims"))
import abin_importer as ABIN
from onboard_target_compensation import preserve_child_world_delta


TRACKS = (25, 32, 33, 34, 35)
TRACK_NAMES = {
    25: "SKATEBOARD_ROOT",
    32: "RIGHTTOEBASE_REPARENTED",
    33: "LEFTTOEBASE_REPARENTED",
    34: "RIGHTHAND_REPARENTED",
    35: "LEFTHAND_REPARENTED",
}


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser()
    parser.add_argument("--source-abin", required=True)
    parser.add_argument("--source-clip", required=True)
    parser.add_argument(
        "--frames",
        action="append",
        default=[],
        metavar="LABEL=PATH",
        help="Exporter SQT JSON to compare; repeat as needed.",
    )
    parser.add_argument(
        "--decoded-abin",
        action="append",
        default=[],
        metavar="LABEL=PATH:CLIP",
        help="Re-decoded ABIN clip to compare; repeat as needed.",
    )
    parser.add_argument("--output")
    parser.add_argument(
        "--summary-only",
        action="store_true",
        help="Omit per-frame records from the emitted JSON.",
    )
    return parser.parse_args()


def quat_matrix(sqt: dict | ABIN.SQT) -> np.ndarray:
    scale = sqt["scale"] if isinstance(sqt, dict) else sqt.scale
    quat = sqt["quat"] if isinstance(sqt, dict) else sqt.quat
    trans = sqt["trans"] if isinstance(sqt, dict) else sqt.trans
    x, y, z, w = (float(value) for value in quat)
    sx, sy, sz = (float(value) for value in scale)
    norm = math.sqrt(x * x + y * y + z * z + w * w)
    if norm < 1.0e-12:
        x = y = z = 0.0
        w = 1.0
    else:
        x, y, z, w = (
            x / norm,
            y / norm,
            z / norm,
            w / norm,
        )
    xx, yy, zz = x * x, y * y, z * z
    xy, xz, yz = x * y, x * z, y * z
    wx, wy, wz = w * x, w * y, w * z
    result = np.identity(4, dtype=np.float64)
    result[0, :3] = (
        (1.0 - 2.0 * (yy + zz)) * sx,
        (2.0 * (xy + wz)) * sx,
        (2.0 * (xz - wy)) * sx,
    )
    result[1, :3] = (
        (2.0 * (xy - wz)) * sy,
        (1.0 - 2.0 * (xx + zz)) * sy,
        (2.0 * (yz + wx)) * sy,
    )
    result[2, :3] = (
        (2.0 * (xz + wy)) * sz,
        (2.0 * (yz - wx)) * sz,
        (1.0 - 2.0 * (xx + yy)) * sz,
    )
    result[3, :3] = tuple(float(value) for value in trans)
    return result


def matrix_rotation(matrix: np.ndarray) -> np.ndarray:
    rotation = np.asarray(matrix[:3, :3], dtype=np.float64).copy()
    for row in range(3):
        length = np.linalg.norm(rotation[row])
        if length > 1.0e-12:
            rotation[row] /= length
    u, _, vh = np.linalg.svd(rotation)
    rotation = u @ vh
    if np.linalg.det(rotation) < 0.0:
        u[:, -1] *= -1.0
        rotation = u @ vh
    return rotation


def rotation_error_degrees(left: np.ndarray, right: np.ndarray) -> float:
    relative = matrix_rotation(left) @ matrix_rotation(right).T
    cosine = min(1.0, max(-1.0, (np.trace(relative) - 1.0) * 0.5))
    return math.degrees(math.acos(cosine))


def matrix_metrics(reference: np.ndarray, actual: np.ndarray) -> dict:
    return {
        "max_abs": float(np.max(np.abs(reference - actual))),
        "frobenius": float(np.linalg.norm(reference - actual)),
        "rotation_degrees": rotation_error_degrees(reference, actual),
        "translation": float(
            np.linalg.norm(reference[3, :3] - actual[3, :3])
        ),
    }


def sqt_document(sqt: ABIN.SQT) -> dict:
    return {
        "scale": [float(value) for value in sqt.scale],
        "quat": [float(value) for value in sqt.quat],
        "trans": [float(value) for value in sqt.trans],
    }


def load_abin(path: Path, clip_name: str) -> tuple[list[int], dict, list]:
    data = path.read_bytes()
    abin = ABIN.AbinFile(data)
    hierarchy = abin.hierarchy
    if hierarchy is None:
        raise RuntimeError(f"{path}: no hierarchy")
    matches = [clip for clip in abin.clips if clip.header.name == clip_name]
    if len(matches) != 1:
        raise RuntimeError(
            f"{path}: expected one {clip_name!r} clip, found {len(matches)}"
        )
    poses = [pose for pose in abin.poses if pose.header.name == "RIG_TPOSE"]
    reference = (
        ABIN.decode_pose_frame(data, poses[0], hierarchy) if poses else {}
    )
    clip = matches[0]
    decoders = {}
    frames = [
        {
            str(index): sqt_document(sqt)
            for index, sqt in ABIN.decode_clip_frame(
                data, clip, decoders, frame, hierarchy
            ).items()
        }
        for frame in range(clip.num_frames)
    ]
    return list(hierarchy.parents), {
        str(index): sqt_document(sqt) for index, sqt in reference.items()
    }, frames


def load_frames(path: Path) -> list:
    document = json.loads(path.read_text(encoding="utf-8"))
    frames = document.get("frames")
    if not isinstance(frames, list):
        raise RuntimeError(f"{path}: missing frames array")
    return frames


def parse_label_path(value: str) -> tuple[str, Path]:
    label, separator, path = value.partition("=")
    if not separator or not label or not path:
        raise RuntimeError(f"Expected LABEL=PATH, got {value!r}")
    return label, Path(path).resolve()


def parse_abin_variant(value: str) -> tuple[str, Path, str]:
    label, path_value = parse_label_path(value)
    path_text, separator, clip = str(path_value).rpartition(":")
    if not separator or not clip:
        raise RuntimeError(f"Expected LABEL=PATH:CLIP, got {value!r}")
    return label, Path(path_text).resolve(), clip


def composed_matrices(
    frame: dict, reference: dict, parents: list[int]
) -> tuple[dict[int, np.ndarray], dict[int, np.ndarray], dict[int, np.ndarray]]:
    deltas = {
        int(index): quat_matrix(sqt) for index, sqt in frame.items()
    }
    posed = {}
    world = {}
    for index in range(len(parents)):
        delta = deltas.get(index, np.identity(4, dtype=np.float64))
        rest = (
            quat_matrix(reference[str(index)])
            if str(index) in reference
            else np.identity(4, dtype=np.float64)
        )
        posed[index] = delta @ rest
        parent = parents[index]
        world[index] = (
            posed[index] @ world[parent]
            if parent >= 0
            else posed[index].copy()
        )
    return deltas, posed, world


def maximum(metrics: Iterable[dict], key: str) -> float:
    return max((float(metric[key]) for metric in metrics), default=0.0)


def compare_variant(
    label: str,
    source_frames: list,
    variant_frames: list,
    reference: dict,
    parents: list[int],
    include_frames: bool,
) -> dict:
    if len(source_frames) != len(variant_frames):
        raise RuntimeError(
            f"{label}: {len(variant_frames)} frames, "
            f"source has {len(source_frames)}"
        )
    frame_records = []
    aggregate: dict[int, dict[str, list[dict]]] = {
        track: {
            "delta": [],
            "posed_local": [],
            "world": [],
            "pose_preserving_delta_expected": [],
        }
        for track in TRACKS
    }
    for frame_index, (source_frame, variant_frame) in enumerate(
        zip(source_frames, variant_frames)
    ):
        source_delta, source_posed, source_world = composed_matrices(
            source_frame, reference, parents
        )
        variant_delta, variant_posed, variant_world = composed_matrices(
            variant_frame, reference, parents
        )
        tracks = {}
        for track in TRACKS:
            metrics = {
                "delta": matrix_metrics(
                    source_delta[track], variant_delta[track]
                ),
                "posed_local": matrix_metrics(
                    source_posed[track], variant_posed[track]
                ),
                "world": matrix_metrics(
                    source_world[track], variant_world[track]
                ),
            }
            if track != 25:
                target_reference = (
                    quat_matrix(reference[str(track)])
                    if str(track) in reference
                    else np.identity(4, dtype=np.float64)
                )
                expected_delta = preserve_child_world_delta(
                    source_delta[track],
                    target_reference,
                    source_delta[25],
                    variant_delta[25],
                )
                metrics["pose_preserving_delta_expected"] = matrix_metrics(
                    expected_delta, variant_delta[track]
                )
            else:
                metrics["pose_preserving_delta_expected"] = matrix_metrics(
                    source_delta[track], variant_delta[track]
                )
            tracks[str(track)] = metrics
            for level, values in metrics.items():
                aggregate[track][level].append(values)
        if include_frames:
            frame_records.append({"frame": frame_index, "tracks": tracks})

    summary = {}
    for track, levels in aggregate.items():
        track_summary = {"name": TRACK_NAMES[track]}
        track_summary.update(
            {
                level: {
                key: maximum(metrics, key)
                for key in (
                    "max_abs",
                    "frobenius",
                    "rotation_degrees",
                    "translation",
                )
            }
            for level, metrics in levels.items()
            }
        )
        summary[str(track)] = track_summary
    result = {"label": label, "frames": len(variant_frames), "summary": summary}
    if include_frames:
        result["per_frame"] = frame_records
    return result


def main() -> None:
    args = parse_args()
    source_path = Path(args.source_abin).resolve()
    parents, reference, source_frames = load_abin(
        source_path, args.source_clip
    )
    variants = []
    for value in args.frames:
        label, path = parse_label_path(value)
        variants.append((label, str(path), load_frames(path)))
    for value in args.decoded_abin:
        label, path, clip = parse_abin_variant(value)
        variant_parents, _, frames = load_abin(path, clip)
        if variant_parents != parents:
            raise RuntimeError(f"{label}: hierarchy differs from source")
        variants.append((label, f"{path}:{clip}", frames))
    if not variants:
        raise RuntimeError("At least one --frames or --decoded-abin is required")

    report = {
        "schema": "skate3-onboard-target-roundtrip-analysis-v1",
        "source": {"abin": str(source_path), "clip": args.source_clip},
        "hierarchy": {
            str(track): {
                "name": TRACK_NAMES[track],
                "parent": parents[track],
                "reference_sqt": reference.get(str(track)),
                "reference_matrix": (
                    quat_matrix(reference[str(track)]).tolist()
                    if str(track) in reference
                    else None
                ),
            }
            for track in TRACKS
        },
        "composition": {
            "row_vector": True,
            "posed_local": "clip_delta * RIG_TPOSE_local",
            "world": "posed_local * parent_world",
        },
        "variants": [
            {
                "input": source,
                **compare_variant(
                    label,
                    source_frames,
                    frames,
                    reference,
                    parents,
                    not args.summary_only,
                ),
            }
            for label, source, frames in variants
        ],
    }
    text = json.dumps(report, indent=2) + "\n"
    if args.output:
        output = Path(args.output).resolve()
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_text(text, encoding="utf-8")
    print(text, end="")


if __name__ == "__main__":
    main()
