#!/usr/bin/env python3
"""Cook the W1 PlayerStart-to-VoT_06b game scene and matching VSL sidecar."""

import argparse
import csv
from pathlib import Path
import subprocess
import tempfile


SCENE_NAME = "Chapter1_W1_spawn"
LEVEL_PREFIX = "Chapter1_W1_"
# The PlayerStart streaming set plus VoT_06b. Music and sound packages carry no geometry.
SCENE_LEVELS = (
    "P", "VoT_World", "Cin_121", "VoT_01", "VoT_01_S", "VoT_02",
    "VoT_02_S", "VoT_03", "VoT_03_S", "VoT_06b", "VoT_06b_S", "VoT_06_NPC",
)
REQUIRED_GEOMETRY = ("VoT_01", "VoT_02", "VoT_03", "VoT_06b")


def validate_source_map(path):
    with path.open(encoding="utf-8", newline="") as stream:
        levels = {row["level"] for row in csv.DictReader(stream) if int(row["count"]) > 0}
    missing = {LEVEL_PREFIX + level for level in REQUIRED_GEOMETRY} - levels
    if missing:
        raise ValueError(f"W1 game scene is missing geometry from {', '.join(sorted(missing))}")


def cook(build, packages, textures, output):
    if output.exists():
        raise FileExistsError(output)
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as temp:
        stage = Path(temp) / "scene"
        source_map = stage / f"{SCENE_NAME}.csv"
        scene = stage / f"{SCENE_NAME}.vsc"
        levels = [arg for level in SCENE_LEVELS for arg in ("--level", LEVEL_PREFIX + level)]
        subprocess.run([
            build / "amr_meshes", "--packages", packages, *levels,
            "--scene", stage, "--scene-name", SCENE_NAME, "--source-map", source_map,
            "--textures", textures, "--irradiance-textures", stage / "vita-textures",
            "--no-obj", "--no-render", "--bake-irradiance",
            "--irradiance-samples", "1", "--irradiance-divisor", "2",
        ], check=True)
        validate_source_map(source_map)
        subprocess.run([
            build / "amr_scene_lod_build", scene, source_map, scene.with_suffix(".vsc.vsl"),
        ], check=True)
        stage.rename(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", required=True, type=Path, help="host build directory")
    parser.add_argument("--packages", required=True, type=Path, help="decompressed UPK directory")
    parser.add_argument("--textures", required=True, type=Path, help="converted source VTEX directory")
    parser.add_argument("--out", required=True, type=Path, help="new host output directory")
    args = parser.parse_args()
    try:
        cook(args.build.resolve(), args.packages, args.textures, args.out)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
