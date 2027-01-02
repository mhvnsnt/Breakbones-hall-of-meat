"""Export Blender actions back to Skate 3 SQT frame JSON.

This is the inverse of blender_rx2_abin_export.py's action bake. Channels that
the RX2 rig cannot map are preserved from the named source clip, so a Blender
round trip never destroys trajectory or unresolved auxiliary board channels.
"""

from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
import sys

import bpy
from mathutils import Matrix
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import blender_rx2_abin_export as EXPORT
from onboard_target_compensation import preserve_child_world_delta


# The compact 36-channel onboard hierarchy reuses slots 32/33 for the two
# board-parented foot targets, rather than the finger names occupying those
# indices in the full skater hierarchy. Native SkeletonIK blends the skater's
# toes toward these targets. When SKATEBOARD_ROOT is edited, preserving these
# channels locally incorrectly rotates their runtime targets with the board.
ONBOARD_REPARENTED_TARGETS = {
    32: "RIGHTTOEBASE_REPARENTED",
    33: "LEFTTOEBASE_REPARENTED",
}

# Blender's matrix round trip introduces sub-micro-unit noise even when the
# authored board channel is untouched. Recomputing the board-parented foot
# targets for that noise both weakens identity fidelity and can greatly
# increase the VBR payload. Only compensate when the board delta contains a
# material authored change.
BOARD_EDIT_MATRIX_TOLERANCE = 1.0e-5


def parse_args():
    argv = sys.argv
    argv = argv[argv.index("--") + 1 :] if "--" in argv else []
    parser = argparse.ArgumentParser()
    parser.add_argument("--reference-abin", required=True)
    parser.add_argument("--rx2", required=True)
    parser.add_argument("--armature", default="Skate3_RX2_Rig")
    parser.add_argument("--action", required=True, action="append")
    parser.add_argument("--source-clip", required=True, action="append")
    parser.add_argument("--output", required=True, action="append")
    parser.add_argument(
        "--board-channel-only",
        action="store_true",
        help=(
            "Export only SKATEBOARD_ROOT from Blender and preserve every "
            "other source channel exactly, including auxiliary onboard "
            "targets."
        ),
    )
    parser.add_argument(
        "--board-with-foot-targets",
        action="store_true",
        help=(
            "Export only SKATEBOARD_ROOT from Blender and compensate the "
            "verified board-parented foot targets 32/33. Every other source "
            "channel is preserved exactly."
        ),
    )
    parser.add_argument(
        "--continuous-quaternion-bone",
        action="append",
        default=[],
        help=(
            "Keep the recovered quaternion sign continuous between frames "
            "and across the listed actions for this bone. Repeat as needed."
        ),
    )
    parser.add_argument(
        "--include-bone",
        action="append",
        default=[],
        help=(
            "Also export this Blender pose bone when using a restricted "
            "board export mode. Repeat for complete edited parent/child "
            "chains. Other channels remain byte-for-byte source values."
        ),
    )
    args = parser.parse_args(argv)
    if not (
        len(args.action) == len(args.source_clip) == len(args.output)
    ):
        raise RuntimeError(
            "--action, --source-clip, and --output counts must match"
        )
    if args.board_channel_only and args.board_with_foot_targets:
        raise RuntimeError(
            "--board-channel-only and --board-with-foot-targets are "
            "mutually exclusive"
        )
    if args.include_bone and not (
        args.board_channel_only or args.board_with_foot_targets
    ):
        raise RuntimeError(
            "--include-bone requires --board-channel-only or "
            "--board-with-foot-targets"
        )
    return args


def blender_to_source_row(matrix):
    source_column = (
        EXPORT.BLENDER_TO_SOURCE @ matrix @ EXPORT.SOURCE_TO_BLENDER
    )
    return np.asarray(source_column, dtype=np.float64).T


def sqt_document(scale, quat, trans):
    return {
        "scale": [float(value) for value in scale],
        "quat": [float(value) for value in quat],
        "trans": [float(value) for value in trans],
    }


def max_sqt_error(expected, actual):
    error = 0.0
    for key in ("scale", "quat", "trans"):
        error = max(
            error,
            *(
                abs(float(left) - float(right))
                for left, right in zip(expected[key], actual[key])
            ),
        )
    return error


def main():
    args = parse_args()
    source = EXPORT.AnimSource(str(Path(args.reference_abin).resolve()))
    skeleton = EXPORT.SkeletonSet(str(Path(args.rx2).resolve()))
    armature = bpy.data.objects.get(args.armature)
    if armature is None or armature.type != "ARMATURE":
        raise RuntimeError(f"Armature {args.armature!r} was not found")

    bind = skeleton.local_bind_matrices(
        source.parents, EXPORT.ABIN.BONE_NAMES
    )
    mapped = {
        index
        for index, name in enumerate(
            EXPORT.ABIN.BONE_NAMES[: len(source.parents)]
        )
        if name in armature.pose.bones
    }
    if args.board_channel_only or args.board_with_foot_targets:
        selected_names = {"SKATEBOARD_ROOT", *args.include_bone}
        unknown_names = selected_names - set(EXPORT.ABIN.BONE_NAMES)
        if unknown_names:
            raise RuntimeError(
                "Unknown ABIN bone names requested with --include-bone: "
                + ", ".join(sorted(unknown_names))
            )
        missing_names = selected_names - set(armature.pose.bones.keys())
        if missing_names:
            raise RuntimeError(
                "Requested bones are absent from the Blender armature: "
                + ", ".join(sorted(missing_names))
            )
        mapped = {
            index
            for index in mapped
            if EXPORT.ABIN.BONE_NAMES[index] in selected_names
        }
    if not mapped:
        raise RuntimeError("No ABIN channels map to Blender pose bones")

    armature.animation_data_create()
    tracks = list(armature.animation_data.nla_tracks)
    old_mute = [track.mute for track in tracks]
    for track in tracks:
        track.mute = True

    reports = []
    continuous_bones = set(args.continuous_quaternion_bone)
    previous_continuous_quaternions = {}
    try:
        for action_name, clip_name, output_name in zip(
            args.action, args.source_clip, args.output
        ):
            action = bpy.data.actions.get(action_name)
            if action is None:
                raise RuntimeError(f"Action {action_name!r} was not found")
            matches = [
                (index, clip)
                for index, clip in enumerate(source.clips)
                if clip.header.name == clip_name
            ]
            if len(matches) != 1:
                raise RuntimeError(
                    f"Expected one source clip {clip_name!r}, "
                    f"found {len(matches)}"
                )
            clip_index, clip = matches[0]
            armature.animation_data.action = action

            frames = []
            max_error = 0.0
            worst = None
            compensated_channels = set()
            max_compensation_world_error = 0.0
            max_compensation_decompose_error = 0.0
            max_mapped_decompose_error = 0.0
            for frame_index in range(clip.num_frames):
                bpy.context.scene.frame_set(frame_index + 1)
                bpy.context.view_layer.update()
                source_frame = source.frame(clip_index, frame_index)
                output_frame = {
                    str(index): sqt_document(
                        sqt.scale, sqt.quat, sqt.trans
                    )
                    for index, sqt in source_frame.items()
                }
                world = {
                    index: blender_to_source_row(
                        armature.pose.bones[
                            EXPORT.ABIN.BONE_NAMES[index]
                        ].matrix
                    )
                    for index in mapped
                }
                source_world = EXPORT.compute_world_pose(
                    source, skeleton, clip_index, frame_index
                )
                recovered_deltas = {}

                for index in sorted(mapped):
                    local = world[index]
                    parent = source.parents[index]
                    if parent in world:
                        local = local @ np.linalg.inv(world[parent])
                    elif parent in source_world:
                        # TRAJECTORY is not represented by an RX2 edit bone,
                        # but HIPS and SKATEBOARD_ROOT are parented to it.
                        # Preserve that source channel when recovering their
                        # local matrices.
                        local = local @ np.linalg.inv(
                            source_world[parent]
                        )

                    bind_local = bind.get(index)
                    reference = source.ref_pose.get(index)
                    if reference is not None:
                        base = EXPORT.quat_matrix(
                            reference.quat, reference.scale
                        )
                        base[3, :3] = (
                            bind_local[3, :3]
                            if bind_local is not None
                            else np.zeros(3, dtype=np.float64)
                        )
                    elif bind_local is not None:
                        base = bind_local.copy()
                    else:
                        continue

                    delta = local @ np.linalg.inv(base)
                    _location, rotation, scale = Matrix(
                        delta.T.tolist()
                    ).decompose()
                    quat = [
                        float(rotation.x),
                        float(rotation.y),
                        float(rotation.z),
                        float(rotation.w),
                    ]
                    expected = source_frame.get(index)
                    if expected is not None:
                        expected_norm = math.sqrt(
                            sum(value * value for value in expected.quat)
                        )
                        recovered_norm = math.sqrt(
                            sum(value * value for value in quat)
                        )
                        if expected_norm > 1e-8 and recovered_norm > 1e-8:
                            quat = [
                                value * expected_norm / recovered_norm
                                for value in quat
                            ]
                        sign_reference = expected.quat
                        bone_name = EXPORT.ABIN.BONE_NAMES[index]
                        if (
                            bone_name in continuous_bones
                            and index in previous_continuous_quaternions
                        ):
                            sign_reference = previous_continuous_quaternions[
                                index
                            ]
                        dot = sum(
                            left * right
                            for left, right in zip(quat, sign_reference)
                        )
                        if dot < 0.0:
                            quat = [-value for value in quat]
                    if EXPORT.ABIN.BONE_NAMES[index] in continuous_bones:
                        previous_continuous_quaternions[index] = tuple(quat)
                    recovered = sqt_document(
                        (scale.x, scale.y, scale.z),
                        quat,
                        delta[3, :3],
                    )
                    output_frame[str(index)] = recovered
                    # Compensation must use the matrix represented by the SQT
                    # that will actually be serialized. Matrix decomposition,
                    # quaternion norm restoration, and float conversion can
                    # make it differ from the Blender-recovered matrix.
                    recovered_delta = EXPORT.quat_matrix(
                        recovered["quat"], recovered["scale"]
                    )
                    recovered_delta[3, :3] = np.asarray(
                        recovered["trans"], dtype=np.float64
                    )
                    max_mapped_decompose_error = max(
                        max_mapped_decompose_error,
                        float(np.max(np.abs(delta - recovered_delta))),
                    )
                    recovered_deltas[index] = recovered_delta
                    if expected is not None:
                        expected_document = sqt_document(
                            expected.scale, expected.quat, expected.trans
                        )
                        error = max_sqt_error(
                            expected_document, recovered
                        )
                        if error > max_error:
                            max_error = error
                            worst = {
                                "frame": frame_index,
                                "bone": index,
                                "bone_name": EXPORT.ABIN.BONE_NAMES[index],
                                "error": error,
                            }

                # Preserve the complete retail posed attachment when the
                # authored board channel changes. Channels 32/33 are special
                # compact-onboard targets, not the ordinary finger channels
                # occupying those indices in the full skater rig.
                #
                # Clip SQTs are additive deltas. In row-vector convention:
                #
                #   posed_local = clip_delta * RIG_TPOSE_local
                #   world       = posed_local * parent_world
                #
                # Solving for an edited child delta while preserving its clean
                # world matrix gives:
                #
                #   target_new = target_clean * target_reference
                #       * board_clean * inverse(board_edited)
                #       * inverse(target_reference)
                #
                # target_reference is the complete channel-specific
                # RIG_TPOSE matrix, including translation. A fixed signed-axis
                # basis is insufficient and was the root of the K12 failure.
                target_channels = (
                    {}
                    if args.board_channel_only
                    else ONBOARD_REPARENTED_TARGETS
                )
                for index, target_name in target_channels.items():
                    if index >= len(source.parents) or index in mapped:
                        continue
                    parent = source.parents[index]
                    if (
                        parent not in recovered_deltas
                        or index not in source_frame
                        or parent not in source_frame
                    ):
                        continue
                    source_target = source_frame[index]
                    source_target_local = EXPORT.quat_matrix(
                        source_target.quat, source_target.scale
                    )
                    source_target_local[3, :3] = np.asarray(
                        source_target.trans, dtype=np.float64
                    )
                    source_parent = source_frame[parent]
                    source_parent_delta = EXPORT.quat_matrix(
                        source_parent.quat, source_parent.scale
                    )
                    source_parent_delta[3, :3] = np.asarray(
                        source_parent.trans, dtype=np.float64
                    )
                    edited_parent_delta = recovered_deltas[parent]
                    if (
                        np.max(
                            np.abs(
                                edited_parent_delta - source_parent_delta
                            )
                        )
                        <= BOARD_EDIT_MATRIX_TOLERANCE
                    ):
                        # output_frame was initialized from source_frame, so
                        # retaining it here preserves the native attachment
                        # channel exactly for an identity round trip.
                        continue
                    target_reference = source.ref_pose.get(index)
                    if target_reference is None:
                        raise RuntimeError(
                            f"{clip_name}: missing RIG_TPOSE for compact "
                            f"target channel {index} ({target_name})"
                        )
                    target_reference_local = EXPORT.quat_matrix(
                        target_reference.quat, target_reference.scale
                    )
                    target_reference_local[3, :3] = np.asarray(
                        target_reference.trans, dtype=np.float64
                    )
                    delta = preserve_child_world_delta(
                        source_target_local,
                        target_reference_local,
                        source_parent_delta,
                        edited_parent_delta,
                    )
                    _location, rotation, scale = Matrix(
                        delta.T.tolist()
                    ).decompose()
                    quat = [
                        float(rotation.x),
                        float(rotation.y),
                        float(rotation.z),
                        float(rotation.w),
                    ]
                    expected = source_frame.get(index)
                    if expected is not None:
                        expected_norm = math.sqrt(
                            sum(value * value for value in expected.quat)
                        )
                        recovered_norm = math.sqrt(
                            sum(value * value for value in quat)
                        )
                        if expected_norm > 1e-8 and recovered_norm > 1e-8:
                            quat = [
                                value * expected_norm / recovered_norm
                                for value in quat
                            ]
                        if sum(
                            left * right
                            for left, right in zip(quat, expected.quat)
                        ) < 0.0:
                            quat = [-value for value in quat]
                    recovered_target = sqt_document(
                        (scale.x, scale.y, scale.z),
                        quat,
                        delta[3, :3],
                    )
                    output_frame[str(index)] = recovered_target
                    recovered_target_delta = EXPORT.quat_matrix(
                        recovered_target["quat"], recovered_target["scale"]
                    )
                    recovered_target_delta[3, :3] = np.asarray(
                        recovered_target["trans"], dtype=np.float64
                    )
                    decompose_error = float(
                        np.max(np.abs(delta - recovered_target_delta))
                    )
                    max_compensation_decompose_error = max(
                        max_compensation_decompose_error, decompose_error
                    )
                    clean_target_world = (
                        source_target_local
                        @ target_reference_local
                        @ source_parent_delta
                    )
                    edited_target_world = (
                        recovered_target_delta
                        @ target_reference_local
                        @ edited_parent_delta
                    )
                    world_error = float(
                        np.max(
                            np.abs(clean_target_world - edited_target_world)
                        )
                    )
                    max_compensation_world_error = max(
                        max_compensation_world_error, world_error
                    )
                    if decompose_error > 1.0e-4 or world_error > 1.0e-4:
                        raise RuntimeError(
                            f"{clip_name} frame {frame_index} target "
                            f"{index}: compensation lost matrix fidelity "
                            f"(decompose={decompose_error:.9g}, "
                            f"world={world_error:.9g})"
                        )
                    compensated_channels.add(index)
                frames.append(output_frame)

            output_path = Path(output_name).resolve()
            output_path.parent.mkdir(parents=True, exist_ok=True)
            document = {
                "format": "skate3-sqt-animation-v1",
                "fps": float(clip.fps),
                "frames": frames,
            }
            output_path.write_text(
                json.dumps(document, indent=2) + "\n", encoding="utf-8"
            )
            report = {
                "action": action_name,
                "source_clip": clip_name,
                "output": str(output_path),
                "frames": clip.num_frames,
                "fps": clip.fps,
                "mapped_channels": sorted(mapped),
                "preserved_channels": sorted(
                    set(range(len(source.parents)))
                    - mapped
                    - compensated_channels
                ),
                "world_compensated_channels": [
                    {
                        "index": index,
                        "name": ONBOARD_REPARENTED_TARGETS[index],
                    }
                    for index in sorted(compensated_channels)
                ],
                "compensation_contract": (
                    "target_clean_delta * target_RIG_TPOSE_local * "
                    "board_clean_delta * inverse(board_edited_delta) * "
                    "inverse(target_RIG_TPOSE_local)"
                ),
                "max_compensation_decompose_matrix_error": (
                    max_compensation_decompose_error
                ),
                "max_mapped_decompose_matrix_error": (
                    max_mapped_decompose_error
                ),
                "max_compensation_world_matrix_error": (
                    max_compensation_world_error
                ),
                "max_component_error": max_error,
                "worst": worst,
            }
            report_path = output_path.with_suffix(
                ".roundtrip.json"
            )
            report_path.write_text(
                json.dumps(report, indent=2) + "\n", encoding="utf-8"
            )
            reports.append(report)
    finally:
        armature.animation_data.action = None
        for track, mute in zip(tracks, old_mute):
            track.mute = mute

    print("SKATE3_BLENDER_ABIN_EXPORT " + json.dumps(reports))


if __name__ == "__main__":
    main()
