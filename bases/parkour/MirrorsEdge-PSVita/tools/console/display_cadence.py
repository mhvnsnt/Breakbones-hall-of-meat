#!/usr/bin/env python3
"""Measure a Vita present_log cadence run between two completed display callbacks.

Frame numbers are one-based endpoints. A window 1..61 has 60 intervals.
The process clock includes pacing and loading. Vcount deltas independently
describe how many refreshes passed between the callbacks.
"""
import argparse
from collections import Counter
import json
import math
from pathlib import Path
import re


def require(condition, message):
    if not condition:
        raise ValueError(message)


def parse(text):
    require(re.findall(r"^render: vsync (\d+) ", text, re.M) == ["1"], "Need a single vsync run")
    require(re.findall(r"^render: present_sync \w+ present_log (\w+)", text, re.M) == ["cadence"],
            "Expected present_log cadence")
    summary = re.findall(r"^render present summary count (\d+) errors (\d+) delta "
                         r"0:(\d+) 1:(\d+) 2:(\d+) 3:(\d+) 4:(\d+) 5plus:(\d+)$", text, re.M)
    require(len(summary) == 1, "Missing or duplicate presentation summary")
    count, errors, *bins = map(int, summary[0])
    require(not errors, "Display set/wait error")
    require(re.findall(r"^render present dropped (\d+)$", text, re.M) == ["0"],
            "Missing drop count or overflow")
    frames = []
    observed = [0] * 6
    for line in text.splitlines():
        if not line.startswith("render cadence"):
            continue
        tokens = line.split()
        require(tokens[:2] == ["render", "cadence"] and 3 <= len(tokens) <= 26,
                "Invalid presentation batch")
        for token in tokens[2:]:
            require(re.fullmatch(r"\d+,\d+,\d+", token), "Malformed frame,vcount,us triple")
            frame, vcount, us = map(int, token.split(","))
            require(frame == len(frames) + 1 and vcount <= 0xffffffff and us > 0,
                    "Invalid or missing presentation frame")
            if frames:
                require(us > frames[-1][1], "Non-increasing process clock")
                delta = (vcount - frames[-1][0]) & 0xffffffff
                require(delta < 0x80000000, "Vcount went backwards")
                observed[min(5, delta)] += 1
            frames.append((vcount, us))
    require(count == len(frames) and count >= 2 and observed == bins, "Inconsistent display summary")
    game = re.findall(r"^game result (\w+) \(exit (-?\d+)\), frames (\d+)", text, re.M)
    if game or re.search(r"^game mode:", text, re.M):
        require(game == [("ok", "0", str(count))], "Game and presentation counts disagree")
    return frames


AUDIO = re.compile(r"audio cadence tick (\d+) us (\d+) open (\d+) rate (\d+) submitted (\d+) "
                   r"played (\d+) dropped (\d+) shortage (\d+) reprime (\d+) queued (\d+) errors (-?\d+)")


def audio_samples(text, count):
    samples = {}
    for line in text.splitlines():
        if not line.startswith("audio cadence"):
            continue
        match = AUDIO.fullmatch(line)
        require(match, "Malformed audio snapshot")
        tick, us, opened, rate, submitted, played, dropped, shortage, reprime, queued, errors = map(int, match.groups())
        require(opened == 1 and not errors and rate == 48000, "Audio port unavailable or in error")
        row = (us, submitted, played, dropped, shortage, reprime)
        if samples:
            previous = samples[next(reversed(samples))]
            require(us > previous[0] and all(x >= y for x, y in zip(row[1:], previous[1:])),
                    "Audio counters went backwards")
        require(tick not in samples and dropped <= submitted, "Inconsistent audio snapshot")
        samples[tick] = row
    if samples:
        expected = sorted({1, *range(30, count + 1, 30), count})
        require(list(samples) == expected, "Missing or reordered audio snapshot")
    return samples


def window(frames, first, last, audio=None):
    require(1 <= first < last <= len(frames), "Expected two valid, increasing frame endpoints")
    section = frames[first-1:last]
    elapsed = section[-1][1] - section[0][1]
    wall = []
    refreshes = []
    for (v0, t0), (v1, t1) in zip(section, section[1:]):
        wall.append(t1 - t0)
        refreshes.append((v1 - v0) & 0xffffffff)
    ordered = sorted(wall)
    intervals = len(wall)
    def percentile(p):
        return ordered[math.ceil(p * intervals) - 1] / 1000

    result = {
        "first": first, "last": last, "intervals": intervals, "elapsed_s": elapsed / 1e6,
        "callback_fps": round(intervals * 1e6 / elapsed, 4),
        "refresh_hz": round(sum(refreshes) * 1e6 / elapsed, 4),
        "vblank_deltas": dict(sorted(Counter(refreshes).items())),
        "over_two_refreshes": sum(d > 2 for d in refreshes),
        "zero_refreshes": refreshes.count(0),
        "p50_ms": percentile(.50), "p95_ms": percentile(.95), "p99_ms": percentile(.99),
        "over_100ms": sum(t > 100000 for t in wall),
        "worst_ms": max(wall) / 1000, "worst_to_frame": first + wall.index(max(wall)) + 1,
    }
    # The snapshots run on the game thread, not in the display callback.
    # Never extrapolate when one of the requested endpoints was not sampled.
    if audio and first in audio and last in audio:
        us, submitted, played, dropped, shortage, reprime = [
            b - a for a, b in zip(audio[first], audio[last])]
        result["audio"] = {
            "elapsed_s": us / 1e6, "submitted": submitted, "played": played, "dropped": dropped,
            "shortage": shortage, "reprime": reprime, "padding_s": round((shortage + reprime) / 48000, 6),
        }
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--first", type=int, default=1)
    parser.add_argument("--last", type=int)
    args = parser.parse_args()
    try:
        text = args.log.read_text(encoding="utf-8", errors="replace")
        frames = parse(text)
        samples = audio_samples(text, len(frames))
        last = len(frames) if args.last is None else args.last
        print(json.dumps(window(frames, args.first, last, samples), indent=2))
    except (ValueError, OSError) as exc:
        parser.exit(1, str(exc) + "\n")


if __name__ == "__main__":
    main()
