"""Everything that the program of this commit can show is in the package, or the release stops.

    python3 complete.py SRC OUT GAME LANGUAGE...
    python3 complete.py --chapter sp02 OUT LANGUAGE...    a package of one chapter, on top of a release

The game goes on without its films, its menus or its pedestrians and leaves one line in a log, so a package without
them looks well on the host. This asks SRC what its cooks can make, GAME (the PC game) which films it plays, and OUT for
the files. LANGUAGE: the languages with voices on the card. Exit code 1 names each thing that is missing.
"""
import csv
import hashlib
import os
import sys
import zlib
from pathlib import Path

BANKS = ("audio", "sp01_z0/audio", "sp01_z2/audio", "sp01b/audio")
CROWDS = ("sp01b/characters", "sp01_z0/scene/characters")
MARKS = ("sp00/characters", *CROWDS)


def filled(path):
    return path.is_file() and path.stat().st_size > 0


def films_of_the_game(game):
    """The films that the settings of the game name: before a chapter, while it loads, at the start and at the title."""
    text = next(p for p in (game / "TdGame/Config").iterdir() if p.name.lower() == "defaultengine.ini").read_text(encoding="cp1252")
    story, others = set(), {"attract_movie"}
    section = ""
    for line in text.splitlines():
        line = line.split(";")[0].strip()
        if line.startswith("["):
            section = line.strip("[]").lower()
        elif "=" in line:
            key, value = (part.strip().lower() for part in line.lstrip("+").split("=", 1))
            if section == "loadmovies":
                story.add(value)
            elif section == "tdgame.tdgameengine" and key in ("defaultloadgamemovie", "startupmovies"):
                others.add(value)
    return story, others


def films(out, game, languages):
    story, others = films_of_the_game(game)
    if not story:
        yield "films: the settings of the game name none before a chapter"
    table = out / "films/films.tsv"
    if not filled(table):
        yield "films: films/films.tsv is not there"
        return
    with open(table, encoding="utf-8", newline="") as f:
        rows = list(csv.DictReader(f, delimiter="\t"))
    spoken = {}
    for r in rows:
        if filled(out / "films" / r["file"]):
            spoken.setdefault(r["name"], set()).add(r["language"])
        else:
            yield f"films: {r['file']} is not there"
    for name in sorted(story | others):
        if name not in spoken:
            yield f"films: {name} is not there"
        elif "-" not in spoken[name]:
            for language in languages:
                if language not in spoken[name]:
                    yield f"films: {name} has no voices in {language}"
    for name in sorted(spoken):
        if name.startswith("loading") and not filled(out / "films" / f"{name}.film"):
            yield f"films: {name}.film, which shows while a level loads, is not there"


def voices(out, languages, banks=BANKS):
    if not languages:
        yield "voices: no language"
    for bank in banks:
        sounds = {}
        for language in languages:
            missing = [n for n in ("audio.vap", "audio.vst") if not filled(out / bank / language / n)]
            for name in missing:
                yield f"voices: {bank}/{language}/{name} is not there"
            if not missing:
                with open(out / bank / language / "audio.vap", "rb") as f:
                    sounds.setdefault(hashlib.file_digest(f, "sha256").hexdigest(), []).append(language)
        for same in sounds.values():
            if len(same) > 1:
                yield f"voices: {bank} speaks the same in {' and '.join(same)}"


def menus(out):
    for name in ("menus.meup", "languages.txt", "menus/TdMainMenu.upk", "menus/alc3.sources", "menus/A_HUD.upk",
                 "menus/TdMainMenu_Audio0.upk", "menus/audio/audio.vap", "menus/city/TdMainMenu.vsc",
                 "menus/city/TdMainMenu.vsc.vsl", "menus/city/textures.vtp"):
        if not filled(out / name):
            yield f"menus: {name} is not there"
    root = out / "menus"
    for folder in (root, *sorted(root.glob("*/"))):
        packages = sorted(folder.glob("*.upk"))
        if not packages and folder != root:
            continue
        stamp = folder / "me-boot.id"
        data = stamp.read_bytes() if filled(stamp) and stamp.stat().st_size == 65 else b""
        if data[64:] != b"\n" or any(c not in b"0123456789abcdef" for c in data[:64]):
            yield f"menus: invalid or missing {stamp.relative_to(out)}"
        for package in packages:
            blob = package.with_suffix(".amb")
            if not filled(blob):
                yield f"menus: {blob.relative_to(out)} is not there"


def settings(out, game, languages):
    """No chapter and no menu starts without the settings of the PC game, and the texts stand beside them."""
    for part, start in (("Engine", "base"), ("TdGame", "default")):
        names = [p for p in (game / part / "Config").glob("*") if p.name.lower().startswith(start) and p.suffix.lower() == ".ini"]
        if not names:
            yield f"settings: the PC game has none in {part}/Config"
        for name in sorted(names):
            copy = out / "game" / part / "Config" / name.name
            if not copy.is_file() or copy.read_bytes() != name.read_bytes():
                yield f"settings: game/{part}/Config/{name.name} is not the one of the PC game"
    for language in dict.fromkeys(["INT", *languages]):
        if not any((out / "game/TdGame/Localization" / language).glob("*.*")):
            yield f"settings: no texts in {language}"


def reach(out, chapter="sp01b"):
    """The draw distances of the level pack. The game draws everything without them, or with those of other scenes, and only the log says so."""
    path = out / chapter / "levels.reach"
    data = path.read_bytes() if path.is_file() else b""
    if data[:4] != b"VDR1" or len(data) < 12:
        yield f"draw distances: {chapter}/levels.reach is not there"
        return
    count = int.from_bytes(data[4:8], "little")
    named = {data[12 + 32 * i:44 + 32 * i] for i in range(count)}
    scenes = {hashlib.sha256(p.read_bytes()).digest() for p in out.glob(chapter + "/E*/scene/*.vsc")}
    if not named or named != scenes:
        yield f"draw distances: {chapter}/levels.reach is of other scenes"


def screens(out):
    """The films of televisions and computers. Without its file a screen shows one still picture, or nothing at all."""
    for table in sorted(out.glob("sp*/E*/scene/materials.tsv")):
        where = table.relative_to(out).as_posix().split("/scene/")[0]
        for row in table.read_text(encoding="utf-8").splitlines():
            name, *_, rule = row.split("\t")
            if "=non-2D texture" in rule:
                yield f"screens: {where} {name} has a film that the cook did not get"
            for word in rule.split():
                if word.startswith("film=") and not filled(table.parents[2] / "screens" / f"{word[5:]}.film"):
                    yield f"screens: {where} {name}: {word[5:]}.film is not there"
                elif word.startswith("diagnostic=film-"):
                    yield f"screens: {where} {name}: {word}"


def patterns(out, parts=("sp01b/E*", "sp01_z*")):
    """The surfaces whose pattern stands apart. Without the lists of the private data the cook makes the usual, blurred pictures."""
    for part in parts:
        if not any("pattern-apart" in t.read_text(encoding="utf-8") for t in out.glob(part + "/scene/materials.tsv")):
            yield f"patterns: no material of {part} has its pattern apart, so the cook had no list (ME_NO_PATTERNS=1: accept that)"


def transfer(out, parts):
    """Pictures for the sRGB sampler, when the configuration asks for them (SCENE_OPTIONS). Bits 0 and 2 of byte 7 of a VTX1 file say so."""
    def sampler(path):
        with path.open("rb") as f:
            head = f.read(8)
        return len(head) == 8 and head[7] & 5 == 5
    if "--srgb-textures" in os.environ.get("SCENE_OPTIONS", "").split():
        for part in parts:
            if not any(sampler(p) for p in (out / part).rglob("*.vtex")):
                yield f"textures: no picture of {part} is for the sRGB sampler, but SCENE_OPTIONS asks for it"


def crowd(out, folders=CROWDS):
    for folder in folders:
        rows = out / folder / "crowd.list"
        meshes = [r.split("\t") for r in rows.read_text(encoding="utf-8").splitlines() if r.startswith("mesh\t")] if filled(rows) else []
        if not meshes:
            yield f"crowd: {folder}/crowd.list names no body"
        for row in meshes:
            if len(row) < 3 or not filled(out / folder / row[2]):
                yield f"crowd: {folder}/{row[2] if len(row) > 2 else '?'} is not there"


def particles(out):
    rows = out / "particles/looks.tsv"
    looks = [r.split("\t") for r in rows.read_text(encoding="utf-8").splitlines()[1:]] if filled(rows) else []
    if not looks:
        yield "particles: particles/looks.tsv names no picture"
    for look in looks:
        if len(look) < 3 or not filled(out / "particles/textures" / look[1]):
            yield f"particles: {look[1] if len(look) > 1 else '?'} is not there"


def marks(out, folders=MARKS):
    """The pictures of the bullet marks: a sheet for each chapter, and a table that gives at least one cell."""
    for folder in folders:
        table = out / folder / "marks.tsv"
        rows = [r.split("\t") for r in table.read_text(encoding="utf-8").splitlines()] if filled(table) else []
        if not any(len(r) == 2 and r[1].isdigit() for r in rows):
            yield f"marks: {folder}/marks.tsv names no picture"
        for row, sheet in (("sheet", "marks.vtex"), ("shines", "shines.vtex")):
            if (row == "sheet" or any(r[0] == row for r in rows)) and not filled(out / folder / sheet):
                yield f"marks: {folder}/{sheet} is not there"


def placed(out):
    """Each large placed actor needs a dedicated row, even when two actors share a file."""
    row, capacity = 1200, 40  # kPropVertices and kMaxProps of Sp01VitaCharacters
    for table in sorted(out.rglob("characters/cast.list")):
        sizes, dedicated = {}, 0
        for cells in (line.split("\t") for line in table.read_text(encoding="utf-8").splitlines()):
            if len(cells) < 5 or cells[4] not in ("placed", "factory"):
                continue
            file = table.parent / cells[2]
            name = f"placed bodies: {file.relative_to(out).as_posix()} ({cells[3]})"
            if file not in sizes:
                head = file.read_bytes()[:20] if filled(file) else b""
                if head[:4] != b"VSK1" or len(head) < 20:
                    yield name + " is not there"
                    sizes[file] = 0
                else:
                    sizes[file] = int.from_bytes(head[16:20], "little")
            if sizes[file] <= row:
                continue
            if cells[4] == "factory":
                yield f"{name} has {sizes[file]} vertices, a row holds {row}"
            else:
                dedicated += 1
        if dedicated > capacity:
            yield f"{table.relative_to(out).as_posix()} needs {dedicated} dedicated prop rows, only {capacity} exist"


def zones(folder):
    """Every zone folder and live set of the table of the chapter is there with its list and the packages of its levels."""
    count, live, packages = 0, 0, {p.name for p in folder.glob("[EL]*/plain/*.upk")}
    for row in (folder / "chapter.tsv").read_text(encoding="utf-8").splitlines() if filled(folder / "chapter.tsv") else []:
        key, *cells = row.split("\t")
        count, live = count + (int(cells[3]) if key == "chapter" else 0), live + (key == "live")
        if key == "level" and len(cells) > 1 and cells[0] + ".upk" not in packages:
            yield f"zones: no package of {cells[0]}"
    if not count:
        yield "zones: chapter.tsv is not there or names no zone"
    for zone in [f"E{i}" for i in range(count)] + [f"L{i}" for i in range(live)]:
        levels = (folder / zone / "zone.levels").read_text().split() if filled(folder / zone / "zone.levels") else []
        if not levels:
            yield f"zones: {zone}/zone.levels is not there"
        for level in levels:
            if level + ".upk" not in packages:
                yield f"zones: no package of {level}, asked by {zone}"
    for name in ("levels.vlp", "E0/stream-ahead.txt", "E0/stream-units.txt", "characters/cast.list", "characters/celeste.vsk"):
        if not filled(folder / name):
            yield f"zones: {name} is not there"


def weapons(out, folder="sp01b/characters"):
    """How many guards hold each weapon. Without this list every weapon row of the renderer takes the largest one."""
    rows = out / folder / "weapons.list"
    if not filled(rows):
        yield f"weapons: {folder}/weapons.list is not there"
        return
    paths = rows.parent / "weapon-paths.list"
    if not filled(paths):
        yield f"weapons: {folder}/weapon-paths.list is not there"
        return
    indexed = set()
    for row in paths.read_text(encoding="utf-8").splitlines():
        file, _, path = row.partition("\t")
        if file in indexed or not path or len(path.split()) != 1:
            yield f"weapons: invalid mesh path entry for {file}"
        indexed.add(file)
    for vsk in sorted(rows.parent.glob("weapon-*.vsk")):
        if "." not in vsk.stem and vsk.name not in indexed:
            yield f"weapons: no mesh path for {vsk.name}"
    for row in rows.read_text(encoding="utf-8").splitlines():
        if not filled(rows.parent / row.split("\t")[0]):
            yield f"weapons: {row.split(chr(9))[0]} is not there"


def bodies(folder):
    """Every man that the levels make has a body, and a shield when he carries one. bodies.list names them."""
    rows = folder / "bodies.list"
    if not filled(rows):
        yield f"bodies: {folder.parent.name}/characters/bodies.list is not there"
        return
    for row in rows.read_text(encoding="utf-8").splitlines():
        cells = row.split("\t")
        for name in [cells[2], *(c for c in cells[4:] if c != "-")]:
            if not filled(folder / name):
                yield f"bodies: {name} is not there"


def edge_animations(out):
    """Startup ignores both packs if the Edge index is missing or stale."""
    identities = []
    for folder, shared in (("plain", 1), ("sp01_z0/plain", 0)):
        root = out / folder
        path, stamp = root / "animations.anp", root / "me-boot.id"
        if not filled(path) or not filled(stamp):
            yield f"animations: missing {folder}/animations.anp or me-boot.id"
            continue
        with path.open("rb") as f:
            header = f.read(240)
            count = int.from_bytes(header[8:12], "little")
            rows = f.read(40 * count) if count <= 8192 else b""
        if (len(header) != 240 or header[:4] != b"ANP1" or int.from_bytes(header[4:8], "little") != shared
                or header[16:80] != stamp.read_bytes().strip() or len(rows) != 40 * count
                or zlib.crc32(header[:12] + bytes(4) + header[16:] + rows) != int.from_bytes(header[12:16], "little")):
            yield f"animations: invalid index or stamp in {folder}/animations.anp"
            continue
        identities.append(header[80:])  # core revision and three common package digests
    if len(identities) == 2 and identities[0] != identities[1]:
        yield "animations: Edge and shared packs disagree"


def check(src, out, game, languages):
    missing = [*voices(out, languages), *placed(out)]
    if (src / "tools/me_animation_pack.h").is_file():
        missing += edge_animations(out)
    if (src / "tools/me_cook_films.py").is_file():
        missing += films(out, game, languages)
    if (src / "tools/me_cook_menus.cpp").is_file():
        missing += [*menus(out), *settings(out, game, languages)]
    if (src / "src/vita/draw_reach.h").is_file():
        missing += reach(out)
    if (src / "tools/me_cook_particles.cpp").is_file():
        missing += particles(out)
    if (src / "tools/me_screens.h").is_file():
        missing += screens(out)
    if (src / "tools/me_spread_layer.h").is_file() and os.environ.get("ME_NO_PATTERNS") != "1":  # the switch of cook.sh
        missing += patterns(out)
    missing += transfer(out, ("sp01b", "sp01_z0", "sp01_z2"))
    if '"--crowd"' in (src / "tools/me_cook_characters.cpp").read_text(encoding="utf-8"):
        missing += crowd(out)
    if '"--marks"' in (src / "tools/me_cook_characters.cpp").read_text(encoding="utf-8"):
        missing += marks(out)
    if '"--check-weapons"' in (src / "tools/me_cook_characters.cpp").read_text(encoding="utf-8"):
        missing += weapons(out)
    if (src / "src/host/me_view_material.h").is_file():
        missing += bodies(out / "sp01b/characters")
    return missing


STARTUP = {"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame", "TdSharedContent", "TdSpContent"}


def named_in(path):
    """{row: names} of a table of chapters."""
    found = {}
    for row in path.read_text(encoding="utf-8").splitlines() if filled(path) else []:
        key, *cells = row.split("\t")
        found.setdefault(key, []).append(cells)
    return {key: {cells[2] if key == "chapter" else cells[0] for cells in rows} for key, rows in found.items()}


def loose(folder, survey):
    """The table of the card names each level with movement volumes and each package that is no level. The game opens a *.volumes.alc
    only for a level with such a row: without it no ladder works, and nothing says so. `survey`: the table of me_campaign_survey.py."""
    table, wanted = named_in(folder / "chapter.tsv"), named_in(survey)
    if not table:
        return  # zones() says it
    if not wanted:
        yield "table: the survey of the chapter is not there"
    files = {p.name.removesuffix(".volumes.alc") for p in folder.glob("[EL]*/collision/*.volumes.alc")}
    packages = {p.stem for p in folder.glob("[EL]*/plain/*.upk")} - STARTUP - table.get("chapter", set()) - table.get("level", set())
    for key, there, what in (("volumes", files, "movement volumes"), ("asset", packages, "package")):
        named = table.get(key, set())
        for name in sorted((there | wanted.get(key, set())) - named):
            yield f"table: chapter.tsv has no row \"{key}\" for {name}"
        for name in sorted(named - there):
            yield f"table: chapter.tsv names {name}, no {what} of it"


def main(argv):
    survey = Path(argv.pop(argv.index("--survey") + 1)) if "--survey" in argv else Path()
    argv = [a for a in argv if a != "--survey"]
    if argv[1:2] == ["--chapter"] and len(argv) > 4:
        chapter, out, languages = argv[2], Path(argv[3]), argv[4:]
        people = chapter + "/characters"
        crowds = out / people / "crowd.list"
        nobody = crowds.is_file() and not crowds.stat().st_size  # the cook looked, and the chapter has no pedestrian
        missing = [*voices(out, languages, (chapter + "/audio",)), *reach(out, chapter), *zones(out / chapter), *loose(out / chapter, survey), *placed(out),
                   *screens(out), *transfer(out, (chapter,)), *([] if nobody else crowd(out, (people,))), *marks(out, (people,)), *weapons(out, people),
                   *bodies(out / people)]
        for line in missing:
            print("RED    ", line)
        print(f"package of {chapter}: {len(missing)} things missing, languages {' '.join(languages)}")
        return 1 if missing else 0
    if len(argv) < 5:
        print(__doc__, file=sys.stderr)
        return 2
    missing = check(*map(Path, argv[1:4]), argv[4:])
    for line in missing:
        print("RED    ", line)
    print(f"package: {len(missing)} things missing, languages {' '.join(argv[4:])}")
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
