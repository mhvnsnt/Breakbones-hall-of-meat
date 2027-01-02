#!/usr/bin/env python3
"""Build a private PS3 W1 host fixture and verify it against the raw simulation.

Only the package list and input script come from the reference kit. All game
data must come from the same PS3 cook, including the supplied audio conversion.
The command has no device operations.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import sys

import check_w1_pad
from compare_console_cooks import check_packed_log, controls, replay
from driver import _set_id, _vsk_textures
from replay_chapter1 import PROFILES, STREAM_SHA256, run

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
from amr_stage_pack import PackError, parse_audio_manifest  # noqa: E402
from cook_w1_combat_scene import GATE_LEVELS, cook as cook_scene  # noqa: E402
from w1_audio_prefetch import startup_files, write_prefetch_plan  # noqa: E402

PROFILE = "w1fight"
# LF-terminated observations from the Xenon W1 combat replay. A pawn hash
# alone cannot detect missing NPC bindings or a changed skeletal pose.
COMBAT = {
    b"frame": (3950, "8570bae68e45184a5506e83305dad256f82fd25db66594fbb0f434d363cdc792"),
    b"pose": (4051, "6e17e4b5902561af0216073af04ae2ba53bcc76731f8668a466380fb2bc55e63"),
}
STARTUP = ("Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
           "AliceGame", "Chapter1_W1_P")


def require(ok, message):
    if not ok:
        raise ValueError(message)


def inventory(root):
    return [dict(path=p.relative_to(root).as_posix(), bytes=p.stat().st_size,
                 sha256=hashlib.sha256(p.read_bytes()).hexdigest())
            for p in sorted(root.rglob("*")) if p.is_file()]


def copy_audio(source, dest, shared=None):
    name = "audio-manifest.txt"
    audio = parse_audio_manifest(source / name)
    require(audio["waves"] == 3265, "Expected the complete W1 audio conversion")
    dest.mkdir()
    shutil.copyfile(source / name, dest / name)
    for row in audio["rows"]:
        rel = Path(row["file"])
        require(rel.parts[0] == "files" and (source / rel).stat().st_size == row["bytes"],
                f"Invalid W1 audio payload {rel}")
        (dest / rel).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source / rel, dest / rel)
    if shared is None:
        return
    extra = parse_audio_manifest(shared / name)
    require(extra["waves"] == 21, "Expected the W1 shared cue closure")
    for row in extra["rows"]:
        rel = row["file"]
        require(row["package"] == "AliceGame" and row["codec"] == "ima" and
                re.fullmatch(r"files/shared_[0-9]+\.ima", rel) and not (dest / rel).exists() and
                (shared / rel).stat().st_size == row["bytes"], f"Invalid shared sound {rel}")
        shutil.copyfile(shared / rel, dest / rel)
    with (dest / name).open("ab") as output:
        if not (source / name).read_bytes().endswith(b"\n"):
            output.write(b"\n")
        for line in (shared / name).read_bytes().splitlines():
            if line.startswith(b"wave\t"):
                output.write(line + b"\n")
    require(parse_audio_manifest(dest / name)["waves"] == audio["waves"] + extra["waves"],
            "Incomplete merged audio manifest")


def group_audio(directory, startup):
    """Bound directory scans on the card. Keep startup paths flat for AMR-IMA1."""
    manifest = directory / "audio-manifest.txt"
    rows = parse_audio_manifest(manifest)["rows"]
    require(set(startup) <= {r["file"] for r in rows if r["codec"] == "ima"},
            "The startup trace uses sounds outside this conversion")
    paths = {}
    for row in rows:
        old = row["file"]
        require(re.fullmatch(r"files/[A-Za-z0-9_-]+\.(ima|ogg)", old),
                f"Expected a flat W1 audio conversion, got {old}")
        if old not in startup:
            paths[old] = f"files/{len(paths) // 64:02d}/{Path(old).name}"
    lines = manifest.read_bytes().splitlines(keepends=True)
    for i, line in enumerate(lines):
        if not line.startswith(b"wave\t"):
            continue
        columns = line.split(b"\t")
        old = columns[8].decode("ascii")
        if old in paths:
            new = directory / paths[old]
            new.parent.mkdir(exist_ok=True)
            (directory / old).rename(new)
            columns[8] = paths[old].encode("ascii")
            lines[i] = b"\t".join(columns)
    manifest.write_bytes(b"".join(lines))
    expected = [dict(row, file=paths.get(row["file"], row["file"])) for row in rows]
    require(parse_audio_manifest(manifest)["rows"] == expected, "Grouped audio manifest mismatch")


def characters(build, common, packages, stage, work):
    alice, npc = stage / "alice", stage / "vita-npc"
    run([build / "amr_skel", *common, "--views", "0", "--preview", work / "preview",
         "--vita", alice], work / "alice.log")
    levels = sorted(p.stem for p in packages.glob("Chapter1_W[12]_*NPC.upk"))
    require(len(levels) == 13, "Expected 13 Chapter 1 combat source packages")
    run([build / "amr_npc", *common, "--convert", "--combat", "--levels", ",".join(levels),
         "--out", npc], work / "npc.log")
    groups = [
        (alice, 512, "CH_Alice_Graphic.AliceW.", "",
         ("AliceW_Skin_DM", "AliceW_Eye_DM", "AliceW_Cloth_DM", "AliceW_Skirt_DMA")),
        (npc, 256, "FX_Wpn_VorpalBlade.", "combat_FX_Wpn_VorpalBlade_",
         ("T_FX_EnvMap01", "T_FX_EnvMap02")),
    ]
    for root, cap, prefix, namespace, names in groups:
        extra = work / (root.name + "-textures")
        selectors = [arg for name in names for arg in ("--texture", prefix + name)]
        run([build / "amr_textures", *common, "--out", extra, "--cap", str(cap),
             "--sample", "0", *selectors], work / (root.name + "-textures.log"))
        for name in names:
            shutil.copyfile(extra / (name + ".vtex"), root / "textures" / (namespace + name + ".vtex"))
        for mesh in root.glob("*.vsk"):
            for name in _vsk_textures(mesh):
                if name:
                    require((root / "textures" / (name + ".vtex")).is_file(),
                            f"Missing texture {name} for {mesh.name}")
    require(len(list(alice.glob("*.vsk"))) == 5 and len(list(alice.glob("*.van"))) == 3,
            "Incomplete Wonderland character conversion")
    require(len(list(npc.glob("*.vsk"))) == 30, "Incomplete Chapter 1 combat conversion")
    meeting = work / "meeting"
    run([build / "amr_npc", *common, "--convert", "--cin121b", "--cap", "512",
         "--levels", "Chapter1_W1_Cin_121b", "--out", meeting], work / "meeting.log")
    for rel in ("cat.vsk", "head.vsk", "cat_talk.van", "cat_idle.van", "alice_meet.van",
                "alice_walk.van", "textures/cin121b_cat.vtex", "textures/cin121b_eyes.vtex"):
        require((meeting / rel).is_file() and not (npc / rel).exists(),
                f"Missing or conflicting 121b export {rel}")
        (meeting / rel).rename(npc / rel)


def artwork(args, stage, work, names):
    build = args.build
    common = ["--ps3", "--packages", args.packages, "--tfc", args.cooked]
    characters(build, common, args.packages, stage, work)
    cook_scene(build, args.packages, args.cooked, work / "scenery", True, args.through_gate)
    for part in (work / "scenery/scene").iterdir():
        part.rename(stage / part.name)
    run([build / "amr_particle_cook", args.packages, stage / "particles", "--ps3",
         "--tfc", args.cooked, *names], work / "particles.log")
    require(len(list((stage / "particles").glob("*.apt"))) == len(names), "Incomplete particle cook")
    adapter = build / "amr_ui_source"
    image = work / "chapter1.aui"
    run([sys.executable, "-B", TOOLS / "amr_uicook.py", "--adapter", adapter, "--ps3",
         "--packages", args.packages, "--textures", args.cooked, "--coalesced", args.cooked,
         "--output", image], work / "ui.log")
    (stage / "ui").mkdir()
    run([sys.executable, "-B", TOOLS / "amr_ui_layout.py", image, stage / "ui/chapter1.aui",
         "--adapter", adapter], work / "layout.log")
    (stage / "shaders").mkdir()
    for shader in (TOOLS.parent / "shaders").glob("*.gxp"):
        shutil.copyfile(shader, stage / "shaders" / shader.name)
    names = {path.stem for path in (stage / "shaders").glob("*.gxp")}
    require(len(names) == 29 and {"grade_w1_f", "grade_w1_lut_f"} <= names, "Missing Vita shaders")


def check_render_inputs(data, log, previous=None, shared=False):
    """Verify combat binding and pose rows plus sound and particle activity."""
    for role, bones, first, last in ((b"Alice", 104, 42, 780), (b"Cat", 63, 88, 729)):
        poses = re.findall(rb"^meeting " + role + rb" f(\d+) .* bones=(\d+) hash=([0-9a-f]+)$",
                           data, re.M)
        require([int(frame) for frame, _, _ in poses] == list(range(first, last + 1)) and
                all(int(count) == bones for _, count, _ in poses) and
                len({pose for _, _, pose in poses}) >= 500, f"Missing or frozen {role!r} in {log}")
    for kind, (count, digest) in COMBAT.items():
        lines = re.findall(rb"^combat " + kind + rb" .*\n", data, re.M)
        require(len(lines) == count and hashlib.sha256(b"".join(lines)).hexdigest() == digest,
                f"Unexpected combat {kind.decode()} trace in {log}")
    events = re.findall(rb"^audio f\d+ .*$", data, re.M)
    require(len(events) == (542 if shared else 372) and (previous is None or previous == events),
            f"Unexpected audio events in {log}")
    if shared:
        require(sum(b" start cue=AliceGame." in event for event in events) == 83 and
                not any(b" empty cue=AliceGame." in event for event in events),
                f"Shared cues missing in {log}")
    dialogue = re.findall(rb"^audio f(\d+) start cue=Chapter1_W1_Cin_121b\.\S+ wave=(VO_\S+) ",
                          data, re.M)
    require(dialogue == [(b"118", b"VO_Cat.1_2_1_K_Cat"), (b"462", b"VO_Alice.1_2_1_L_Alice"),
                         (b"538", b"VO_Cat.1_2_1_M_Cat")], f"Missing or mistimed dialogue in {log}")
    assets = b"3286" if shared else b"3265"
    require(re.search(rb"^audio cues .* assets " + assets + rb"; .* errors 0;", data, re.M),
            f"Audio validation failed in {log}")
    require(re.search(rb"^particle visual: .* quads [1-9]", data, re.M),
            f"Particle validation failed in {log}")
    return events


def cook_gate(exe, work, levels):
    """The normal 3950-frame route never requests the two extra caches."""
    pad = work / "gate.pad"
    pad.write_text("".join(check_w1_pad.samples("gate")), encoding="ascii")
    extra = work / "gate-alc"
    extra.mkdir()
    options = ["--level", STARTUP[-1], "--start", "w1_blade_approach", "--dt", "1/30",
               "--collision-source", "cooked_flags", "--pad-script", pad, "--pad-ui", "--every", "30",
               "--kismet-trace-from", "2290"]
    log = work / "gate-raw.log"
    run([exe, work / "packages", "--coalesced", work / "Coalesced_INT.bin", "--no-audio",
         "--pawn-bit-hash", "--cook-level-collision", extra, "--level-collision", "2",
         "--collision-cache-verify", *options], log, dump=True)
    data = log.read_bytes()
    check_w1_pad.check_gate(data.decode(errors="replace"))
    require(b"script error groups 0\n" in data and b"COLLISION FALLBACK" not in data,
            "Invalid raw gate replay")
    traces = {}
    for key, prefix in (("pawn", b"bits"), ("ui", b"ui-bits"), ("stream", b"stream")):
        rows = re.findall(rb"^" + prefix + rb" f\d+ .*$", data, re.M)
        require(len(rows) == (33 if key == "stream" else check_w1_pad.ROUTES["gate"]),
                f"Incomplete gate {key} trace")
        traces[key] = rows
    old = {p.name for p in levels.glob("*.alc")}
    new = {p.name for p in extra.glob("*.alc")}
    require(old <= new and sorted(n.rsplit("-", 1)[0] for n in new - old) ==
            sorted("Chapter1_W1_" + suffix for suffix in GATE_LEVELS), "Unexpected gate caches")
    for name in old:
        require((extra / name).read_bytes() == (levels / name).read_bytes(), "Collision cache changed")
    for name in new - old:
        (extra / name).rename(levels / name)
    return options, traces


def prepare(args):
    build, out = args.build, args.out
    stage, work = out / "amr", out / "work"
    out.mkdir(mode=0o700, parents=True, exist_ok=False)
    work.mkdir()
    packages = stage / "packages"
    packages.mkdir(parents=True)
    names = {p.stem for p in (args.kit / "stage" / PROFILE / "amr/packages").glob("*.upk")}
    require(len(names) == 27 and names.issuperset(STARTUP), "Expected the W1 combat kit")
    if args.through_gate:
        names.update("Chapter1_W1_" + suffix for suffix in GATE_LEVELS)
    ordered = [*STARTUP[:7], *sorted(names.difference(STARTUP[:7]))]
    for name in ordered:
        shutil.copyfile(args.packages / (name + ".upk"), packages / (name + ".upk"))
    (stage / "packages.txt").write_text("\n".join(STARTUP) + "\n", encoding="ascii")
    cfg = stage / "Coalesced_INT.bin"
    shutil.copyfile(args.cooked / "COALESCED_INT.BIN", cfg)
    copy_audio(args.audio, stage / "vita-audio", args.shared_audio)
    if args.group_audio_from:
        startup = startup_files(args.group_audio_from.read_bytes())
        group_audio(stage / "vita-audio", startup)
    artwork(args, stage, work, ordered)
    identity = _set_id(inventory(stage))
    (stage / "pack-id").write_text(identity + "\n", encoding="ascii")

    # Run the raw cook outside the deployment tree so linked audio and other
    # sidecars cannot affect the reference. Only generated files enter amr/.
    (work / "packages").symlink_to(packages, target_is_directory=True)
    (work / cfg.name).symlink_to(cfg)
    options = controls(args.kit, PROFILE)
    info, traces = replay(build / "amr_world", work, PROFILE, options)
    stream = b"".join(row + b"\n" for row in traces["stream"])
    require(info["pawn_digest"] == PROFILES[PROFILE][3] and
            hashlib.sha256(stream).hexdigest() == STREAM_SHA256[PROFILE],
            "Unexpected raw W1 pawn or stream trace")
    levels = stage / "collision/levels"
    levels.parent.mkdir()
    (work / PROFILE / "alc").rename(levels)
    if args.through_gate:
        gate_options, gate_traces = cook_gate(build / "amr_world", work, levels)
    run([build / "amr_body_cook", "--packages", packages, "--out", packages, "--pack-id", identity],
        work / "bodies.log")
    native = stage / "native-retention"
    native.mkdir()
    run([build / "amr_native_retention_cook", args.packages, cfg, stage / "pack-id", native,
         STARTUP[-1]], work / "native.log")
    run([sys.executable, "-B", TOOLS / "async_level_catalog.py", "--caches", levels,
         "--packages", packages, "--coalesced", cfg, "--pack-id", identity,
         "--out", levels / "async.idx"], work / "catalog.log")
    require(len(list(packages.glob("*.amb"))) == len(names), "Incomplete AMB1 cook")
    files = inventory(stage)
    results = {}
    gate = {}
    audio_events = None
    for mode in ("sync", "async"):
        cmd = [build / "amr_world", packages, "--coalesced", cfg, "--level-collision-cache", levels,
               "--level-collision", "2", "--release-packages", "--pawn-bit-hash", "--kismet-trace",
               "--memory", "--root-profile", "--audio-trace", "--combat-visual", stage / "vita-npc",
               "--meeting-visual", stage,
               "--particle-life", "1", "--particle-cook", stage / "particles", "--particle-vis", "1",
               *options]
        if mode == "async":
            cmd.append("--async-load")
        log = out / (mode + ".log")
        run(cmd, log, dump=True)
        data = log.read_bytes()
        check_packed_log(data, native / (STARTUP[-1] + ".nrm"), traces, mode == "async")
        audio_events = check_render_inputs(data, log, audio_events, shared=args.shared_audio is not None)
        if mode == "async":
            require(re.findall(rb"^meeting .+$", data, re.M) ==
                    re.findall(rb"^meeting .+$", (out / "sync.log").read_bytes(), re.M),
                    "The two loaders produced different cinematic poses")
        results[mode] = [row for row in data.decode(errors="replace").splitlines()
                         if row.startswith(("pawn bit hash ", "audio cues ", "particle visual: "))]
        if args.through_gate:
            log = out / ("gate-" + mode + ".log")
            run([build / "amr_world", packages, "--coalesced", cfg, "--level-collision-cache", levels,
                 "--level-collision", "2", "--release-packages", "--pawn-bit-hash", "--root-profile",
                 "--meeting-visual", stage, "--combat-visual", stage / "vita-npc", "--audio-trace",
                 *gate_options, *(["--async-load"] if mode == "async" else [])], log, dump=True)
            data = log.read_bytes()
            check_packed_log(data, native / (STARTUP[-1] + ".nrm"), gate_traces, mode == "async")
            gate[mode] = check_w1_pad.verify("gate", data.decode(errors="replace"))
    require(files == inventory(stage), "The replays modified the staged content")
    trace = (out / "sync.log").read_bytes()
    if args.group_audio_from:
        require(startup_files(trace) == startup, "Grouped audio changed the W1 startup requests")
    prefetch = write_prefetch_plan(stage / "vita-audio", trace)
    files = inventory(stage)
    report = dict(pack_id=identity, audio_events=len(audio_events), prefetch=prefetch,
                  file_count=len(files), bytes=sum(f["bytes"] for f in files),
                  raw=info, replays=results, files=files)
    if gate:
        report["through_gate"] = gate
    (out / "manifest.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"Verified W1 host fixture {identity}, {len(files)} files, {report['bytes']} bytes")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name, help_text in (("build", "host CMake build"), ("kit", "Gate-3g reference kit"),
                            ("packages", "expanded PS3 UPKs"), ("cooked", "original CookedPS3 directory"),
                            ("audio", "complete W1 amr_audio conversion"), ("out", "new private output")):
        parser.add_argument("--" + name, required=True, type=Path, help=help_text)
    parser.add_argument("--shared-audio", type=Path, help="Optional W1 amr_audio --shared-cues export")
    parser.add_argument("--group-audio-from", type=Path,
                        help="Split cold audio into folders of 64 using the original W1 sync.log")
    parser.add_argument("--through-gate", action="store_true", help="extend the pack beyond the first fight")
    args = parser.parse_args()
    try:
        for name, value in vars(args).items():
            if not isinstance(value, Path):
                continue
            setattr(args, name, value.resolve(strict=name != "out"))
        prepare(args)
    except (OSError, ValueError, RuntimeError, PackError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
