#!/usr/bin/env python3
"""Tabulate loaded audio actions, their Kismet event chains, and WAV levels.

Input TSVs come from amr_world --audio-activation-audit. All paths and events
are taken from the loaded data; this tool neither activates nor edits anything.
Per-voice levels are measured before final s16 quantization over the full WAV.
"""
import argparse
import csv
import json
import math
import re
import struct
import wave
from collections import defaultdict, deque
from pathlib import Path


def read(path):
    nodes, reverse = {}, defaultdict(list)
    events, actions, packages = defaultdict(list), defaultdict(list), {}
    tracks, matinees = defaultdict(list), []
    for line in path.read_text(encoding="utf-8").splitlines():
        row = line.split("\t")
        if row[0] == "object":
            nodes[row[2]] = {"tick": int(row[1]), "class": row[3],
                             **dict(x.split("=", 1) for x in row[4:] if "=" in x)}
        elif row[0] == "edge":
            reverse[row[5]].append({"source": row[2], "output": int(row[3]),
                                    "label": row[4], "input": int(row[6])})
        elif row[0] == "event":
            events[row[2]].append(int(row[1]))
        elif row[0] == "activation":
            actions[row[2]].append(int(row[1]))
        elif row[0] == "package":
            packages[row[2]] = int(row[1])
        elif row[0] == "track":
            tracks[row[2]].append({"time": float(row[4]), "cue": row[5]})
        elif row[0] == "matinee":
            matinees.append((row[2], row[3]))
    for name, node in nodes.items():
        if "InterpTrackSound" not in node["class"]:
            continue
        node["keys"] = tracks[name]
        for op, data in matinees:
            if name.startswith(data + "."):
                reverse[name].append({"source": op, "output": -1,
                                      "label": "Matinee sound keys", "input": -1})
    return nodes, reverse, events, actions, packages


def roots(name, nodes, reverse):
    queue = deque([(name, [])])
    seen, result = set(), []
    while queue:
        at, chain = queue.popleft()
        if at in seen:
            continue
        seen.add(at)
        node = nodes.get(at, {})
        if "SeqEvent_" in node.get("class", ""):
            result.append({"event": at, "event_name": node.get("EventName", ""),
                           "class": node["class"], "chain": chain})
        else:
            queue.extend((edge["source"], [edge] + chain) for edge in reverse[at])
    return result


def db(value):
    return 20 * math.log10(value / 32767) if value else "-inf"


def levels(log, wav):
    with wave.open(str(wav)) as stream:
        count = stream.getnframes()
        channels = stream.getnchannels()
        samples = struct.unpack("<" + "h" * (count * channels), stream.readframes(count))
    voices = {}
    for line in log.read_text(encoding="utf-8").splitlines():
        if not line.startswith("level voice "):
            continue
        row = dict(re.findall(r"(\w+)=([^ ]+)", line))
        voice = voices.setdefault(row["id"] + ":" + row["leaf"], {
            "asset": row["asset"], "first_tick": int(row["tick"]),
            "last_tick": 0, "sum": [0., 0.], "peak": [0., 0.]})
        voice["last_tick"] = int(row["tick"])
        for c, label in enumerate(("l", "r")):
            voice["sum"][c] += float(row["rms_" + label]) ** 2 * int(row["frames"])
            voice["peak"][c] = max(voice["peak"][c], float(row["peak_" + label]))
    for voice in voices.values():
        voice["rms_dbfs"] = [db(math.sqrt(x / count)) for x in voice.pop("sum")]
        voice["peak_dbfs"] = [db(x) for x in voice.pop("peak")]
    total = {"frames": count, "rms_dbfs": [], "peak_dbfs": []}
    for c in range(channels):
        channel = samples[c::channels]
        total["rms_dbfs"].append(db(math.sqrt(sum(x * x for x in channel) / count)))
        total["peak_dbfs"].append(db(max(map(abs, channel), default=0)))
    return {"total": total, "voices": voices}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--route", required=True, type=Path)
    parser.add_argument("--pad", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--route-log", type=Path)
    parser.add_argument("--route-wav", type=Path)
    parser.add_argument("--pad-log", type=Path)
    parser.add_argument("--pad-wav", type=Path)
    args = parser.parse_args()
    route, pad = read(args.route), read(args.pad)
    args.out.mkdir(parents=True, exist_ok=True)
    nodes, reverse, events, actions, packages = route
    records = []
    with (args.out / "activation-census.csv").open("w", newline="", encoding="utf-8") as out:
        writer = csv.writer(out)
        writer.writerow(["object", "class", "cue", "event", "event_name", "route_event_ticks",
                         "pad_event_ticks", "route_action_ticks", "pad_action_ticks", "blocker", "chain"])
        for name, node in nodes.items():
            cls = node["class"]
            if "PlaySound" not in node and not any(x in cls for x in (
                    "PlayMusicTrack", "AmbientSound", "InterpTrackSound")):
                continue
            cue = node.get("PlaySound", node.get("music_cue", node.get("component_cue", "None")))
            if "keys" in node:
                cue = json.dumps(node["keys"], separators=(",", ":"))
            waiting = roots(name, nodes, reverse)
            if "AmbientSound" in cls:
                waiting = [{"event": "native level adoption", "event_name": "bAutoPlay",
                            "class": "native", "chain": []}]
            if not waiting:
                waiting = [{"event": "no incoming event chain", "event_name": "",
                            "class": "none", "chain": []}]
            records.append({"object": name, "fields": node, "roots": waiting,
                            "route_activations": actions[name], "pad_activations": pad[3][name]})
            for root in waiting:
                event = root["event"]
                rt, pt = events[event], pad[2][event]
                if "AmbientSound" in cls:
                    blocker = ("no component SoundCue" if cue == "None" else
                               "autoplay at adoption; audibility follows attenuation/cue graph")
                    rt = [node["tick"]]
                    pt = [pad[0].get(name, {}).get("tick", "not loaded")]
                elif "InterpTrackSound" in cls:
                    blocker = "Matinee sound-key playback unimplemented (foley/dialogue/SFX, no music beds)"
                    if not rt and not pt:
                        blocker += "; parent event also does not fire"
                elif actions[name] or pad[3][name]:
                    blocker = "activated; cue payload / targets / attenuation determine audibility"
                elif not rt and not pt:
                    blocker = "waiting for authored event; it does not fire in either replay"
                else:
                    unvisited = [x["source"] for x in root["chain"]
                                 if x["source"] != event and not actions[x["source"]]
                                 and not pad[3][x["source"]]]
                    blocker = "branch not traversed: " + " -> ".join(unvisited)
                    if not unvisited:
                        blocker += "; selected another output; required " + ", ".join(
                            x["source"] + " [" + x["label"] + "]" for x in root["chain"])
                writer.writerow([name, cls, cue, event, root["event_name"], rt, pt,
                                 actions[name], pad[3][name], blocker,
                                 json.dumps(root["chain"], separators=(",", ":"))])
    summary = {"packages": packages, "objects": records}
    for mode in ("route", "pad"):
        log, wav = getattr(args, mode + "_log"), getattr(args, mode + "_wav")
        if log and wav:
            summary[mode + "_levels"] = levels(log, wav)
    (args.out / "activation-census.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    print(f"{len(packages)} packages, {len(records)} audio objects; wrote {args.out}")


if __name__ == "__main__":
    main()
