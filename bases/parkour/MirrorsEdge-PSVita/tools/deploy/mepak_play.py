"""Run the release route through the same MPK1 paths the game opens."""
import errno
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import mepak

SRC = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(SRC / "tools"))
import chapter_play  # noqa: E402
import flight_check  # noqa: E402


def base_route(player, root, report, name):
    """Run a route from the common data root. Only Flight uses a level pack."""
    routes = SRC / "tools/routes"
    route = routes / (name + ".route")
    table = report / (name + ".tsv")
    env = {k: v for k, v in os.environ.items() if not k.startswith(("ME_", "AMR_"))}
    if name == "tutorial":
        # The player's directory probe cannot see virtual directories.
        stage = root / "sp00/collision"
        env.update(ME_CHARACTER_DIR=str(root / "sp00/characters"), ME_AUDIO_BANKS=str(root / "audio"))
    elif name == "edge":
        stage = root / "sp01_z0"  # the player switches to its sibling sp01_z2
        env.update(ME_SP01_DATA=str(root), ME_GC="indexed")
    else:
        stage, route = root / "sp01b", root / "flight.route"
        env.update(AMR_STREAM_UNITS="8192", ME_GC="indexed", ME_STREAM_WATCH=str(routes / "flight.watch"),
                   ME_SP01_DATA=str(root), ME_LEVEL_PACK=str(stage / "levels.vlp"), ME_FLIGHT_STAGE=str(stage),
                   ME_FLIGHT_AUDIO_BANKS=str(stage / "audio"), ME_CAST_CHARACTERS=str(stage / "characters"),
                   ME_MATERIAL_FLIGHT=str(stage))
    print(f"playing {name} through {root / 'base.mepak'}", flush=True)
    subprocess.run([player, root, stage, route, table], env=env, check=True)
    rows = flight_check.load(table)
    errors = flight_check.check(rows, flight_check.expected(route.read_text(encoding="utf-8").splitlines()))
    end = {"tutorial": "C33", "edge": "SWAT_Response2", "flight": "Plaza"}[name]
    if not rows or rows[-1]["checkpoint"] != end:
        errors.append(f"{name} did not reach {end}")
    return errors


def chapter_root(work, stage, report):
    # release.py sets an explicit empty value for a receipted loose base.
    selected = os.environ.get("ME_PACK_BASE")
    if selected is None:
        candidate = stage.parent / "base.mepak"
        if not candidate.is_file() and os.environ.get("BASE"):
            candidate = Path(os.environ["BASE"]) / "mepak/base.mepak"
        selected = str(candidate) if candidate.is_file() else ""
    if not selected:
        print("loose base: using stage/data with the packed chapter", flush=True)
        return work / "stage/data", stage

    # Both files share one root on the card. Isolate that root even from
    # loose files and bypass flags in the original build directories.
    root = report / "card"
    root.mkdir()
    for source, name in ((Path(selected), "base.mepak"), (stage.with_suffix(".mepak"), stage.name + ".mepak")):
        target = root / name
        try:
            target.hardlink_to(source.resolve(strict=True))
        except OSError as exc:
            if exc.errno != errno.EXDEV:
                raise
            target.symlink_to(source.resolve(strict=True))
    print(f"playing {selected} with {stage.name}.mepak", flush=True)
    return root, root / stage.name


def story(player, work, stage, info, report):
    # The player parses --chapters before mounting the archive. Supply the
    # identical table from the verified cook, outside the game's search path.
    table = Path(os.environ["OUT"]) / stage.name / "chapter.tsv"
    if not table.is_file():
        raise ValueError(f"missing chapter table for {stage.name}")
    data, stage = chapter_root(work, stage, report)
    env, line = chapter_play.command(info, SRC, player, data, stage, report, table=table)
    if stage.parent == data and info["play"].get("menus"):
        env["ME_ROUTE_MENUS"] = str(data / "menus")
    # As in chapter_play.py a planned death may return 1. The end checkpoint,
    # fault counters and display report decide whether the route completed.
    with (report / "play.out").open("wb") as out, (report / "play.log").open("wb") as log:
        code = subprocess.run(line, env=env, stdout=out, stderr=log).returncode
    print(f"{stage.name} player exited {code}")
    if code not in (0, 1):
        return [f"player exited {code}"]
    return chapter_play.faults(report, info["play"]["end"])


def main():
    work = Path(os.environ["WORK"])
    root, player = work / "mepak", work / "host/me_auto_player"
    game = json.loads((SRC / os.environ["ME_PACK_GAME"]).read_text(encoding="utf-8"))
    chapters = sorted(p.stem for p in root.glob("*.mepak") if mepak.STORY.fullmatch(p.stem))
    configured = set(json.loads(os.environ.get("ME_PACK_CONFIG", "{}")).get("chapters", []))
    if "ME_PACK_CONFIG" not in os.environ and not game.get("on_top") and (root / "base.mepak").is_file():
        configured = {name.partition("/")[0] for name in mepak.members(root / "base.mepak")}
    routes = []
    if "sp00" in configured:
        routes.append("tutorial")
    if configured.intersection(("sp01_z0", "sp01_z2")):
        routes.append("edge")
    if "sp01b" in chapters:
        routes.append("flight")
        chapters.remove("sp01b")
    if routes and not (root / "base.mepak").is_file():
        raise ValueError("the base routes require base.mepak")
    if not (routes or chapters) or (root / "loose_files.flag").exists():
        raise ValueError("no playable packed chapter")
    for chapter in routes + chapters:
        with tempfile.TemporaryDirectory(dir=work, prefix="packed-route-") as tmp:
            if chapter in routes:
                errors = base_route(player, root, Path(tmp), chapter)
            else:
                errors = story(player, work, root / chapter, game["packs"][chapter], Path(tmp))
            if errors:
                sys.exit("; ".join(errors))
        print(f"verified packed route: {chapter}")


if __name__ == "__main__":
    main()
