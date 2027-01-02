"""The manifest beside each recording of the PC game: what the game was, and what was switched on.

launch.py writes NAME.manifest.json beside NAME.csv. `gate.py night` refuses a recording without it, or with
sound, films or PhysX off (tools/gates/scenes.py, refusal).

PhysX needs a proof that the switch reaches the picture. Record one tape with a `shot` three times, twice with
PhysX on and once with `--physx off`, then:
    python manifest.py DATA ON.manifest.json ON-AGAIN.manifest.json OFF.manifest.json
It writes DATA/physx-view.json, and later recordings of the same program carry it.
"""
import hashlib
import json
import struct
import sys
from pathlib import Path

VIEW = "physx-view.json"


def digest(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while block := f.read(1 << 20):
            h.update(block)
    return h.hexdigest()


def folder_digest(folder, cache):
    """Names and contents of a folder. The result is kept while names, sizes and times stay the same."""
    files = sorted(p for p in Path(folder).rglob("*") if p.is_file())
    if not files:
        return None
    seen = [[p.relative_to(folder).as_posix(), p.stat().st_size, p.stat().st_mtime_ns] for p in files]
    if cache.is_file():
        old = json.loads(cache.read_text(encoding="utf-8"))
        if old["files"] == seen:
            return old["sha256"]
    h = hashlib.sha256()
    for p, (name, _, _) in zip(files, seen):
        h.update(f"{name}\0{digest(p)}\n".encode())
    cache.write_text(json.dumps({"files": seen, "sha256": h.hexdigest()}), encoding="utf-8")
    return h.hexdigest()


def path_of(recording):
    return Path(recording).with_suffix(".manifest.json")


def write(recording, data, exe, switches, tape, hz, physx, started, exit_code):
    """Beside one recording, for all its tables. `switches` are those the game was started with."""
    recording, words = Path(recording), {s.split("=")[0].lower() for s in switches}
    tables = [p for p in sorted(recording.parent.glob(recording.stem + ".*")) if p.suffix in (".csv", ".tsv")
              and p.stat().st_mtime >= started] if recording.parent.is_dir() else []
    if not tables:
        return None
    view = data / VIEW
    view = json.loads(view.read_text(encoding="utf-8")) if view.is_file() else {}
    m = {"files": {p.name: digest(p) for p in tables}, "exe": exe,
         "movies": folder_digest(data / "game/TdGame/Movies", data / "movies.sha256.json"),
         "startup_movies": "-nostartupmovies" not in words, "sound": "-nosound" not in words,
         "physx": physx, "physx_view": view if view.get("exe") == exe else {},
         "hz": hz, "switches": list(switches), "tape": digest(tape), "started": started, "exit": exit_code,
         "shots": {p.name: digest(p) for p in sorted(recording.parent.glob("*.bmp")) if p.stat().st_mtime >= started}}
    path_of(recording).write_text(json.dumps(m, indent=1), encoding="utf-8")
    return m


def changed(a, b):
    """The share of the pixels that differ by more than 8 of 255 in one colour."""
    pictures = []
    for path in (a, b):
        raw = Path(path).read_bytes()
        start, (wide, high), bits = struct.unpack_from("<I", raw, 10)[0], struct.unpack_from("<ii", raw, 18), struct.unpack_from("<H", raw, 28)[0]
        if raw[:2] != b"BM" or bits not in (24, 32):
            raise ValueError(f"{path} is no 24 or 32 bit BMP")
        step, row = bits // 8, (wide * bits // 8 + 3) // 4 * 4
        pictures.append(((wide, abs(high), bits), [raw[start + y * row + x * step:start + y * row + x * step + 3]
                                                  for y in range(abs(high)) for x in range(wide)]))
    if pictures[0][0] != pictures[1][0]:
        raise ValueError("pictures of two sizes")
    pairs = list(zip(pictures[0][1], pictures[1][1]))
    return sum(any(abs(p - q) > 8 for p, q in zip(a, b)) for a, b in pairs) / len(pairs)


def prove_view(data, on, again, off):
    """The view that the switch changes: more than two runs with the switch on differ among themselves."""
    files = [Path(p) for p in (on, again, off)]
    runs = [json.loads(p.read_text(encoding="utf-8")) for p in files]
    if [m["physx"] for m in runs] != [True, True, False]:
        raise ValueError("the runs must have PhysX on, on and off")
    if any(m[k] != runs[0][k] for m in runs for k in ("exe", "tape", "hz", "switches")):
        raise ValueError("the runs differ in more than the PhysX switch")
    for name in sorted(set(runs[0]["shots"]) & set(runs[1]["shots"]) & set(runs[2]["shots"])):
        pictures = [p.parent / name for p in files]
        if [digest(p) for p in pictures] != [m["shots"][name] for m in runs]:
            continue  # another run wrote over the picture
        noise, switch = changed(pictures[0], pictures[1]), changed(pictures[0], pictures[2])
        if switch > max(.005, 4 * noise):
            view = {"exe": runs[0]["exe"], "name": name, "on": runs[0]["shots"][name], "off": runs[2]["shots"][name],
                    "changed": round(switch, 4), "noise": round(noise, 4)}
            (Path(data) / VIEW).write_text(json.dumps(view, indent=1), encoding="utf-8")
            return view
    raise ValueError("no shot changes with the switch")


if __name__ == "__main__":
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    print(prove_view(Path(sys.argv[1]), *sys.argv[2:]))
