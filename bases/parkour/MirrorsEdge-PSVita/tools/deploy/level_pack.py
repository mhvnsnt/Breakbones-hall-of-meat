#!/usr/bin/env python3
"""The level pack of a chapter: made in one way for every chapter that has one.

    python level_pack.py GAME.json CHAPTER HOST STAGE CHUNKS
    python level_pack.py GAME.json CHAPTER HOST STAGE --check

GAME.json holds "packs": the folder of each such chapter on the card, with `id`, `cook` (pairs of zones whose shared
levels are compared), `rows` (sets of levels that are in memory together, zone numbers and level names; the first rows
get their place first), `row_file` (more rows, one a line), `ahead` (the list of what to read ahead) and `free` (free
bytes of the three banks, when they are not those of Flight). STAGE is the staged folder of the chapter. A chapter that
the program does not know in full has its table there, chapter.tsv. CHUNKS is made new and holds the levels one by one.
"""
import json
import shutil
import subprocess
import sys
from pathlib import Path

CAP = "83886080"
KNOWN = {"sp01b": {"id": "SP01b"}}  # a release of before this list


def packs(game):
    return game.get("packs", KNOWN)


def table(stage, named=str):
    return ["--chapters", named(stage / "chapter.tsv")] if (stage / "chapter.tsv").is_file() else []


def check_command(tool, pack, stage, info, named=str):
    """me_stream_pack --check for a staged chapter; `named` writes a path as the machine of the tool knows it."""
    free = ["--free", *map(str, info["free"])] if info.get("free") else []
    return [*tool, *table(stage, named), "--check", named(pack), "--stage", info["id"], named(stage), *free, "--cap", CAP]


def make(game, src, chapter, host, stage, chunks):
    info = packs(game)[chapter]
    rows = list(info["rows"])
    if info.get("row_file"):
        rows += (src / info["row_file"]).read_text(encoding="utf-8").split()
    free = ["--free", *map(str, info["free"])] if info.get("free") else []
    if chunks.exists():
        shutil.rmtree(chunks)
    pack = stage / "levels.vlp.new"
    # Optional reflections use a separate stream. VLP3 is identical with the flag off.
    mirrors = any(stage.glob("E*/scene/mirrors.tsv"))
    subprocess.run([host / "me_stream_cook", *table(stage), info["id"], stage, chunks, *info["cook"], "--verify"], check=True)
    subprocess.run([host / "me_stream_pack", *table(stage), info["id"], chunks, pack, *rows, *free, "--cap", CAP], check=True)
    subprocess.run(check_command([host / "me_stream_pack"], pack, stage, info), check=True)
    shutil.copyfile(chunks / "levels.reach", stage / "levels.reach")
    pack.replace(stage / "levels.vlp")
    (stage / "levels.mirror").unlink(missing_ok=True)
    if mirrors:
        subprocess.run([host / "me_mirror_pack", stage / "levels.vlp", chunks, stage, stage / "levels.mirror"], check=True)
    ahead = (src / info["ahead"]).read_bytes().replace(b"\r\n", b"\n")
    (stage / "E0/stream-ahead.txt").write_bytes(ahead)
    (stage / "E0/stream-units.txt").write_bytes(b"8192\n")


if __name__ == "__main__":
    file, chapter, host, stage, chunks = sys.argv[1:]
    game, host, stage = json.loads(Path(file).read_text(encoding="utf-8")), Path(host), Path(stage)
    if chunks == "--check":
        sys.exit(subprocess.run(check_command([host / "me_stream_pack"], stage / "levels.vlp", stage, packs(game)[chapter])).returncode)
    make(game, Path(file).resolve().parents[1], chapter, host, stage, Path(chunks))
