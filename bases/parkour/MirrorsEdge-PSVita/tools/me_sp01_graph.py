"""Extract the GOG SP01 persistent graphs and materialize host audit inputs."""
import argparse
import csv
import hashlib
import os
import re
import struct
import subprocess
import tempfile
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from me_audit import read_package
from me_scene import Cursor, fields, scalar
from me_unpack import Summary, blocks, check, unpack

MIB = 1 << 20


def text(data):
    r = Cursor(data)
    n, = r.read("i")
    value = r.take(n if n >= 0 else -2*n)
    check(r.p == len(data), "trailing FString data")
    return bytes(value).decode("latin1" if n >= 0 else "utf-16-le").rstrip("\0")


def objects(data):
    count, = struct.unpack_from("<I", data)
    return struct.unpack(f"<{count}i", data[4:])


def strings(data):
    r = Cursor(data)
    result = []
    for _ in range(r.u32()):
        start = r.p
        size, = r.read("i")
        r.take(size if size >= 0 else -2 * size)
        result.append(text(data[start:r.p]))
    check(r.p == len(data), "trailing string array data")
    return result


class Graph:
    def __init__(self, path, strict=True):
        self.name = path.stem
        self.pkg = read_package(path)
        self.kind = {i: self.pkg.class_name(e) for i, e in enumerate(self.pkg.exports, 1)}
        self.nodes = {}
        for i, kind in self.kind.items():
            if kind.startswith(("SeqAct_", "SeqEvent_", "SeqEvt_", "SeqVar_")) or kind in (
                    "TdCheckpoint", "WorldInfo", "LevelStreamingKismet", "LevelStreamingVolume"):
                e = self.pkg.at(i)
                r = Cursor(self.pkg.data[e.start:e.start + e.size])
                if e.flags & 0x0200000000000000:
                    node, _, _, _, count = r.read("iiQII")
                    r.take(count * 12 + (4 if node else 0))
                r.take(4)  # NetIndex
                self.nodes[i] = self.tags(r)
        world, = self.of_type("WorldInfo")
        self.levels = {i: self.name_of(self.nodes[i]["PackageName"])
                       for i in objects(self.nodes[world].get("StreamingLevels", bytes(4)))}
        self.descriptors = {i: self.name_of(self.nodes[i]["PackageName"])
                            for i in self.of_type("LevelStreamingKismet")}
        # Levels that WorldInfo lists and no descriptor names, or the reverse.
        self.unaccounted = sorted(set(self.levels.values()) ^ set(self.descriptors.values()))
        check(not strict or not self.unaccounted, "unaccounted streaming package")
        self.incoming = defaultdict(list)
        for i, node in self.nodes.items():
            for output in self.structs(node.get("OutputLinks")):
                for link in self.structs(output.get("Links")):
                    target = scalar(link, "LinkedOp")
                    if target:
                        self.incoming[target].append((i, text(output["LinkDesc"]),
                                                      scalar(link, "InputLinkIdx")))

    def of_type(self, kind):
        return [i for i, k in self.kind.items() if k == kind]

    def name_of(self, data):
        index, number = struct.unpack("<II", data)
        return self.pkg.names[index] + (f"_{number - 1}" if number else "")

    def tags(self, r):
        # Nested Kismet links and level/name combos are tagged structs. Unlike
        # ordinary fields(), retain bool payloads (not included in tag Size).
        tags = {}
        while True:
            name = self.name_of(r.take(8))
            if name == "None":
                return tags
            kind = self.name_of(r.take(8))
            size, index = r.read("II")
            if kind == "StructProperty":
                r.take(8)
            value = r.take(4 if kind == "BoolProperty" else size)
            if index == 0:
                tags[name] = value

    def structs(self, data):
        if data is None:
            return []
        r = Cursor(data)
        result = [self.tags(r) for _ in range(r.u32())]
        check(r.p == len(data), "trailing struct array data")
        return result

    def describe(self, i):
        node = self.nodes.get(i, {})
        label = [self.kind.get(i, "?") + "#" + str(i)]
        for key in ("ObjComment", "CheckpointName", "NextLevelName", "NextCheckpointName"):
            if key in node:
                label.append(text(node[key]).replace("\n", " ").replace("\r", " "))
        if "EventName" in node and self.name_of(node["EventName"]) not in label:
            label.append(self.name_of(node["EventName"]))
        if self.kind.get(i) == "SeqAct_TdCheckpoint":
            if scalar(node, "skipSaveToDisk"):
                label.append("skipSaveToDisk")
            for pin in self.structs(node["VariableLinks"]):
                for var in objects(pin.get("LinkedVariables", bytes(4))):
                    ref = scalar(self.nodes.get(var, {}), "ObjValue")
                    if self.kind.get(ref) == "TdCheckpoint":
                        label.append(self.describe(ref))
        if "Originator" in node and scalar(node, "Originator"):
            label.append(self.describe(scalar(node, "Originator")))
        return ":".join(label)

    def report(self, out, prefix):
        print(f"\n{self.name}: {len(self.levels)} sublevels", file=out)
        for i, name in sorted(self.levels.items()):
            print(f"  #{i} {name}", file=out)
        for i in self.descriptors.keys() - self.levels.keys():
            print(f"  #{i} duplicate outside WorldInfo: {self.descriptors[i]}", file=out)
        for i in self.of_type("LevelStreamingVolume"):
            node = self.nodes[i]
            refs = objects(node["StreamingLevels"])
            check(set(refs) == {j for j in self.levels if "EditorStreamingVolumes" in self.nodes[j]
                                and i in objects(self.nodes[j]["EditorStreamingVolumes"])},
                  "asymmetric volume binding")
            print(self.describe(i), self.name_of(node["Usage"]), "disabled=", scalar(node, "bDisabled"),
                  *refs, file=out)
        checkpoints = sorted(self.of_type("TdCheckpoint"), key=lambda i: (
            not scalar(self.nodes[i], "DefaultCheckpoint"), scalar(self.nodes[i], "CheckpointWeight")))
        zones = {}
        for i in checkpoints + self.of_type("SeqAct_StreamingZone"):
            node = self.nodes[i]
            levels = tuple(objects(node["StreamingLevels"]))
            key = frozenset(levels)
            check(len(key) == len(levels) and key <= self.levels.keys(), "bad level array")
            zone = zones.setdefault(key, prefix + str(len(zones)))
            if i in checkpoints:
                pos = ",".join(f"{v:.2f}" for v in struct.unpack("<fff", node["Location"]))
                print(zone, self.describe(i), "weight=", scalar(node, "CheckpointWeight"),
                      "default=", scalar(node, "DefaultCheckpoint"), "xyz=", pos, file=out)
            else:
                check({s.lower() for s in strings(node["Levels"])} ==
                      {self.levels[j].lower() for j in levels}, "streaming name array mismatch")
                print(zone, self.describe(i), file=out)
        manifests = {}
        for refs, zone in zones.items():
            manifests[zone] = [self.name] + [name for j, name in self.levels.items() if j in refs]
            print(zone, *manifests[zone], file=out)
        print("Outside checkpoint/zone arrays:", *(name for j, name in self.levels.items()
                                                  if not any(j in refs for refs in zones)), file=out)
        for i in self.of_type("SeqAct_MultiLevelStreaming"):
            combos = self.structs(self.nodes[i]["Levels"])
            for item in combos:
                check(self.descriptors[scalar(item, "Level")].lower() == self.name_of(item["LevelName"]).lower(),
                      "level name/descriptor mismatch")
            print(self.describe(i), *(self.name_of(c["LevelName"]) for c in combos), file=out)
        # Follow input pins, not editor comments. Include gates and switches
        # upstream of the operations, without pretending every branch executes.
        pending = [i for i in self.nodes if self.kind[i] in (
            "SeqAct_MultiLevelStreaming", "SeqAct_StreamingZone", "SeqAct_TdBlockWhileLoading",
            "SeqAct_TdLevelCompleted", "SeqAct_TdCheckpoint")]
        seen = set()
        while pending:
            i = pending.pop()
            if i in seen:
                continue
            seen.add(i)
            pins = self.structs(self.nodes[i].get("InputLinks"))
            if not self.incoming[i] and self.kind[i] == "SeqAct_StreamingZone":
                print(self.describe(i), "no incoming output pin", file=out)
            for src, output, index in self.incoming[i]:
                print(self.describe(src), f"[{output}] ->", self.describe(i),
                      f"[{index}:{text(pins[index]['LinkDesc'])}]", file=out)
                pending.append(src)
        return manifests

    def edge_transition(self, zones):
        # Replay only the persistent authored impulses, not player motion or
        # async completion. Refuse a graph that no longer matches this route.
        changes = {}
        for i in self.of_type("SeqAct_MultiLevelStreaming"):
            check(len(self.incoming[i]) == 1, "unexpected streaming inputs")
            source, output, index = self.incoming[i][0]
            check(index in (0, 1), "unexpected streaming pin")
            names = {self.descriptors[scalar(item, "Level")] for item in self.structs(self.nodes[i]["Levels"])}
            changes[i] = source, output, index, names
        load, = [i for i, (_, _, index, _) in changes.items() if index == 0]
        release, output, _, added = changes[load]
        intro, = [i for i in changes if i not in (load, release)]
        check(output == "Finished" and changes[release][2] == changes[intro][2] == 1,
              "expected release before load")
        check(self.name_of(self.nodes[changes[intro][0]]["EventName"]) == "IntroCS_Finished",
              "unexpected intro release event")
        z0, z1, z2 = (set(zones[f"zone{i}"]) for i in range(3))
        bridge = z1 - changes[release][3]
        check(z0 - changes[intro][3] == z1 and bridge | added == z2 and bridge == z1 & z2,
              "Kismet deltas disagree with checkpoint arrays")
        return bridge


def stream_view(source, target):
    # StreamInstancer reads a two-byte latent field instead of the PC four.
    # All Edge arrivals have empty state stacks and no saved instruction.
    # Point only these staged exports at NetIndex; keep bulk offsets, object
    # indices, tags and the original package bodies entirely unchanged.
    with source.open("rb") as f:
        summary = Summary(f)
    check(not summary.compression, "stream view needs an expanded package")
    data = bytearray(source.read_bytes())
    at = summary.export_at
    stack_flag = 0x0200000000000000
    count = 0
    for _ in range(summary.exports):
        flags, size, start, components = struct.unpack_from("<QIII", data, at + 24)
        if flags & stack_flag:
            check(size >= 32 and start + size <= len(data), "short actor body")
            node, state, mask, _, stack, offset = struct.unpack_from("<iiQIIi", data, start)
            check(node and node == state and mask == (1 << 64) - 1 and not stack and offset == -1,
                  f"{source.name}: non-empty state frame")
            struct.pack_into("<QII", data, at + 24, flags ^ stack_flag, size - 28, start + 28)
            count += 1
        at += 48 + components * 12
        generations, = struct.unpack_from("<I", data, at)
        at += 24 + generations * 4
    check(at == summary.depends_at and count, "unexpected streaming package layout")
    target.write_bytes(data)
    print(f"{target.name}: stream view {count} empty state frames")


def texture_view(source, dest):
    """Make inline LZO bulk readable by the map texture reader, outside the boot pack."""
    with source.open("rb") as f:
        summary = Summary(f)
    pkg = read_package(source)
    data = bytearray(pkg.data)
    at = summary.export_at
    for export in pkg.exports:
        if pkg.class_name(export) == "Texture2D":
            _, r = fields(pkg, export)
            start = len(data)
            data.extend(r.data[:r.p])
            check(r.read("3I") == (0, 0, 0) and r.u32() == r.base + r.p, "bad loose SourceArt")
            count = r.u32()
            check(0 < count <= 32, "bad loose mip count")
            data.extend(struct.pack("<5I", 0, 0, 0, len(data) + 16, count))
            for _ in range(count):
                flags, raw, stored, offset = r.read("4I")
                check(flags == 0x10 and offset == r.base + r.p and 0 < raw <= 1 << 28,
                      "expected inline LZO mip")
                data.extend(struct.pack("<4I", 0, raw, raw, len(data) + 16))
                for block in blocks(bytes(r.take(stored)), raw):
                    data.extend(block)
                data.extend(r.take(8))  # width, height
            check(r.p == len(r.data), "unexpected loose texture tail")
            struct.pack_into("<II", data, at + 32, len(data) - start, start)
        components, = struct.unpack_from("<I", data, at + 40)
        at += 48 + components * 12
        generations, = struct.unpack_from("<I", data, at)
        at += 24 + generations * 4
    check(at == summary.depends_at, "loose export table mismatch")
    target = dest / "texture-views" / hashlib.sha256(pkg.data).hexdigest()
    target.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=target, delete=False) as out:
        tmp = Path(out.name)
    try:
        tmp.write_bytes(data)
        os.replace(tmp, target / source.name)
    finally:
        tmp.unlink(missing_ok=True)


def prepare_chapter(data, dest, chapter, assets=()):
    """Expand the retail WorldInfo inventory. ChapterSpec selects ordered sets at cook time.

    chapter is an id such as sp01a, or the name of a persistent map. assets are the loose
    packages that the levels need besides the startup ones."""
    cooked = data / "game/TdGame/CookedPC"
    persistent = {"sp01a": "Edge_p", "sp01b": "Escape_p", "sp02": "Stormdrain_p"}.get(chapter, chapter)
    path, = (cooked / "Maps").glob(f"SP0*/{persistent}.me1")
    root = path.parent
    graph = Graph(path, strict=chapter != persistent)
    plain = dest / "plain"
    for script in ("Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame",
                   "TdSharedContent", "TdSpContent"):
        unpack(cooked / (script + ".u"), plain)
    if chapter == persistent:
        loose = {p.stem.lower(): p for p in cooked.rglob("*.upk")}
        for name in assets:
            unpack(loose[name.lower()], plain)
            if name == "FX_TextureGeneric":
                texture_view(plain / "FX_TextureGeneric.upk", dest)
    elif chapter != "sp01a":
        unpack(cooked / "Effects/FX_TextureGeneric.upk", plain)
        texture_view(plain / "FX_TextureGeneric.upk", dest)
    if chapter == "sp02":
        unpack(cooked / "Audio/int/A_VO_SP_Static.upk", plain)
    files = {path.stem.lower(): path for path in root.glob("*.me1")}
    for level in (persistent, *graph.levels.values()):
        unpack(files[level.lower()], plain)  # Keep disk spelling, including _bac.


def prepare(data, dest, edge_only=False):
    cooked = data / "game/TdGame/CookedPC"
    root = cooked / "Maps/SP01"
    dest.mkdir(parents=True, exist_ok=True)
    edge = Graph(root / "Edge_p.me1")
    with (dest / "graph.txt").open("w", encoding="utf-8") as out:
        zones = edge.report(out, "zone")
        check(set.union(*(set(v) for v in zones.values())) == {edge.name, *edge.levels.values()},
              "sublevel outside Edge checkpoint closures")
        for label, refs in (("bridge", edge.edge_transition(zones)),
                            ("overlap", set(zones["zone1"]) | set(zones["zone2"]))):
            zones[label] = [edge.name] + [n for n in edge.levels.values() if n in refs]
            print(label, *zones[label], file=out)
        if not edge_only:
            escape = Graph(root / "Escape_p.me1")
            zones.update(escape.report(out, "escape"))
        for name, levels in zones.items():
            (dest / (name + ".levels")).write_text("\n".join(levels) + "\n", encoding="utf-8")
    files = {path.stem.lower(): path for path in root.glob("*.me1")}
    scripts = ("Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame",
               "TdSharedContent", "TdSpContent")
    for script in scripts:
        unpack(cooked / (script + ".u"), dest / "plain")
    if not edge_only:
        unpack(cooked / "Effects/FX_TextureGeneric.upk", dest / "plain")
        texture_view(dest / "plain/FX_TextureGeneric.upk", dest)
    for name in sorted(set().union(*zones.values())):
        path = files[name.lower()]
        check(path.stem == name, f"case mismatch: {path.stem} vs {name}")
        unpack(path, dest / "plain")
    if edge_only:
        (dest / "stream").mkdir(exist_ok=True)
        for level in sorted(set(zones["zone2"]) - set(zones["zone0"])):
            name = level + ".upk"
            stream_view(dest / "plain" / name, dest / "stream" / name)
        for path in sorted(root.glob("Edge_*_LOC_*.upk")):
            if path.stem.rsplit("_", 1)[1].upper() in ("FRA", "INT"):
                unpack(path, dest / "loc")


def rows(path):
    with path.open(encoding="utf-8", newline="") as stream:
        return list(csv.DictReader(stream, delimiter="\t"))


def cdram_block(size):
    return ((size + 262143) // 262144) * 262144


def mip_saving(path):
    # What if the 256px diffuse cap became 128? Never shrink single-level
    # lightmap or sky pages, or remove the last available mip.
    with path.open("rb") as stream:
        header = stream.read(24)
        check(header[:4] == b"VTX1", f"bad VTX1: {path}")
        count, length = struct.unpack_from("<HH", header, 12)
        stream.seek(length, 1)
        saved = 0
        for _ in range(count - 1):
            _, size, w, h, _ = struct.unpack("<IIHHI", stream.read(16))
            if max(w, h) <= 128:
                break
            saved += (size + 15) // 16 * 16
        return saved


def budget(dest, zone):
    directory = dest / zone
    log = (dest / (zone + ".log")).read_text(encoding="utf-8")
    info = {key: int(value) for key, value in re.findall(r"(\w+)=(\d+)", log)}
    levels = rows(directory / "levels.tsv")
    check([r["level"] for r in levels] == (dest / (zone + ".levels")).read_text(encoding="utf-8").split(),
          f"{zone}: level manifest mismatch")
    total = Counter()
    for row in levels:
        total.update({k: int(v) for k, v in row.items() if k != "level"})
    tex = rows(directory / "textures.tsv")
    incomplete = "INCOMPLETE " in log
    check(not incomplete or zone.startswith("escape"), f"{zone}: failed Edge probe")
    check((incomplete or not info["unresolved"]) and not info["failures"] and info["adopted"] == total["actors"] and
          info["VTX1"] == len(tex) and info["arena"] == sum(int(t["arena"]) for t in tex),
          f"{zone}: incomplete audit")
    saved = sum(mip_saving(directory / t["file"]) for t in tex)
    sizes = (total["vertices"] * 24, total["triangles"] * 6)
    gpu = sum(map(cdram_block, sizes))
    # Model, not allocator telemetry. The scene file and decoded arrays coexist.
    user = info["graph_bytes"] + total["alc_ram"] + 2 * sum(sizes)
    stats = dict(zone=zone, incomplete=int(incomplete), levels=len(levels), **total)
    stats.update({k: info[k] for k in ("imports", "shells", "unresolved", "graph_bytes", "draws",
                                      "no_texture", "movers", "pages", "VTX1", "file_bytes", "arena")})
    stats.update(geometry=sum(sizes), user_model=user, gpu_static=gpu + cdram_block(info["arena"] + 16),
                 gpu_128=gpu + cdram_block(info["arena"] - saved + 16))
    assets = rows(directory / "objects.tsv")
    for kind in ("StaticMesh", "SkeletalMesh", "SoundNodeWave", "Texture2D", "LightMapTexture2D"):
        stats[kind] = len({r["path"].lower() for r in assets if r["class"] == kind})
    return stats


def gaps(directory):
    # register_pc_startup has internal linkage. Account for its explicit
    # bindings and both controller tilt wrappers without registering fake stubs.
    source = (Path(__file__).resolve().parents[1] / "src/core/me_world.cpp").read_text(encoding="utf-8")
    startup = set(re.findall(r'\{"(TdGame\.\w+\.\w+)",', source))
    startup.update("TdGame.TdPlayerController." + n for n in
                   re.findall(r'vm\.register_native\(owner \+ "(\w+)"', source))
    declarations = rows(directory / "natives.tsv")
    check(startup and startup <= {d["function"] for d in declarations}, "startup binding drift")
    missing = {d["function"] for d in declarations if d["player_bound"] == "0"} - startup
    groups = defaultdict(list)
    for row in rows(directory / "sites.tsv"):
        if row["function"] in missing:
            groups[row["function"]].append(row)
    result = {}
    evidence_rows = []
    for fn in sorted(missing):
        sites = groups[fn]
        rooted = [s for s in sites if s["root_caller"] == "1"]
        direct = [s for s in rooted if s["kind"] != "name"]
        evidence = "direct" if direct else "name" if rooted else "other" if sites else "declaration"
        sample = (direct or rooted or sites or [None])[0]
        result[fn] = evidence
        evidence_rows.append((fn, evidence, len(direct), len(rooted) - len(direct), len(sites),
                              sample["caller"] + "+" + sample["offset"] if sample else "-"))
    with (directory / "missing.tsv").open("w", encoding="utf-8", newline="") as stream:
        writer = csv.writer(stream, delimiter="\t", lineterminator="\n")
        writer.writerow(("function", "evidence", "direct", "name", "all_sites", "example"))
        writer.writerows(evidence_rows)
    return result


def report(dest, edge_only):
    zones = ["zone0", "zone1", "bridge", "zone2", "overlap"]
    if not edge_only:
        zones += sorted(p.stem for p in dest.glob("escape*.levels"))
    stats = [budget(dest, z) for z in zones]
    with (dest / "budget.tsv").open("w", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=stats[0].keys(), delimiter="\t", lineterminator="\n")
        writer.writeheader()
        writer.writerows(stats)
    with (dest / "report.txt").open("w", encoding="utf-8") as out:
        print("GOG 41238 / SP01 host probe. Not a gameplay trace or a device pass.", file=out)
        print("Map .me1 only; INT config, no _LOC_ overlays. See budget.tsv for exact bytes.", file=out)
        print("MiB: user = host graph + ALC arrays + two geometry copies; cap 365, other runtime costs excluded.",
              file=out)
        print("Static GPU = 24 B vertices + u16 indices + mip arena (256 KiB blocks). "
              "Plan against 88 of 128 MiB after a 40 MiB reserve; alt128 caps diffuse mips.", file=out)
        print("zone maps actors meshes LOD0 placedTris skel waves VTX1 arena ALC-RAM user GPU alt128", file=out)
        for s in stats:
            print(*(s[k] for k in ("zone", "levels", "actors", "meshes", "lod0", "triangles",
                                   "skeletal", "waves", "VTX1")),
                  *(f"{s[k]/MIB:.2f}" for k in ("arena", "alc_ram", "user_model", "gpu_static", "gpu_128")),
                  "INCOMPLETE" if s["incomplete"] else "", file=out)
        for s in stats:
            if s["incomplete"]:
                log = (dest / (s["zone"] + ".log")).read_text(encoding="utf-8")
                for failure in sorted(set(line for line in log.splitlines() if line.startswith("INCOMPLETE "))):
                    print(s["zone"], failure, file=out)
        print((dest / "graph.txt").read_text(encoding="utf-8"), file=out)
        print("TdGame gaps after player/startup bindings. Direct = final/index, name = ambiguous virtual/global,"
              " other = non-root caller only. No claim of dynamic execution.", file=out)
        for zone in zones:
            missing = gaps(dest / zone)
            print(zone, dict(Counter(missing.values())), file=out)
            if zone == "zone0":
                for kind in ("direct", "name"):
                    print(kind, *(n for n, k in missing.items() if k == kind), sep="\n  ", file=out)
        print("Per-zone: classes.tsv, objects.tsv, levels.tsv, textures.tsv, roots.txt, natives.tsv, "
              "sites.tsv and missing.tsv. See docs/ME_SP01.md for gates and rollout.", file=out)
        notes = Path(__file__).resolve().parents[1] / "docs/ME_SP01.md"
        if notes.is_file():
            _, heading, gates = notes.read_text(encoding="utf-8").partition("## Port gates")
            print("\n" + heading + gates, file=out)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("data", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--audit", type=Path, help="run host probe on prepared manifests")
    parser.add_argument("--report", action="store_true", help="summarize completed host probes")
    parser.add_argument("--edge-only", action="store_true", help="prepare SP01a + audio, or limit audit to SP01a")
    parser.add_argument("--chapter", choices=("sp01a", "sp01b", "sp02"),
                        help="prepare all source packages for me_sp01_cook --chapter")
    parser.add_argument("--jobs", type=int, default=1)
    parser.add_argument("--zones", nargs="+", help="limit the audit to these manifest stems")
    args = parser.parse_args()
    dest = args.output.resolve()
    check(not dest.is_relative_to(Path(__file__).resolve().parents[1]), "use an external output")
    if args.chapter:
        check(not (args.edge_only or args.audit or args.report or args.zones), "use --chapter for preparation only")
        prepare_chapter(args.data, dest, args.chapter)
        return
    if args.report:
        report(dest, args.edge_only)
        return
    if not args.audit:
        prepare(args.data, dest, args.edge_only)
        return
    manifests = sorted(p.stem for p in dest.glob("*.levels")
                       if not args.edge_only or not p.stem.startswith("escape"))
    check(manifests and set(args.zones or []) <= set(manifests), "prepare manifests first")

    def run(zone):
        log = dest / (zone + ".log")
        with log.open("wb") as stream:
            result = subprocess.run([args.audit, args.data, dest, zone], stdout=stream,
                                    stderr=subprocess.STDOUT, timeout=300)
        print(zone, result.returncode, log.read_text(encoding="utf-8").splitlines()[-1:], flush=True)
        return result.returncode

    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        failed = list(pool.map(run, args.zones or manifests))
    check(set(failed) <= {0, 3}, "audit failure: see per-zone logs")
    if 3 in failed:
        raise SystemExit("Incomplete SP01b data: see logs; --report can still summarize lower bounds")


if __name__ == "__main__":
    main()
