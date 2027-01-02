"""Everything that a factory of a chapter can make, every loose actor of the physics and every actor with a skeleton is cooked.

    python loose_meshes.py PACKAGES TABLE CHAPTER CHARACTERS [SCENE ...]

PACKAGES holds the plain level packages, TABLE is the one of tools/me_chapter_table.py, CHARACTERS the cooked characters
of the chapter. A static mesh stands in the assets.tsv of one of the SCENE folders. The packages say what must be there,
not the cook. An actor with a skeleton needs a row in one cast-*.tsv of CHARACTERS, whatever its role: the cook gives one
to each of them in the zones it was asked for, so a level that it did not see has none. Exit code 1 names each mesh that is missing, 2 is an input error.
"""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from me_audit import read_package  # noqa: E402
from me_scene import Cursor  # noqa: E402

HAS_STACK = 0x0200000000000000
TEMPLATE = 0x200 | 0x400  # a class default or an archetype


def object_tag(package, export, name):
    """The object that a property of an export names: positive for an export, negative for an import, 0 without it."""
    r = Cursor(package.data[export.start:export.start + export.size], export.start)
    if export.flags & HAS_STACK:
        node, _, _, _, count = r.read("iiQII")
        r.take(count * 12 + (4 if node else 0))
    start = r.p
    # A component names its template first: a class, and a name when it has one.
    for skip in (4, 12) if package.class_name(export).endswith("Component") else (0,):
        try:
            r.p = start + skip + 4  # and the number of the object on the net
            count, found = scan(package, r, name)
        except (IndexError, ValueError, struct.error):
            continue
        if count or not skip:
            return found
    if skip:
        return 0
    raise ValueError(f"cannot read the properties of {export.name}")


def scan(package, r, name):
    count = found = 0
    while True:
        tag, number = r.read("II")
        if package.names[tag] == "None" and not number:
            return count, found
        count += 1
        kind, _, size, _ = r.read("4I")
        kind = package.names[kind]
        r.take({"StructProperty": 8, "BoolProperty": 4}.get(kind, 0))
        value = r.take(size)
        if package.names[tag] == name and kind in ("ObjectProperty", "ComponentProperty"):
            found, = struct.unpack("<i", value)


def named(package, index):
    return package.at(index).name if index > 0 else package.imports[-index - 1]


def wanted(package):
    """Yields (kind, export number, name of the mesh, whether it is static)."""
    for number, export in enumerate(package.exports, 1):
        if export.flags & TEMPLATE or export.name.startswith("Default__"):
            continue
        kind = package.class_name(export)
        # The class of ActorFactoryStaticMesh is static: only a level can place one, so nothing is made in play.
        if "ActorFactory" in kind and not kind.startswith("SeqAct") and kind != "ActorFactoryStaticMesh":
            for field in ("SkeletalMesh", "StaticMesh"):
                if mesh := object_tag(package, export, field):
                    yield "factory", number, named(package, mesh), field == "StaticMesh"
        elif kind == "KAsset":
            part = object_tag(package, export, "SkeletalMeshComponent")
            mesh = part > 0 and object_tag(package, package.at(part), "SkeletalMesh")
            if not mesh:
                raise ValueError(f"{export.name} #{number} has no mesh")
            yield "placed", number, named(package, mesh), False


def missing(level, wants, cast, files, static):
    """`cast`: (level, number) to (file, mesh, kind) of cast.list. `static`: the static meshes of the scenes, or None when none was given."""
    for kind, number, mesh, is_static in wants:
        what = f"{level} #{number} {kind} {mesh}"
        if is_static:
            if static is None or mesh.lower() not in static:
                yield f"{what}: no static mesh in the scenes"
            continue
        file, found, listed = cast.get((level.lower(), number), ("", "", ""))
        if not file:
            yield f"{what}: not in cast.list"
        elif listed != kind or found.lower().rsplit(".", 1)[-1] != mesh.lower():
            yield f"{what}: cast.list has {listed} {found}"
        elif file not in files:
            yield f"{what}: no file {file}"


def not_cooked(level, package, rows):
    """The actors with a skeleton that no table of the cook names. `rows`: the pairs (level, number) of all its tables."""
    for number, export in enumerate(package.exports, 1):
        kind = package.class_name(export)
        if "SkeletalMeshActor" in kind and "Factory" not in kind and not export.flags & TEMPLATE and (level.lower(), number) not in rows:
            yield f"{level} #{number} {kind} {export.name}: in no cast-*.tsv"


def levels(table, chapter):
    on = False
    for row in (line.split("\t") for line in table.read_text(encoding="utf-8").splitlines()):
        if row[0] == "chapter":
            on = row[1] == chapter
            if on:
                yield row[3]
        elif on and row[0] == "level":
            yield row[1]


def main(argv):
    if len(argv) < 4:
        print(__doc__, file=sys.stderr)
        return 2
    try:
        packages, table, chapter, characters = Path(argv[0]), Path(argv[1]), argv[2], Path(argv[3])
        plain = {p.stem.lower(): p for p in packages.glob("*.upk")}
        names = list(dict.fromkeys(levels(table, chapter)))
        if not names:
            raise ValueError(f"no chapter {chapter} in {table}")
        rows = (line.split("\t") for line in (characters / "cast.list").read_text(encoding="utf-8").splitlines())
        cast = {(r[0].lower(), int(r[1])): (r[2], r[3], r[4]) for r in rows}
        files = {p.name for p in characters.iterdir()}
        tables = (line.split("\t") for p in characters.glob("cast-*.tsv") for line in p.read_text(encoding="utf-8").splitlines()[1:])
        rows = {(r[0].lower(), int(r[5])) for r in tables}
        static = {line.split("\t")[3].lower().rsplit(".", 1)[-1] for scene in argv[4:]
                  for line in (Path(scene) / "assets.tsv").read_text(encoding="utf-8").splitlines() if line.startswith("mesh\t")} if argv[4:] else None
        count, red = 0, []
        for name in names:
            package = read_package(plain[name.lower()])
            wants = list(wanted(package))
            count += len(wants)
            red += [*missing(name, wants, cast, files, static), *not_cooked(name, package, rows)]
    except (OSError, KeyError, IndexError, ValueError) as e:
        print("loose meshes:", repr(e), file=sys.stderr)
        return 2
    for line in red:
        print("RED    ", line)
    print(f"{chapter}: {len(names)} levels, {count} meshes that a factory makes or the physics moves, {len(rows)} actors in the cast, {len(red)} red")
    return 1 if red else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
