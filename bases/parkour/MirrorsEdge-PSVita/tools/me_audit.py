"""Read-only GOG header survey and independent script/level census."""
import argparse
import io
import struct
from collections import Counter
from pathlib import Path
from typing import NamedTuple

from me_unpack import Summary, check, expand


class Export(NamedTuple):
    kind: int
    name: str
    start: int
    size: int
    outer: int
    archetype: int
    flags: int


class Package(NamedTuple):
    data: memoryview
    names: list
    imports: list
    roots: list
    exports: list

    def class_name(self, export):
        kind = export.kind
        check(-len(self.imports) <= kind <= len(self.exports), "bad class index")
        if kind < 0:
            return self.imports[-kind - 1]
        return self.exports[kind - 1].name if kind else "Class"

    def at(self, index):
        check(1 <= index <= len(self.exports), f"not a local export: {index}")
        return self.exports[index - 1]


def read_package(path):
    plain = io.BytesIO()
    with path.open("rb") as f:
        expand(f, plain)
    plain.seek(0)
    s = Summary(plain)
    data = plain.getbuffer()

    def word(at):
        return struct.unpack_from("<i", data, at)[0]

    names = []
    p = s.name_at
    for _ in range(s.names):
        n = word(p)
        size = n if n >= 0 else -2 * n
        text = bytes(data[p + 4:p + 4 + size])
        names.append(text.decode("latin1" if n >= 0 else "utf-16-le").rstrip("\0"))
        p += size + 12
    check(p == s.import_at and p + 28 * s.imports == s.export_at, "table boundary mismatch")
    imports = []
    roots = []
    for _ in range(s.imports):
        imports.append(names[word(p + 20)])
        if not word(p + 16):
            roots.append(imports[-1])
        p += 28
    exports = []
    for _ in range(s.exports):
        kind, name, size, start = word(p), word(p + 12), word(p + 32), word(p + 36)
        check(0 <= start <= start + size <= len(data), "bad export extent")
        flags, = struct.unpack_from("<Q", data, p + 24)
        exports.append(Export(kind, names[name], start, size, word(p + 8), word(p + 20), flags))
        count = word(p + 40)
        check(0 <= count <= 65536, "bad component count")
        p += 48 + 12 * count
        net = word(p)
        check(0 <= net <= 4096, "bad generation count")
        p += 24 + 4 * net
    check(p == s.depends_at, "export table boundary mismatch")
    return Package(data, names, imports, roots, exports)


def census(path):
    pkg = read_package(path)
    data = pkg.data
    counts = Counter()
    for export in pkg.exports:
        name, start, size = export.name, export.start, export.size
        cls = pkg.class_name(export)
        counts[cls] += 1
        if cls not in ("Function", "Class", "State", "ScriptStruct"):
            continue
        # This census deliberately does not use the runtime's script walker.
        header = 36 if cls == "Class" else 44
        length, = struct.unpack_from("<i", data, start + header - 4)
        end = start + header + length
        check(length >= 0 and end <= start + size, f"{name}: script extent")
        if length:
            check(data[end - 1] == 0x53, f"{name}: missing EndOfScript")
            counts["scripts"] += 1
            counts["bytes"] += length
        if cls == "Function":
            native, _, flags = struct.unpack_from("<HBI", data, end)
            check(end + 15 + (2 if flags & 0x40 else 0) == start + size,
                  f"{name}: function tail mismatch")
            if flags & 0x400:
                counts["native"] += 1
                counts["indexed"] += bool(native)
    return counts, pkg.roots


def audit(root):
    formats, extensions, locales = Counter(), Counter(), Counter()
    for path in root.rglob("*"):
        if not path.is_file():
            continue
        suffix = path.suffix.lower()
        extensions[suffix] += 1
        if "_loc_" in path.stem.lower():
            locales[path.stem.rsplit("_", 1)[1].upper()] += 1
        if suffix not in (".u", ".upk", ".umap", ".me1"):
            continue
        with path.open("rb") as f:
            try:
                s = Summary(f)
            except (ValueError, struct.error) as error:
                raise ValueError(f"{path}: {error}") from error
        formats[s.version, s.engine, s.cooker, s.compression] += 1
    check(extensions[".u"] and (root / "TdGame.u").is_file(), "expected TdGame/CookedPC")
    print("files:", dict(sorted(extensions.items())), "TFC:", extensions[".tfc"])
    print("little-endian (version/licensee, engine, cooker, compression):", dict(sorted(formats.items())))
    print("LOC:", dict(sorted(locales.items())))
    for directory in (root.parent, root.parent.parent / "Engine"):
        print(directory.name, "ini:", len(list((directory / "Config").glob("*.ini"))),
              "localization:", sorted(p.name for p in (directory / "Localization").glob("*") if p.is_dir()))
    for path in sorted(root.glob("*.u")):
        counts, roots = census(path)
        fields = ("Class", "Function", "State", "scripts", "bytes", "native", "indexed")
        print(path.name, " ".join(f"{k}={counts[k]}" for k in fields), "roots:", ",".join(roots))
    for path in sorted((root / "Maps" / "SP00").glob("Tutorial_*.me1")):
        counts, _ = census(path)
        fields = ("World", "Level", "Sequence", "StaticMesh", "StaticMeshComponent",
                  "Texture2D", "LightMapTexture2D")
        print(path.name, " ".join(f"{k}={counts[k]}" for k in fields))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cooked", type=Path)
    audit(parser.parse_args().cooked)
