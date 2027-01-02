"""Compare the speed of two builds on the same console replays.

    python perf_check.py <logs of the reference build> <logs of the new build>

Each folder holds one entry per run: <route>.log, or a folder <route>/ with boot.log, flight.tsv and
frames.bin. <route>~<n> is one more pass of the same route, and the median counts. A folder is judged at
every place of the route: median and 90th percentile of the game tick, and the share of frames under 20 FPS;
and each zone must have frames and draws. Exit code 1 means the new build is slower, uses more memory, skipped an actor, missed
a route or a place, or did not finish. Exit code 2 is an input error. A single slow run may be noise: run the
route again before calling it a regression, and keep the reason either way.
A line of KNOWN is printed with its reason and is not red. A window with too few frames is GREY: printed, never green.

A window over its limit can be signed in <new logs>/signed.tsv, one line each: window, measure, highest value
over the reference, who, reason. The pilot signs up to 1 ms of the tick, the owner above.
"""
import argparse
import re
import statistics
import sys
from pathlib import Path

import frame_probe

# measure: (pattern, True when more is better, allowed change, unit)
MEASURES = {
    "fps": (rb"^scene frames \d+ in .*?([\d.]+) fps", True, .02, "fps"),
    "p99": (rb"^scene frames .*? p99 ([\d.]+)", False, .10, "ms"),
    "boot": (rb"total_boot_ms=([\d.]+)", False, .05, "ms"),
    "heap": (rb"heap_used=(\d+)", False, .02, "bytes"),
}
BAD = (rb"SP01 cast not drawn: .*", rb".*VM error:.*", rb"script error: .*", rb".*renderer failed.*", rb".*exception:.*")
# The gaps that are accepted for now, each with its reason. The whole line must be equal.
KNOWN = {}
# measure of a window: (allowed rise, unit). Two runs of one build differ by 0.3 ms and 0.3 points.
WINDOW = {"tick": (.5, "ms"), "tick_p90": (.5, "ms"), "slow": (1., "%")}
ENOUGH = 300  # frames of a window that is judged
SLOW_US = 1e6 / 20 + 1000
PILOT_MS = 1.


def window(rows):
    """The numbers of the frames of one place."""
    rows = frame_probe.played(rows)
    out = dict(frames=len(rows), draws=max((r["draws"] for r in rows), default=0))
    if rows:
        ticks = [r["tick"] / 1000 for r in rows]
        out.update(tick=statistics.median(ticks), tick_p90=frame_probe.percentile(ticks, 90),
                   slow=100 * sum(r["interval"] > SLOW_US for r in rows) / len(rows),
                   fps=1e6 * len(rows) / sum(r["interval"] for r in rows))
    return out


def recorded(run):
    """The windows of a run folder, and why the run does not count as finished."""
    table = (run / "flight.tsv").read_text(encoding="utf-8", errors="replace").splitlines() \
        if (run / "flight.tsv").is_file() else []
    last = table[-1].split("\t") if len(table) > 1 else [""]
    cut = [] if last[-1] in ("pass", "window") else [f"the run did not finish: {last[-1] or 'no end in flight.tsv'}"]
    if not (run / "frames.bin").is_file():
        return None, cut + ["no frames.bin"]
    try:
        rows = frame_probe.windows(run) if table else {}
    except (ValueError, KeyError) as e:
        return None, cut + [f"unreadable record: {e}"]
    out = {name: window(part) for name, part in rows.items()}
    route, record = int(last[0]) if last[0].isdigit() else 0, sum(len(c) for n, c in rows.items() if n[:5] == "zone ")
    if record + 60 < route:
        cut.append(f"frames.bin ends at frame {record} of {route}")
    return out, cut


def read(path):
    """One run: a log, or a folder with its boot.log."""
    data = (path / "boot.log" if path.is_dir() else path).read_bytes()
    out = {}
    for name, (pattern, *_) in MEASURES.items():
        found = [float(x) for x in re.findall(pattern, data, re.M)]
        if name in ("fps", "p99"):
            out["scenes_" + name] = found  # some builds write one line per zone
            found = [min(found) if name == "fps" else max(found)] if found else []
        out[name] = (max(found) if name == "heap" else found[0]) if found else None
    found = [m.decode("utf-8", "replace").strip() for p in BAD for m in re.findall(p, data)]
    out["bad"] = [line for line in found if line not in KNOWN]
    out["known"] = [line for line in found if line in KNOWN]
    out["windows"] = None
    if path.is_dir():
        out["windows"], cut = recorded(path)
        out["bad"] += cut
    return out


def entries(folder):
    """(route, path) of every run in a folder of logs."""
    found = [p for p in folder.iterdir() if p.suffix == ".log" or (p / "boot.log").is_file()]
    return [((p.stem if p.is_file() else p.name).partition("~")[0], p) for p in sorted(found)]


def middle(runs):
    """The median of each window measure over the passes. A place that one pass did not reach is no place."""
    runs = [r["windows"] for r in runs if r["windows"] is not None]
    names = [n for n in runs[0] if all(n in r for r in runs)] if runs else []
    out = {}
    for n in names:
        out[n] = {k: statistics.median(r[n][k] for r in runs) for k in runs[0][n] if all(k in r[n] for r in runs)}
        out[n]["frames"] = min(r[n]["frames"] for r in runs)
    return out if runs else None


def routes(folder):
    """The median of the passes of each route, and every bad line of any pass."""
    passes = {}
    for route, path in entries(folder):
        run = read(path)
        if run["fps"] is not None or run["bad"]:
            passes.setdefault(route, []).append(run)
    out = {}
    for route, runs in passes.items():
        out[route] = {"bad": [b for run in runs for b in run["bad"]],
                      "known": sorted({k for run in runs for k in run["known"]}), "passes": len(runs)}
        for name in MEASURES:
            values = [run[name] for run in runs if run[name] is not None]
            out[route][name] = statistics.median(values) if values else None
        for name in ("scenes_fps", "scenes_p99"):
            same = {len(run[name]) for run in runs}
            out[route][name] = [statistics.median(v) for v in zip(*(run[name] for run in runs))] if len(same) == 1 else []
        out[route]["windows"] = middle(runs)
    return out


def known(new):
    """The report of the accepted gaps in a result of routes()."""
    return [f"KNOWN {route}: {line} ({KNOWN[line]})" for route, run in new.items() for line in run["known"]]


def signatures(folder):
    """{(route, window, measure): (rise, who, reason)} of signed.tsv. A signature without a reason is an error."""
    path, out = folder / "signed.tsv", {}
    if not path.is_file():
        return out
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        route, name, measure, rise, who, reason = (line.split("\t") + [""] * 6)[:6]
        if measure not in WINDOW or who not in ("pilot", "owner") or not reason.strip():
            raise ValueError(f"signed.tsv: {line!r}")
        if who == "pilot" and WINDOW[measure][1] == "ms" and float(rise) > PILOT_MS:
            raise ValueError(f"signed.tsv: {name} {measure} {rise} ms needs the owner")
        out[route, name, measure] = float(rise), who, reason.strip()
    return out


def check(reference, new, signed=None):
    """Problems, and the lines of the report, for two results of routes()."""
    red, lines = [], []
    for route, old in reference.items():
        if old["fps"] is None:
            continue
        if route not in new:
            red.append(f"{route}: route not played")
            continue
        r, more = compare(route, old, new[route], signed or {})
        red += r
        lines += more
    return red, lines + known(new)


def compare(route, old, new, signed=None):
    red, lines = [f"{route}: {b}" for b in new["bad"]], []
    scenes = {n: (old["scenes_" + n], new["scenes_" + n]) for n in ("fps", "p99")}
    # A build with one line for the run cannot be compared with one line per zone: the windows judge those.
    paired = all(len(a) == len(b) for a, b in scenes.values())
    for name, (_, more, allowed, unit) in MEASURES.items():
        a, b = old[name], new[name]
        if a is None:
            continue
        if b is None:
            red.append(f"{route}: no {name} in the new log")
            continue
        pairs = [("", a, b)]
        if name in scenes:
            if not paired:
                continue
            many = len(scenes[name][0]) > 1
            pairs = [(f" scene {i}" if many else "", *p) for i, p in enumerate(zip(*scenes[name]), 1)]
        for where, a, b in pairs:
            change = (b - a) / a if a else 0.
            worse = -change if more else change
            lines.append(f"{route:10} {name + where:14} {a:14.2f} -> {b:14.2f} {unit:5} {change:+7.1%}")
            if worse > allowed:
                red.append(f"{route}: {name}{where} {a:g} -> {b:g} {unit} ({change:+.1%}, limit {allowed:.0%})")
    if not paired and (old["windows"] is None or new["windows"] is None):
        red.append(f"{route}: {len(scenes['fps'][1])} scenes counted, {len(scenes['fps'][0])} in the reference")
    r, more = compare_windows(route, old["windows"], new["windows"], signed or {})
    return red + r, lines + more


def compare_windows(route, old, new, signed):
    if new is not None:
        empty = [f"{route}: {n}: no {k}" for n, w in new.items() for k in ("frames", "draws")
                 if not w[k] and (n.startswith("zone ") or w["frames"])]
    if old is None:
        return ([], []) if new is None else (empty, [f"GREY {route}: the reference has no frame record, no place is compared"])
    if new is None:
        return [f"{route}: no frame record, the reference has one"], []
    red, lines = empty, []
    for name, a in old.items():
        b = new.get(name)
        if b is None:
            red.append(f"{route}: {name} was not reached")
            continue
        if not a["frames"] or not b["frames"]:
            continue
        if name.startswith("zone "):
            continue  # a zone holds a film and a fight in parts that vary: its places are judged, not the mix
        text = " ".join(f"{m} {a[m]:.2f} -> {b[m]:.2f}" for m in WINDOW)
        text += f" fps {a['fps']:.1f} -> {b['fps']:.1f}"
        if min(a["frames"], b["frames"]) < ENOUGH:
            lines.append(f"GREY {route}: {name}: {a['frames']} and {b['frames']} frames are too few to judge: {text}")
            continue
        lines.append(f"{route:10} {name:20} {text}")
        for m, (allowed, unit) in WINDOW.items():
            rise = b[m] - a[m]
            if rise <= allowed:
                continue
            limit, who, reason = signed.get((route, name, m), (0, "", ""))
            if rise <= limit:
                lines.append(f"SIGNED {route}: {name}: {m} {rise:+.2f} {unit} by the {who}: {reason}")
            else:
                red.append(f"{route}: {name}: {m} {a[m]:.2f} -> {b[m]:.2f} {unit} ({rise:+.2f}, limit {allowed:g}), "
                           f"{a['fps']:.1f} -> {b['fps']:.1f} FPS")
    return red, lines


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("reference", type=Path)
    p.add_argument("new", type=Path)
    a = p.parse_args(argv)
    try:
        old = routes(a.reference) if a.reference.is_dir() else {}
        if not old or not a.new.is_dir():
            raise ValueError("no route log to compare")
        red, lines = check(old, routes(a.new), signatures(a.new))
    except (OSError, ValueError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 2
    print("\n".join(lines))
    for line in red:
        print("RED", line)
    print(f"{len(old)} routes, {len(red)} red")
    return 1 if red else 0


if __name__ == "__main__":
    sys.exit(main())
