"""Create four rapid arm-flapping variants of the verified 360 Flip.

Both arm chains stay straight and sweep together above and below shoulder
height at 12 Hz. The direction is defined relative to SPINE3 so the flapping
follows the skater's torso throughout every low/high and ground/air leaf.
"""

from pathlib import Path
import math
import sys

import bpy
from mathutils import Matrix, Vector


SOURCE_ACTIONS = (
    "360FLIP_D_LOW_G",
    "360FLIP_D_LOW_A",
    "360FLIP_D_HIGH_G",
    "360FLIP_D_HIGH_A",
)
TARGET_ACTIONS = {
    name: name.replace("360FLIP_D_", "CODEX_360FLIP_FLAP_")
    for name in SOURCE_ACTIONS
}
ARM_BONES = (
    "RIGHTSHOULDER",
    "RIGHTARM",
    "RIGHTFOREARM",
    "RIGHTHAND",
    "LEFTSHOULDER",
    "LEFTARM",
    "LEFTFOREARM",
    "LEFTHAND",
)
IDENTITY_QUATERNION = (1.0, 0.0, 0.0, 0.0)
ARM_CHAINS = (
    ("RIGHTSHOULDER", "RIGHTARM", "RIGHTFOREARM", "RIGHTHAND", -1.0),
    ("LEFTSHOULDER", "LEFTARM", "LEFTFOREARM", "LEFTHAND", 1.0),
)
TORSO_BONE = "SPINE3"
FLAP_HZ = 12.0
SOURCE_FPS = 60.0
SIDE_WEIGHT = 0.55
VERTICAL_WEIGHT = 0.85


def action_fcurves(action):
    for layer in action.layers:
        for strip in layer.strips:
            for channelbag in strip.channelbags:
                yield from channelbag.fcurves


def quaternion_curves(action, bone_name):
    path = f'pose.bones["{bone_name}"].rotation_quaternion'
    curves = {
        curve.array_index: curve
        for curve in action_fcurves(action)
        if curve.data_path == path
    }
    if set(curves) != {0, 1, 2, 3}:
        raise RuntimeError(
            f"{action.name}: expected four quaternion curves for {bone_name}, "
            f"found {sorted(curves)}"
        )
    return curves


def action_frames(action):
    start, end = action.frame_range
    return range(math.floor(start), math.ceil(end) + 1)


def write_rotation_samples(action, bone_name, samples):
    curves = quaternion_curves(action, bone_name)
    for curve in curves.values():
        while curve.keyframe_points:
            curve.keyframe_points.remove(curve.keyframe_points[-1])
    for frame, quaternion in samples.items():
        for component, value in enumerate(quaternion):
            point = curves[component].keyframe_points.insert(frame, value)
            point.co[1] = value
            point.handle_left[1] = value
            point.handle_right[1] = value
            point.interpolation = "LINEAR"
    for curve in curves.values():
        curve.update()


def align_bone_y_axis(pose_bone, desired_direction):
    current = pose_bone.matrix.copy()
    current_direction = (
        current.to_3x3() @ Vector((0.0, 1.0, 0.0))
    ).normalized()
    desired = desired_direction.normalized()
    swing = current_direction.rotation_difference(desired)
    desired_rotation = (
        swing @ current.to_quaternion().normalized()
    ).normalized()
    pose_bone.matrix = Matrix.LocRotScale(
        current.translation,
        desired_rotation,
        current.to_scale(),
    )


def sample_flapping_arm_chains(scene, armature, action):
    armature.animation_data.action = action
    samples = {
        bone_name: {}
        for chain in ARM_CHAINS
        for bone_name in chain[:4]
    }
    previous = {bone_name: None for bone_name in samples}
    first_frame = min(action_frames(action))
    for frame in action_frames(action):
        scene.frame_set(frame)
        bpy.context.view_layer.update()
        torso_rotation = (
            armature.pose.bones[TORSO_BONE]
            .matrix.to_quaternion()
            .normalized()
        )
        phase = 2.0 * math.pi * FLAP_HZ * (
            (frame - first_frame) / SOURCE_FPS
        )
        vertical = math.sin(phase)
        for shoulder_name, arm_name, forearm_name, hand_name, side in (
            ARM_CHAINS
        ):
            shoulder = armature.pose.bones[shoulder_name]
            shoulder.rotation_mode = "QUATERNION"
            shoulder.rotation_quaternion = IDENTITY_QUATERNION
            bpy.context.view_layer.update()

            flap_direction = torso_rotation @ Vector(
                (side * SIDE_WEIGHT, 0.0, vertical * VERTICAL_WEIGHT)
            )
            align_bone_y_axis(armature.pose.bones[arm_name], flap_direction)
            bpy.context.view_layer.update()
            align_bone_y_axis(
                armature.pose.bones[forearm_name], flap_direction
            )
            bpy.context.view_layer.update()

            hand = armature.pose.bones[hand_name]
            hand.rotation_mode = "QUATERNION"
            hand.rotation_quaternion = IDENTITY_QUATERNION
            bpy.context.view_layer.update()

            for bone_name in (
                shoulder_name,
                arm_name,
                forearm_name,
                hand_name,
            ):
                result = (
                    armature.pose.bones[bone_name]
                    .rotation_quaternion.normalized()
                    .copy()
                )
                if (
                    previous[bone_name] is not None
                    and result.dot(previous[bone_name]) < 0.0
                ):
                    result.negate()
                previous[bone_name] = result.copy()
                samples[bone_name][frame] = tuple(result)
    return samples


def main():
    args = sys.argv[sys.argv.index("--") + 1 :] if "--" in sys.argv else []
    if not args:
        raise RuntimeError("Expected output .blend path after --")
    output = Path(args[0]).resolve()

    armature = bpy.data.objects.get("Skate3_RX2_Rig")
    if armature is None or armature.type != "ARMATURE":
        raise RuntimeError("Skate3_RX2_Rig armature was not found")
    missing_bones = [
        name for name in ARM_BONES if name not in armature.pose.bones
    ]
    if missing_bones:
        raise RuntimeError(f"Missing arm bones: {missing_bones}")

    variants = []
    for source_name in SOURCE_ACTIONS:
        source = bpy.data.actions.get(source_name)
        if source is None:
            raise RuntimeError(f"Missing source action {source_name}")
        target_name = TARGET_ACTIONS[source_name]
        existing = bpy.data.actions.get(target_name)
        if existing is not None:
            bpy.data.actions.remove(existing)
        variant = source.copy()
        variant.name = target_name
        variant.use_fake_user = True
        samples = sample_flapping_arm_chains(
            bpy.context.scene, armature, source
        )
        for bone_name in ARM_BONES:
            write_rotation_samples(variant, bone_name, samples[bone_name])
        variants.append(variant)

    armature.animation_data_create()
    armature.animation_data.action = variants[-1]
    scene = bpy.context.scene
    scene.frame_start = math.floor(variants[-1].frame_range[0])
    scene.frame_end = math.ceil(variants[-1].frame_range[1])
    scene.frame_set(scene.frame_start)
    scene["codex_variant"] = "360flip-double-board-rapid-arm-flap"
    scene["codex_flap_actions"] = ",".join(
        TARGET_ACTIONS[name] for name in SOURCE_ACTIONS
    )
    scene["codex_flap_bones"] = ",".join(ARM_BONES)
    scene["codex_flap_hz"] = FLAP_HZ
    scene["codex_flap_method"] = "straight-arm-sine-relative-to-SPINE3"

    output.parent.mkdir(parents=True, exist_ok=True)
    bpy.ops.wm.save_as_mainfile(filepath=str(output))
    print(
        f"Saved {output}; created {len(variants)} actions with "
        f"synchronized {FLAP_HZ:g} Hz arm flapping"
    )


if __name__ == "__main__":
    main()
