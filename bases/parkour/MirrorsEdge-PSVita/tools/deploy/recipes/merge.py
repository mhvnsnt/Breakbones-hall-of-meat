"""merge.py OUT FOLDER...: the zone folders of a chapter, each cooked in its own directory, as hard links in one folder.

A file that two of them made must be the same. A texture may have fewer levels of detail in one: the longer one stays.
Every zone must have come with its scene and the levels of detail of the scene."""
import os
import pathlib
import re
import struct
import sys


def link(p, q):
    q.parent.mkdir(parents=True, exist_ok=True)
    if q.exists():
        if p.read_bytes() == q.read_bytes():
            return
        assert p.suffix == '.vtex', (p, q)
        x, y = p.read_bytes(), q.read_bytes()
        small, big = (x, y) if len(x) < len(y) else (y, x)
        i = struct.unpack_from('<I', small, 24 + struct.unpack_from('<H', small, 14)[0])[0]
        assert small[:8] == big[:8] and big.endswith(small[i:]), (p, q)
        if len(x) > len(y):
            q.unlink()
            os.link(p, q)  # keep the full mip chain
        return
    os.link(p, q)


out, *folders = map(pathlib.Path, sys.argv[1:])
for folder in folders:
    zones = [z for z in folder.iterdir() if re.fullmatch(r"[EL]\d+", z.name)]
    assert zones, folder
    for part in [*zones, folder / "textures", folder / "screens"]:
        if part in zones and (part.name[0] == "E" or (part / "scene").exists()):
            assert next((part / "scene").glob("*.vsc.vsl"), None), part
        for p in part.rglob('*'):
            if p.is_file():
                link(p, out / p.relative_to(folder))
