"""Take the pictures of the films that stand on surfaces (class TextureMovie) out of the player's packages, for the cook of the levels.

  python me_screen_frames.py <output> PACKAGE.upk ... [--ffmpeg ffmpeg]

The packages are plain (me_unpack.py). One file for each film, <path of the object>.frames in lower case: "MSR1", width, height, pictures,
pictures a second (float), looping, starts by itself, all little endian, then RGB pictures. They are large (119 MB for 20 s) and only for
the cook: me_sp01_cook --screens <output>. The output is a part of the player's data: it never goes into a repository.
"""
import argparse
import struct
import subprocess
from pathlib import Path


def tables(d):
    """Names, imports (name, class, outer) and exports (name, class index, outer, offset, size) of a plain package of the game."""
    at = 16 + struct.unpack_from("<I", d, 12)[0]
    _, name_count, name_at, export_count, export_at, import_count, import_at, _ = struct.unpack_from("<8I", d, at)
    names, q = [], name_at
    for _ in range(name_count):
        n, = struct.unpack_from("<i", d, q)
        q += 4
        size = -2 * n if n < 0 else n
        names.append(d[q:q + size].decode("utf-16le" if n < 0 else "latin1").rstrip("\0"))
        q += size + 8
    text = lambda n, number: names[n] + (f"_{number - 1}" if number else "")
    imports, exports, q = [], [], import_at
    for _ in range(import_count):
        row = struct.unpack_from("<7i", d, q)
        q += 28
        imports.append((text(row[5], row[6]), names[row[2]], row[4]))
    q = export_at
    for _ in range(export_count):
        cls, _, outer, name, number, _ = struct.unpack_from("<6i", d, q)
        size, offset = struct.unpack_from("<ii", d, q + 32)
        q += 40
        q += 4 + 12 * struct.unpack_from("<i", d, q)[0] + 4
        q += 4 + 4 * struct.unpack_from("<i", d, q)[0] + 20
        exports.append((text(name, number), cls, outer, offset, size))
    return names, imports, exports


def films(path):
    """(path, bytes of the Bink file, looping, starts by itself) of each film in the package."""
    d = path.read_bytes()
    if b"TextureMovie" not in d:
        return
    names, imports, exports = tables(d)
    kind = lambda v: imports[-v - 1][0] if v < 0 else exports[v - 1][0] if v else ""

    def full(v):
        parts = []
        while v:
            row = exports[v - 1] if v > 0 else imports[-v - 1]
            parts.append(row[0])
            v = row[2]
        return ".".join(reversed(parts))

    def flag(body, name):
        # A bool that is not written has the default of the class: true for both.
        if name not in names:
            return True
        at = body.find(struct.pack("<ii", names.index(name), 0))
        return at < 0 or bool(struct.unpack_from("<i", body, at + 24)[0])

    for i, (name, cls, _, offset, size) in enumerate(exports):
        if kind(cls) != "TextureMovie" or name.startswith("Default__"):
            continue
        body = d[offset:offset + size]
        at = body.find(b"BIK")
        if at < 0:
            raise SystemExit(f"{path.name}: {full(i + 1)} holds no film")
        length = struct.unpack_from("<I", body, at + 4)[0] + 8
        if at + length > len(body):
            raise SystemExit(f"{path.name}: {full(i + 1)} is cut")
        head = body[:at]
        yield full(i + 1), body[at:at + length], flag(head, "Looping"), flag(head, "AutoPlay")


def main():
    args = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    args.add_argument("output", type=Path)
    args.add_argument("packages", type=Path, nargs="+")
    args.add_argument("--ffmpeg", default="ffmpeg")
    args = args.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    seen = {}
    for package in args.packages:
        for name, film, loops, starts in films(package):
            key = name.lower()
            if key in seen:
                if seen[key] != (film, loops, starts):
                    raise SystemExit(f"{package.name}: another film has the name {name}")
                continue
            seen[key] = (film, loops, starts)
            pictures, _, _, width, height, rate, scale = struct.unpack_from("<7I", film, 8)
            target, part = args.output / f"{key}.frames", args.output / f"{key}.part"
            if target.is_file():
                continue
            source = args.output / f"{key}.bik"
            source.write_bytes(film)
            run = subprocess.run([args.ffmpeg, "-v", "error", "-threads", "2", "-i", str(source), "-pix_fmt", "rgb24", "-f", "rawvideo", "-"],
                                 stdout=subprocess.PIPE, check=True)
            source.unlink()
            count, rest = divmod(len(run.stdout), width * height * 3)
            if rest or not count or abs(count - pictures) > 1:
                raise SystemExit(f"{name}: {count} pictures of {pictures}")
            with part.open("wb") as out:
                out.write(b"MSR1" + struct.pack("<3IfII", width, height, count, rate / scale, loops, starts))
                out.write(run.stdout)
            part.replace(target)
            print(f"{name}: {width}x{height}, {count} pictures, {rate / scale:.3f} a second, loops {int(loops)}, starts {int(starts)}")


if __name__ == "__main__":
    main()
