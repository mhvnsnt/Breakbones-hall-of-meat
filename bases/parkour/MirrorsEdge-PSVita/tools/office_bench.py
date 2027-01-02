#!/usr/bin/env python3
"""Read the Office QA runs using binary frame probes and display logs.

Use --plan to list the switch sequence. Each numbered directory under RUNS
contains boot.log, flight.tsv and the matching binary capture under frames/.

    python tools/office_bench.py RUNS --receipt RECEIPT.json
    python tools/office_bench.py --owner CAPTURE.bin CADENCE.log
"""
import argparse
import csv
import json
import re
import sys
from pathlib import Path
from statistics import median, fmean

import frame_probe as probe

OLD = (False, True, True, False, False, True)
FLAGS = ("mover", "skel", "names")
GROUPS = ("all",) + FLAGS


def plan(i):
    group = GROUPS[(i - 1) // 6]
    old = OLD[(i - 1) % 6]
    return group, "old" if old else "new", {k for k in FLAGS if old and group in (k, "all")}


def need(condition, reason):
    if not condition:
        raise ValueError(reason)


def scenes(path):
    # A pause can split one scene across chunks. Only a frame reset starts a new scene.
    runs = []
    for c in probe.read(path):
        need(c["scene"] == "Escape_p.vsc" and not c["lost"], "wrong map or lost probe records")
        rows = c["rows"]
        if not rows:
            continue
        if rows[0]["frame"] == 1:
            runs.append([])
        need(runs and rows[0]["frame"] == len(runs[-1]) + 1, "incomplete scene boundary")
        runs[-1].extend(rows)
    for run in runs:
        need(all(r["frame"] == i for i, r in enumerate(run, 1)), "noncontiguous probe frames")
    return runs


def climb(r):
    return 4100 <= r["x"] <= 4250 and 2000 <= r["y"] <= 2520 and 13000 <= r["z"] <= 13420


def median_ms(rows, key):
    return median(r[key] for r in rows) / 1000


def display_stats(office, clean, log):
    # The second review trims scene warm-up and the last frames before the swap.
    # Split at the approach to the ledge, so a different fight length shifts the split.
    segment = [r for r in clean if 20 <= r["frame"] <= len(office)-17]
    cut = next((i for i,r in enumerate(segment) if r["x"] <= 4250 and
                1000 <= r["y"] <= 2500 and r["z"] >= 12800), None)
    need(cut and cut >= 50 and len(segment)-cut >= 50, "missing climb approach")
    flips = []
    for line in log.splitlines():
        if line.startswith("render cadence "):
            for token in line.split()[2:]:
                frame, blank, time = map(int, token.split(","))
                if segment[0]["start"]-5000 <= time <= segment[-1]["start"]+80000:
                    flips.append((frame,blank,time))
    need(flips and all(b[0]==a[0]+1 and b[1]>a[1] and b[2]>a[2]
                       for a,b in zip(flips,flips[1:])), "missing or discontinuous E3 display cadence")
    rejected = {r["frame"] for r in office} - {r["frame"] for r in clean}
    blocked = [(r["start"],s["start"]) for r,s in zip(office,office[1:]) if r["frame"] in rejected]
    out = {}
    for key,rows in [("before",segment[:cut]),("rise",segment[cut:]),("whole",segment)]:
        gaps = [(b[1]-a[1],b[2]-a[2]) for a,b in zip(flips,flips[1:])
                if (key=="whole" or rows[0]["start"]<a[2]<b[2]<rows[-1]["start"])
                and not any(a[2]<end and b[2]>beg for beg,end in blocked)]
        need(len(gaps) >= .9*len(rows), "short "+key+" display sample")
        count = len(gaps)
        late = sum(blank > 2 for blank,_ in gaps)
        for tag,val in (("shown",count), ("late",late), ("pct",100*late/count),
                        ("fps",1e6*count/sum(dt for _,dt in gaps)), ("tick",median_ms(rows,"tick")),
                        ("p95",probe.percentile([r["tick"] for r in rows],95)/1000)):
            out[key+"_"+tag] = val
    return out


def summarize(office, vent, log):
    # Handoff terminates a scene with an empty record. A separate departure
    # can consume seconds two ticks earlier. Match the logged streaming time
    # against the probe rather than throwing out all slow gameplay frames.
    loads = set(map(int, re.findall(r"arrival owner f\d+[^\n]*\btotal_us=(\d+)", log)))
    def keep(r):
        if not r["tick"] or not r["interval"] or r["flags"] & probe.PAUSED:
            return False
        return not any(0 <= r["tick"] - v <= 3000 for v in loads if v >= 100000)

    clean = [r for r in office if keep(r)]
    need(clean and len(vent) >= 512, "missing Office fight or fewer than 512 vent frames")
    need(any(3000 < r["x"] < 4000 and 900 < r["y"] < 2500 for r in vent[:512]),
         "E4 samples outside the vent")
    tunnel = [r for r in vent if 130 <= r["frame"] <= 512 and keep(r)]
    main = [r for r in clean if not climb(r)]
    ladder = [r for r in clean if climb(r)]
    need(main and ladder and tunnel, "empty Office, climb or vent sample")
    foot = []
    for i, r in enumerate(clean):
        # The handoff can include a zone load. Keep the final playable
        # footstep even when the handoff itself was already filtered out.
        if r is office[-1]:
            continue
        nearby = clean[max(i-15, 0):i+16]
        if r["anim"] > median(a["anim"] for a in nearby) + 4000:
            foot.append((r["tick"] - median(a["tick"] for a in nearby)) / 1000)
    # Compare interval medians across the ten phases of the previous census.
    # A recurring pause on any one phase must not hide in the overall median.
    phases = [[r for r in clean if r["frame"] % 10 == k] for k in range(10)]
    need(all(len(p) >= 5 for p in phases), "too few samples for the cadence check")
    times = [median_ms(p, "interval") for p in phases]
    return dict(**display_stats(office, clean, log), E3=len(main), drop=len(office)-len(clean),
                tick=median_ms(main, "tick"), collision=median_ms(main, "collision"),
                p95=probe.percentile([r["tick"] for r in main], 95) / 1000,
                climb=len(ladder), climb_coll=median_ms(ladder, "collision"),
                foot=len(foot), foot_pct=100*len(foot)/len(clean), excess=fmean(foot) if foot else None,
                phase10=max(times)-median(times),
                vent=len(tunnel), vent_anim=median_ms(tunnel, "anim"))


def read_run(folder, number, receipt):
    raw = (folder/"boot.log").read_text(encoding="utf-8", errors="replace")
    # boot.log is appended. Reject a newer launch even when an older one matches.
    log = raw.rsplit("MEDGE0001 boot ", 1)[-1]
    need("build receipt: "+receipt in log.splitlines(), "different or missing build receipt")
    need("Flight route active" in log and "ME profile loaded" not in log, "not a QA launch")
    need("Flight route checkpoint=Office\n" in log, "missing Office boot confirmation")
    group, mode, wanted = plan(number)
    for k in FLAGS:
        actual = re.findall(r"ME "+k+r"_slow=([01])\b", log)
        need(actual == [str(int(k in wanted))], "wrong or missing "+k+"_slow flag")
    path = re.search(r"frame probe: [^\n]*/frames/([0-9-]+\.bin)", log)
    need(path, "missing probe file name")
    binary = folder/"frames"/path[1]
    if not binary.exists():
        binary = folder/path[1]
    with (folder/"flight.tsv").open(encoding="utf-8", newline="") as src:
        table = list(csv.DictReader(src, delimiter="\t"))
    need(table and table[0]["checkpoint"] == "Office" and table[0]["zone"] == "2", "wrong route start")
    need(any(r["checkpoint"] == "After_Office" for r in table), "did not reach the vent")
    # The normal player records -1 for an unavailable draw census.
    need(all(int(r["missing_draws"]) in (-1, 0) for r in table), "draw error")
    need(not any(int(r[k]) for r in table for k in ("order_errors","scripts","natives","actions","streaming","deaths")),
         "checkpoint, script, native, action, streaming, draw error or death")
    # The unedited Office suffix can time out after the comparison window.
    entry = next((r for r in table if r["zone"] == "4"), None)
    need(entry, "no E4 row")
    for row in table:
        if row["result"] == "fail":
            need(int(row["zone"]) == 4 and int(row["frame"]) - int(entry["frame"]) >= 512,
                 "failure before the end of the measured vent")
            print(folder.name, "route failed after the measured window", file=sys.stderr)
    runs = scenes(binary)
    # A Continue at Office starts in E2. Verify E3 and E4 against both
    # the live zone commits and the actual pawn positions.
    need(len(runs) >= 3 and "/sp01b/E3/scene/" in log and "/sp01b/E4/scene/" in log, "missing E3/E4")
    office, vent = runs[1:3]
    need(any(4000 < r["x"] < 5000 and 7000 < r["y"] < 8000 for r in office[:60]),
         "unexpected E3 origin")
    return group, mode, summarize(office, vent, log)


def owner_run(binary, log):
    runs = scenes(binary)
    need(len(runs) >= 4, "full-route capture is missing Office or the vent")
    return summarize(runs[2], runs[3], log.read_text(encoding="utf-8", errors="replace"))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("runs", type=Path, nargs="?", help="directories 01 to 24, each with boot.log, flight.tsv and frames/")
    parser.add_argument("--owner", type=Path, nargs=2, metavar=("PROBE", "LOG"),
                        help="full-route frame capture and matching cadence log")
    parser.add_argument("--receipt", type=Path, help="build receipt JSON for numbered runs")
    parser.add_argument("--plan", action="store_true")
    args = parser.parse_args()
    if args.plan:
        for i in range(1,25):
            group, mode, flags = plan(i)
            print(f"{i:02} {group:6} {mode} office_start.flag", *[k+"_slow.flag" for k in FLAGS if k in flags])
        return 0
    if not args.owner and not args.runs:
        parser.error("supply a run directory, --owner or --plan")
    if args.runs and not args.receipt:
        parser.error("--receipt is required with numbered runs")
    rows = []
    failed = False
    if args.owner:
        rows.append(("owner", "base", "old", owner_run(*args.owner)))
    if args.runs:
        receipt = json.loads(args.receipt.read_text(encoding="utf-8"))["id"]
        for i in range(1,25):
            folder = args.runs/f"{i:02}"
            if not folder.exists():
                continue
            try:
                rows.append((folder.name, *read_run(folder,i,receipt)))
            except (OSError, KeyError, ValueError, IndexError) as error:
                print(folder.name, "REJECT", error, file=sys.stderr)
                failed = True
        if not any(r[1] in GROUPS for r in rows):
            print("No valid trials", file=sys.stderr)
            return 1
    print("run\tgroup\tmode\t" + "\t".join(rows[0][3]))
    for run, group, mode, stats in rows:
        print(run, group, mode, *(f"{v:.2f}" if isinstance(v,float) else "NA" if v is None else str(v) for v in stats.values()), sep="\t")
    if args.runs:
        print("\ngroup\tsection\tnew_late_pct\told_late_pct\tnew_fps\told_fps\tall_new_lower_late\tall_new_higher_fps")
        for group in GROUPS:
            for section in ("before","rise","whole"):
                def values(mode,metric):
                    return [s[section+"_"+metric] for _,g,m,s in rows if g==group and m==mode]
                a,b,c,d = [values(mode,key) for key in ("pct","fps") for mode in ("new","old")]
                if len(a)==3 and len(b)==3:
                    print(group,section,*(f"{median(x):.2f}" for x in (a,b,c,d)),
                          "yes" if max(a)<min(b) else "no", "yes" if min(c)>max(d) else "no",sep="\t")

        print("\ngroup\tmetric\tnew_median\told_median\told_minus_new\tall_new_lower\tclear_0.6ms")
        for g in GROUPS:
            new, old = [[s for _,group,m,s in rows if g == group and m == key] for key in ("new","old")]
            if len(new) != 3 or len(old) != 3:
                print(f"{g}\tincomplete ({len(new)} new, {len(old)} old)")
                continue
            for key in ("tick","collision","climb_coll","excess","vent_anim"):
                a,b = [[s[key] for s in group] for group in (new,old)]
                if None in a or None in b:
                    print(g,key,"NA","NA","NA","NA","NA",sep="\t")
                    continue
                print(g,key,f"{median(a):.2f}",f"{median(b):.2f}",f"{median(b)-median(a):.2f}",
                      "yes" if max(a) < min(b) else "no",
                      "yes" if max(a) < min(b) and median(b)-median(a) >= .6 else "no",sep="\t")
        if args.owner:
            vals = [s["vent_anim"] for _,g,m,s in rows if g in GROUPS and m == "new"]
            if vals:
                print(f"\nVent animation, owner {rows[0][3]['vent_anim']:.2f} ms, new median {median(vals):.2f} ms ({len(vals)} runs)")
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())
