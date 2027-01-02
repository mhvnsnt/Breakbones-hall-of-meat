#!/usr/bin/env python3
"""Build a standalone W1 combat scene from one edition on a POSIX host.

The output includes private assets. Use a new directory outside the checkout.
The camera is the W1 route's f1979 static scenery probe.
"""
import argparse
from collections import Counter
import csv
from pathlib import Path
import re
import shutil
import subprocess


LEVELS = ("P", "VoT_06b", "VoT_World", "VoT_04_AL", "VoT_04", "VoT_05", "VoT_06b_S",
          "VoT_06_NPC", "VoT_04_S", "VoT_05_S", "VoT_04_AL_S", "Cin_121b")
# Material references outside the twelve level packages. Resolve only these
# objects from AliceGame, keeping the same edition for terrain, cache and maps.
EXTRAS = (
    "CH_Alice_Graphic.VorpalBlade.VorpalBlade2_DM",
    "Common.AssetsTest_DM",
    "Common.Noise_Clouds_C",
    "Common.ParentMaterial.EyeDamage_DM",
    "Common.ParentMaterial.InstanceMat_Default_DM",
    "Engine_MI_Shaders.T_Base_Tile_DetailNormal",
    "GFX_Common.SpawnDistortion",
    "GiantToys.GiantToys_Marbles_DM",
    "HatterJunk.HatterJunk_DM",
    "Terrain_Glory.Textures.MossGround01_DM",
    "Tooth.Tooth_DM",
)
CAMERA = "-149681.95 -87910.14 -130944.27 0.02 0 90".split()
# The approach and arena occupy a narrow strip of VoT_World. Include over
# 1,000 uu of margin on every side for the character's seven light samples.
# Distant scenery otherwise stretches a single probe across the entire fight.
PROBE_BOUNDS = "-157696 -92160 -133120 -147456 -84992 -129024".split()
# VoT_06b belongs to the approach. The two similarly named packages below
# become visible together only once the player has passed the combat gate.
GATE_LEVELS = ("VoT_06", "VoT_06_S")
GATE_EXTRAS = ("CH_Alice_Graphic.PepperGrinder.PepperGrinderA_DM",
               "Common.Noise_Clouds_A", "Common.Textures.PulsingMap01")
GATE_BOUNDS = "-157696 -95232 -133120 -145408 -84992 -129024".split()


def validate_scene(log, through_gate=False):
    """Catch silent fallbacks even if the command wrote a usable VSC."""
    matches = re.findall(r"^materials: (\d+)/(\d+) unique resolved .*? (\d+) missing texture files$", log, re.M)
    materials, terrains, textures = ("250", 6, 115) if through_gate else ("188", 5, 87)
    if matches != [(materials, materials, "0")]:
        raise ValueError("Incomplete W1 material coverage")
    if len(re.findall(r"^terrain .*weights sum to 255 at \d+ samples$", log, re.M)) != terrains:
        raise ValueError("Missing or invalid W1 terrain weights")
    if len(re.findall(r"^terrain .* 0 of \d+ differ from the alpha-map formula$", log, re.M)) != terrains:
        raise ValueError("Unexpected W1 terrain blending")
    if f"render textures: {textures}/{textures} loaded" not in log.splitlines():
        raise ValueError("Incomplete W1 preview texture set")
    probe = re.search(r"^probes: .*?, ([1-9]\d*) samples, ([1-9]\d*) occupied cells, cell (\d+\.\d+) uu,", log, re.M)
    if not probe or not 0 < float(probe[3]) <= 256:
        raise ValueError("Missing or excessively coarse W1 character lighting")


def validate_terrain_bake(log):
    """Keep the combat trail at full source detail within one 2048-square BC1 chain."""
    terrain = "terrain Chapter1_W1_VoT_05.Terrain_0: "
    rows = [line[len(terrain):] for line in log.splitlines() if line.startswith(terrain)]
    layers = [row for row in rows if row.startswith("layer ")]
    if len(layers) != 3 or not all(row.endswith("source mip 0 (512x512)") for row in layers):
        raise ValueError("Missing or downsampled combat terrain layers")
    if not any(row.endswith("albedo 2048x2048 (10 mips)") for row in rows):
        raise ValueError("Unexpected combat terrain dimensions or mip chain")


def validate_lightbeams(census, through_gate=False):
    """A resolved material can still sample the scrolling dust on each card."""
    beam = "SunLightBeam_Wisp_Mat_INST"
    with census.open(encoding="utf-8", newline="") as stream:
        actual = Counter((row["material"], row["texture"], row["blend"], row["two_sided"])
                         for row in csv.DictReader(stream)
                         if row["material"] in (beam, beam + "_test"))
    expected = {(beam, "SunLightBeam_Mask", "additive", "1"): 10 if through_gate else 6,
                (beam + "_test", "SunLightBeam_Mask_test", "additive", "1"): 1}
    if actual != expected:
        raise ValueError(f"Unexpected W1 light beam masks or blend state: {actual}")


def validate_river(census):
    """Keep the four authored overrides and leave the other five falls alone."""
    materials = ("TilingPaper_Mat", "BloodAndWater_Mat", "BloodWaterfall_Mat", "WaterFallBig_Mat")
    with census.open(encoding="utf-8", newline="") as stream:
        actual = Counter((row["material"], row["texture"], row["blend"]) for row in csv.DictReader(stream)
                         if row["material"] in materials)
    expected = {("BloodAndWater_Mat", "W1_BloodAndWater", "translucent"): 2,
                ("BloodWaterfall_Mat", "W1_BloodAndWater", "opaque"): 2,
                ("WaterFallBig_Mat", "WaterFall", "translucent"): 5}
    if actual != expected:
        raise ValueError(f"Unexpected W1 river surfaces: {actual}")


def cook(build, packages, tfc, out, ps3, through_gate=False):
    out.mkdir(mode=0o700, parents=True, exist_ok=False)
    root = out / "scene"
    textures = root / "vita-textures"
    textures.mkdir(parents=True)
    source = out / "source"
    extras = out / "extras"
    platform = ["--ps3"] if ps3 else []
    suffixes = LEVELS + GATE_LEVELS if through_gate else LEVELS
    names = EXTRAS + GATE_EXTRAS if through_gate else EXTRAS
    bounds = GATE_BOUNDS if through_gate else PROBE_BOUNDS
    levels = [arg for suffix in suffixes for arg in ("--level", "Chapter1_W1_" + suffix)]
    objects = [arg for path in names for arg in ("--texture", path)]
    base = [*platform, "--packages", packages]

    def run(name, *args):
        path = out / (name + ".log")
        with path.open("xb") as log:
            result = subprocess.run(args, cwd=out, stdout=log, stderr=subprocess.STDOUT)
        if result.returncode:
            raise RuntimeError(f"{args[0]} exited {result.returncode}, see {path}")
        return path.read_text(encoding="utf-8", errors="replace")

    convert = [build / "amr_textures", *base, "--tfc", tfc, "--cap", "512", "--sample", "0", "--quiet"]
    run("textures", *convert, "--out", source, *levels)
    run("extras", *convert, "--out", extras, "--level", "Chapter1_W1_P", *objects)
    for path in extras.glob("*.vtex"):
        dest = source / path.name
        if dest.exists():
            raise ValueError(f"Unexpected duplicate external texture {path.name}")
        shutil.copyfile(path, dest)

    vsc = root / "W1Combat.vsc"
    mapping = out / "levels.csv"
    log = run("scene", build / "amr_meshes", *base, *levels, "--textures", source, "--scene", root,
              "--scene-name", "W1Combat", "--source-map", mapping, "--census", out / "census.csv",
              "--no-obj", "--bake-irradiance", "--irradiance-samples", "1", "--irradiance-divisor", "2",
              "--probe-bounds", *bounds,
              "--irradiance-textures", textures, "--preview", out / "preview", "--views", "0",
              "--grade-mode", "post_lut", "--width", "960", "--height", "544",
              "--camera", *CAMERA, "--camera-name", "f1979")
    validate_scene(log, through_gate)
    validate_terrain_bake(log)
    validate_lightbeams(out / "census.csv", through_gate)
    validate_river(out / "census.csv")
    print(run("lod", build / "amr_scene_lod_build", vsc, mapping, root / "W1Combat.vsc.vsl"), end="")
    print(run("qualify", build / "amr_scene_qualify", vsc, *CAMERA, textures), end="")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", required=True, type=Path, help="host build directory")
    parser.add_argument("--packages", required=True, type=Path, help="uncompressed UPK directory")
    parser.add_argument("--tfc", required=True, type=Path, help="original platform texture cache directory")
    parser.add_argument("--ps3", action="store_true", help="use CookedPS3 (default CookedXenon)")
    parser.add_argument("--through-gate", action="store_true", help="include the two levels beyond the arena")
    parser.add_argument("--out", required=True, type=Path, help="new private output directory")
    args = parser.parse_args()
    try:
        cook(args.build.resolve(strict=True), args.packages.resolve(strict=True), args.tfc.resolve(strict=True),
             args.out.resolve(), args.ps3, args.through_gate)
    except (OSError, ValueError, RuntimeError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
