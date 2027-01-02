"""Validate qualification evidence offline and retain the underlying log rows."""
import argparse
import json
from pathlib import Path
import re

from kit_config import PROFILES, arm_profile, read_config

KIT = Path(__file__).resolve().parent
W1_TARGET = "Chapter1_W1_VoT_06b"
RESERVATION = 248 * 1024**2
TIMING = ("c1-natural", "c2-natural", "c2-touch")
AUDIO = ("london-alc3-bits", "london-audio-threaded")

def find_rows(text, pattern):
    return re.findall(pattern, text, re.M)

def lifecycle(text, bundled):
    issues = []
    workers = find_rows(text, r"^loader workers (\d+) package PASS collision PASS$")
    heap = find_rows(text, r"^heap loader-cycle-(\d+)-(before|after) arena (\d+) used (\d+) free (\d+)$")
    kernel = find_rows(text, r"^memory loader-cycle-(\d+)-(before|after) user_free (\d+) cdram_free (\d+) phycont_free (\d+) rc (-?\d+)$")
    expected = {(str(i), side) for i in range(51) for side in ("before", "after")}
    if "loader TLS isolation PASS" not in text:
        issues.append("TLS isolation and destructor probe")
    if "loader lifecycle PASS cycles 50 plus priming 1" not in text or workers != list(map(str, range(51))):
        issues.append("missing successful worker cycles")
    growth = None
    if len(heap) != 102 or {row[:2] for row in heap} != expected:
        issues.append("incomplete heap samples")
    else:
        after = [int(row[3]) for row in sorted(heap, key=lambda row: int(row[0])) if row[1] == "after"]
        growth = max(after) - after[0]
        if growth > 4096:
            issues.append("post-prime heap growth above 4 KiB")
    kernel_after = [list(map(int, row[2:5])) for row in sorted(kernel, key=lambda row: int(row[0]))
                    if row[1] == "after"]
    if len(kernel) != 102 or {row[:2] for row in kernel} != expected or any(int(row[5]) < 0 for row in kernel):
        issues.append("missing or failed kernel free-memory samples")
    elif any(any(current < prime for current, prime in zip(row, kernel_after[0])) for row in kernel_after):
        issues.append("kernel free memory declined after priming")
    for kind in ("p", "c"):
        successes = find_rows(text, rf"^load bundle {kind} Chapter1_W1_VoT_02 .*$")
        if len(successes) != (51 if bundled else 0):
            issues.append(f"unexpected {kind} bundle coverage")
    return {"worker_cycles": len(workers), "max_growth_B": growth, "kernel_after_B": kernel_after}, issues

def bit_reference(name):
    if name in AUDIO:
        return "london-alc3-bits"
    if name.startswith("ee-overlap-"):
        return "ee-overlap"
    return "w1-start" if name == "w1-particle-cook" else name

def effective_input(text):
    """The input schedule the device ran, from its run config line."""
    rows = find_rows(text, r"^run config \S+: ticks \d+, dt [\d.]+, every \d+, input (.*?), route ")
    return rows[0] if rows else None

def input_issues(name, text, config):
    """A host reference only applies to a device run with the same input. Overlap
    arms must name their input, since an omitted key falls back to the Vita
    default while a host replay of the same file runs idle."""
    issues = []
    actual = effective_input(text)
    if name.startswith("ee-overlap-") and "input" not in config:
        issues.append("overlap config does not set its input")
    # The shared parser maps "input none" and "input off" to no input, which the
    # device echoes as an empty schedule.
    wanted = "" if config.get("input") in ("none", "off") else config.get("input")
    if "input" in config and actual != wanted:
        issues.append("device input differs from the config")
    sealed = KIT / "expected" / (bit_reference(name) + ".input")
    if config.get("bitdump") == "1" and sealed.is_file() and actual != sealed.read_text().strip():
        issues.append("device input differs from the sealed reference input")
    if name.startswith("ee-overlap-") and not sealed.is_file():
        issues.append("overlap reference input is not sealed")
    return issues

def memory_blocks(text):
    """The labeled resident-byte reports: "memory <label>: ..." and its indented rows."""
    blocks, current = {}, None
    for line in text.splitlines():
        match = re.match(r"^memory (after startup|at end): ", line)
        if match:
            current = blocks.setdefault(match[1], [])
            current.append(line)
        elif current is not None and line.startswith("  "):
            current.append(line)
        else:
            current = None
    return blocks

def audio_out_causes(text):
    """Split of the final output counters. The causes must add up to the older
    totals (silence frames and underrun grains) on the final line."""
    final = find_rows(text, r"^audio out final: .*, silence (\d+), .*underrun grains (\d+), output errors \d+$")
    causes = find_rows(text, r"^audio out causes: pcm shortage grains (\d+) frames (\d+), "
                             r"silent re-prime grains (\d+) frames (\d+)$")
    if not final or not causes:
        return None, ["audio output cause counters missing"]
    silence, grains = map(int, final[-1])
    shortage_grains, shortage_frames, reprime_grains, reprime_frames = map(int, causes[-1])
    split = {"pcm_shortage_grains": shortage_grains, "pcm_shortage_frames": shortage_frames,
             "silent_reprime_grains": reprime_grains, "silent_reprime_frames": reprime_frames,
             "total_underrun_grains": grains, "total_silence_frames": silence}
    issues = []
    if shortage_grains + reprime_grains != grains or shortage_frames + reprime_frames != silence:
        issues.append("audio output causes do not add up to the totals")
    return split, issues

def compare_bits(name, text):
    path = KIT / "expected" / (bit_reference(name) + ".bits")
    expected = path.read_text().splitlines()
    actual = find_rows(text, r"^bits .*$")
    if actual == expected:
        return {"rows": len(actual), "match": True}
    mismatch = next((i for i, (a, b) in enumerate(zip(actual, expected), start=1) if a != b),
                    min(len(actual), len(expected)) + 1)
    return {"rows": len(actual), "expected": len(expected), "match": False, "first_row": mismatch,
            "actual": actual[mismatch-1:mismatch], "reference": expected[mismatch-1:mismatch]}

GATE3_FRAME_MEDIAN_MS = 40.0
GATE3_FRAME_P95_MS = 50.0

def fight(name, text, config, need):
    """Gate 3 receipts. Threshold misses are a measured verdict, not a broken run."""
    out = {}
    need("gameplay package reopens 0" in text, "gameplay package reopens")
    need(not re.search(r"^package \S+\s+load failed", text, re.M), "package load failure")
    streams = find_rows(text, r"^streaming \d+ levels \(\d+ initial\), (\d+) loaded, (\d+) failed;")
    out["streaming_loaded_failed"] = streams
    need(len(streams) == 1 and streams[0][1] == "0", "streaming failures or summary missing")
    digest = find_rows(text, rf"^pawn bit hash rows {config['ticks']} digest ([a-f0-9]{{16}})$")
    reference = KIT / "expected/w1-fight-digest.txt"
    wanted = reference.read_text().strip() if reference.is_file() else None
    out["pawn_digest"] = digest
    need(wanted is not None and digest == [wanted], "pawn bit digest differs from the host")
    out["first_use_decodes"] = find_rows(text, r"^native first use (\S+) (\d+) bytes ([\d.]+) ms (\S*)$")
    peaks = find_rows(text, r"^heap high_water_cpp_alloc_bytes (\d+)")
    if name == "w1-fight-bits":
        # Memory comes from this arm: heap sampling costs 20-30 ms per tick.
        need(len(peaks) == 1 and 0 < int(peaks[0]) < RESERVATION, "C++ heap high-water missing or over the reservation")
        out["cpp_heap_peak_B"] = int(peaks[0]) if peaks else None
        counts = find_rows(text, r"^counts: packages (\d+) loaded (\d+) failed;")
        out["packages_loaded_failed"] = counts
        need(len(counts) == 1 and counts[0][1] == "0", "packages failed")
        counter = find_rows(text, r"^\s*f(\d+) compare int Engine\.SeqCond_Increment SeqCond_Increment_2 \[Prefabs\] A=2 B=2$")
        finish = find_rows(text, r"^\s*f(\d+) activate Engine\.SeqAct_FinishSequence SeqAct_FinishSequence_14 \[Prefabs\]$")
        out["counter_2_frames"], out["finish_sequence_14_frames"] = counter, finish
        need(counter[:1] == ["3840"], "wave-two counter 2 not first reached at f3840")
        need(finish[:1] == ["3902"], "FinishSequence_14 not first activated at f3902")
    else:
        need(not re.search(r"^(bits|pose|ui-bits) ", text, re.M), "per-frame logging in the timing arm")
        rows = {}
        for label, pattern in (
            ("fight_window", r"^game window ticks (\d+)\.\.(\d+) tick ([\d.]+)/([\d.]+)/([\d.]+) frame ([\d.]+)/([\d.]+)/([\d.]+) "
                             r"submit ([\d.]+)/([\d.]+)/([\d.]+) ms \(p50/p95/p99\); frame max ([\d.]+) ms$"),
            ("whole_run", r"^game steady ticks (31)\.\.(\d+) tick ([\d.]+)/([\d.]+)/([\d.]+) frame ([\d.]+)/([\d.]+)/([\d.]+) "
                          r"submit ([\d.]+)/([\d.]+)/([\d.]+) ms \(p50/p95/p99\)$")):
            found = find_rows(text, pattern)
            need(len(found) == 1, f"{label} timing row missing")
            if found:
                v = [float(x) for x in found[0]]
                rows[label] = {"frames": [int(v[0]), int(v[1])],
                               "tick_ms": v[2:5], "frame_ms": v[5:8], "submit_ms": v[8:11],
                               "gate3_pass": v[5] <= GATE3_FRAME_MEDIAN_MS and v[6] <= GATE3_FRAME_P95_MS}
        window = re.fullmatch(r"(\d+)-(\d+)", config.get("timing_window", ""))
        need(window is not None, "missing or invalid timing_window in config")
        if window and "fight_window" in rows:
            need(rows["fight_window"]["frames"] == list(map(int, window.groups())), "fight window bounds")
        out["timing"] = rows
        render = find_rows(text, r"^game render memory render_end gxm_main (\d+) cdram (\d+)$")
        need(bool(render), "missing GXM main and CDRAM memory receipt")
        out["render_memory_B"] = [int(x) for x in render[0]] if render else None
    return out

def assess(name, text, config, corners):
    result = {"issues": []}
    issues = result["issues"]

    def need(ok, description):
        if not ok:
            issues.append(description)

    need(f"heap newlib_request_bytes {RESERVATION} " in text, "248 MiB reservation missing")
    if name.startswith("ee-cycles-"):
        result["lifecycle"], rejected = lifecycle(text, name.endswith("-bundle"))
        issues.extend(rejected)
        return result

    if config["mode"] == "game":
        need(re.search(rf"^game result ok \(exit 0\), frames {config['ticks']},", text, re.M),
             "game result or frame cap")
    else:
        need("scenario result ok (exit 0)" in text and re.search(rf"^{config['ticks']} ticks of ", text, re.M),
             "headless result or frame cap")
    need("autoexit file present" in text, "autoexit missing")
    issues.extend(input_issues(name, text, config))
    if name == "boot-workers":
        need("loader TLS isolation PASS" in text, "TLS isolation and destructor probe")
        for op in ("create", "start", "wait", "delete"):
            need(re.search(rf"^loader TLS probe {op} rc \d+ PASS$", text, re.M),
                 f"TLS probe {op}")
        for marker in ("game skin: 3 participants", "pipeline 1: render owner thread",
                       "render: GPU notification observer enabled", "async loader core 2",
                       "async package stage2", "audio out: opened 1"):
            need(marker in text, f"worker receipt missing: {marker}")
        need(re.search(r"^audio mix thread: active 1, queue peak [1-9]\d* ticks, failed 0, runClocks [1-9]\d*$",
                       text, re.M), "threaded mixer receipt")
        return result
    need("script error groups 0" in text and re.search(r"\b0 failed;", text), "script or streaming errors")
    need("COLLISION FALLBACK" not in text and "BUNDLE FALLBACK" not in text, "payload fallback")
    need("per-level fallbacks 0" in text, "per-level collision summary or fallback")
    startup = find_rows(text, r"^body blob: (\d+)/(\d+) packages use AMB1 .*no fallbacks$")
    if name == "ee-overlap-bundle":
        need(startup == [("0", "0")], "ABN1 startup should bypass the AMB1 reader")
    else:
        need(bool(startup) and all(used == total and int(used) for used, total in startup),
             "AMB1 startup coverage")
    if config.get("bitdump") == "1":
        result["bits"] = compare_bits(name, text)
        need(result["bits"]["match"], "pawn bits differ")
    if config.get("collision_verify") == "1":
        values = find_rows(text, r"^collision corner hash (\S+) stored=([\da-f]{16}) computed=([\da-f]{16})$")
        distinct = {level for level, _, _ in values}
        profile = arm_profile(name)
        need(distinct == set(corners[profile]) and
             all(stored == computed == corners[profile].get(level) for level, stored, computed in values),
             "ALC3 corner digest coverage or mismatch")
        result["corner_checks"] = len(values)
    if name == "london-alc3-bits":
        contact = find_rows(text, r"^bits f414 .*$")
        result["f414_contact"] = contact
        need(bool(contact) and " vel 00000000 c297e8c6 00000000 " in contact[0],
             "London f414 contact velocity")
    if name in ("w1-warm", "w1-reload"):
        for frame, state in ((12, "1 visible 1"), (71, "0 visible 0"), (132, "1 visible 1")):
            need(f"stream f{frame} {W1_TARGET} loaded {state} " in text, f"warm stream sequence at f{frame}")
    if name in ("w1-start", "w1-start-control", "w1-soak", "w1-particle-cook"):
        visible = 3 if name == "w1-soak" else 2
        need(f"stream f{visible} {W1_TARGET} loaded 1 visible 1 " in text, "VoT_06b visibility")
    if name.startswith("ee-overlap-"):
        need("overlap prefetch f10" in text and "overlap demand f70" in text, "overlap tape milestones")
        commits = find_rows(text, rf"^activation commit f(\d+) {W1_TARGET} ")
        need(commits and all(int(frame) >= 70 for frame in commits), "commit before demand or missing commit")
        need("async package stage2 private" in text and "async activation work ticks " in text,
             "async-2 worker or activation evidence")
        relevant = find_rows(text, rf"^collision timeline {W1_TARGET} .*overlap_us=(\d+) ")
        need(relevant and max(map(int, relevant)) > 0, "collision worker overlap did not occur")
        counters = find_rows(text, rf"^async owner counters f\d+ {W1_TARGET} objects=(\d+) card_bytes=(\d+) reads=(\d+) served_bytes=(\d+)$")
        need(counters and any(int(row[0]) > 0 for row in counters), "owner activation counters missing")
        result["target_owner_counters_objects_bytes_reads_served"] = counters
        need(f"package timeline f71 {W1_TARGET} " in text, "target package worker receipt missing")
        for kind in ("p", "c"):
            loaded = f"load bundle {kind} {W1_TARGET} " in text
            need(loaded == name.endswith("-bundle"), f"unexpected {kind} bundle selection")
    if name.startswith("w1-fight-"):
        result["fight"] = fight(name, text, config, need)
    if name in AUDIO:
        finished = find_rows(text, r"^kismet finished .*$")
        result["finished"] = finished
        need(bool(finished) and finished == (KIT / "expected/london-finished.txt").read_text().splitlines(),
             "Kismet Finished ticks differ or are missing")
        mix = find_rows(text, r"^audio mix thread: active (\d+), queue peak (\d+) ticks, failed (\d+), runClocks (\d+)$")
        need(bool(mix) and mix[0][0] == config["audio_thread"] and mix[0][2] == "0",
             "mixer mode or failure count")
        need(bool(mix) and (config["audio_thread"] == "0" or (int(mix[0][1]) > 0 and int(mix[0][3]) > 0)),
             "threaded queue peak or runClocks missing")
        need(bool(find_rows(text, r"^audio out final: .*dropped \d+, silence \d+, .*underrun grains \d+, output errors 0$"))
             and "audio out: opened 1 " in text, "output port or final ring counters")
        result["audio_out_causes"], rejected = audio_out_causes(text)
        issues.extend(rejected)
    if name in TIMING or name.endswith("-timing") or "timing_window" in config:
        need(config.get("heap_high_water", "0") == "0" and
             not re.search(r"^heap (?:high_water|sample)", text, re.M),
             "heap sampling on in the timing arm")
    if name in TIMING:
        need(not any(marker in text for marker in ("bits f", "exclusive window", "profile on",
                                                    "kismet finished ")),
             "diagnostic instrumentation in timing arm")
        need("audio diagnostics off" in text and "game steady ticks 31..3000 " in text,
             "clean audio or steady-state timing missing")
        reads = find_rows(text, r"^root profile steady ticks 2970 clock reads \d+ reads/tick ([\d.]+)")
        calibration = find_rows(text, r"^clock calibration sceKernelGetProcessTimeWide .* best ([\d.]+) us/read$")
        actual = find_rows(text, r"^pawn bit hash rows 3000 digest ([a-f0-9]{16})$")
        wanted = (KIT / "expected/c2-pawn-digest.txt").read_text().strip()
        need(actual == [wanted], "3,000-frame pawn bit digest differs or is missing")
        result["pawn_bit_digest"] = actual
        if name != "c1-natural":
            need(bool(reads) and bool(calibration) and float(calibration[0]) > 0,
                 "root timing or clock calibration missing")
            need(len(find_rows(text, r"^root profile steady .* ms p50 ")) == 6, "six root phases required")
            if reads and calibration:
                result["root_clock_cost_ms_per_tick"] = float(reads[0]) * float(calibration[0]) / 1000
        else:
            need(not reads and not calibration, "root timing enabled in C1")
    if name in ("w1-start", "w1-particle-cook"):
        phase_rows = find_rows(text, r"^phase (\S+)\s+([\d.]+) ms, heap arena (\d+) used (\d+) free (\d+)$")
        result["phases"] = {phase: {"ms": float(ms), "heap_used_B": int(used)}
                            for phase, ms, _, used, _ in phase_rows}
        need({"load", "link"} <= result["phases"].keys(), "missing load or link phase")
    if name == "w1-particle-cook":
        blocks = memory_blocks(text)
        apt = {}
        for label in ("after startup", "at end"):
            rows = [int(row) for line in blocks.get(label, [])
                    for row in re.findall(r"^  APT1 particle images: (\d+) B$", line)]
            apt[label] = rows[0] if len(rows) == 1 else None
            need(apt[label] is not None and apt[label] > 0, f"APT1 resident bytes missing {label}")
        result["apt_resident_B"] = apt
    if name in ("w1-soak", "w1-memory", "w1-start", "w1-particle-cook"):
        peaks = find_rows(text, r"^heap high_water_cpp_alloc_bytes (\d+) arena (\d+) probe_mode 2 cpp_alloc_failures (\d+)$")
        result["cpp_heap_peak_B"] = int(peaks[0][0]) if peaks else None
        need(bool(peaks) and 0 < int(peaks[0][0]) < RESERVATION and peaks[0][2] == "0",
             "C++ heap high-water or allocation failure")
        need(bool(find_rows(text, r"^game render memory render_end gxm_main \d+ cdram \d+$")),
             "missing GXM main and CDRAM memory receipt")
    need(not re.search(r"out of memory|bad_alloc|alloc(?:ation)?\b.*\bfailed", text, re.I),
         "allocation failure")
    result["telemetry"] = [
        line for line in text.splitlines()
        if line.startswith(("phase ", "activation phases f", "game steady ", "game wall cycle",
                            "game render memory ", "memory ", "heap ", "game GPU summary",
                            "clock after ", "clock calibration ", "root profile ", "audio mix",
                            "audio out:", "audio out final:", "async activation work ticks ",
                            "body blob:", "game result ", "scenario result ",
                            "game frames ", "game window ", "native first use ", "native assets ",
                            "gameplay package reopens "))
    ]
    return result

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("arms", nargs="*")
    args = parser.parse_args()
    corners = {profile: {} for profile in PROFILES}
    for line in (KIT / "expected/alc3-cooked-corners.tsv").read_text().splitlines()[1:]:
        profile, level, _, digest, _ = line.split("\t")
        corners[profile][level] = digest
    paths = sorted(KIT.glob("*.cfg"))
    selected = args.arms or [path.stem for path in paths]
    if set(selected) - {path.stem for path in paths}:
        parser.error("unknown arm")
    results = {}
    for name in selected:
        path = KIT / "evidence" / f"{name}.log"
        config = read_config(KIT / f"{name}.cfg")
        results[name] = assess(name, path.read_text(errors="replace"), config, corners) if path.is_file() \
            else {"issues": ["device log missing"]}
    failed = any(result["issues"] for result in results.values())
    comparisons = {}
    if {"w1-start", "w1-particle-cook"} <= results.keys():
        off, on = (results[name] for name in ("w1-start", "w1-particle-cook"))
        if not (off["issues"] or on["issues"]):
            comparisons["particle_cook_on_minus_off"] = {
                "cpp_heap_peak_B": on["cpp_heap_peak_B"] - off["cpp_heap_peak_B"],
                "phases": {phase: {key: on["phases"][phase][key] - value
                                   for key, value in off["phases"][phase].items()}
                           for phase in sorted(off["phases"].keys() & on["phases"].keys())},
            }
    if {"c2-natural", "c2-touch"} <= results.keys():
        off, on = (results[name] for name in ("c2-natural", "c2-touch"))
        if not (off["issues"] or on["issues"]):
            def steady(arm):
                line = next(row for row in arm["telemetry"] if row.startswith("game steady ticks 31..3000 "))
                return [float(value) for value in re.findall(r"\d+\.\d+", line)]
            comparisons["touch_on_minus_off_steady_ms"] = dict(zip(
                (f"{metric}_{pct}" for metric in ("tick", "frame", "submit")
                 for pct in ("p50", "p95", "p99")), (b - a for a, b in zip(steady(off), steady(on)))))
    print(json.dumps({"arms": results, "comparisons": comparisons}, indent=2))
    return failed

if __name__ == "__main__":
    raise SystemExit(main())
