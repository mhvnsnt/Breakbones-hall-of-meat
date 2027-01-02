#!/usr/bin/env python3
"""Diff a host run log and a Vita3K run log of the same AMR scenario.

The host log is the reference: every deterministic line it printed must appear
in the Vita log in the same order, and the two logs must not contain a
different deterministic line. The Vita app adds platform lines (heap, phase
timings, package load times, run config, final-pose summary); those are
skipped, as are the once-only diagnostic notes (`  | ...`) whose set depends on
the assets staged on the Vita and on platform components. Lines whose numbers
depend on the platform rather than the simulation are normalized here:

  * `startup: N ms` and `N ticks of ... ms total, ... ms per tick` (timing),
  * `(N MB)` in the collision summaries (32-bit Vita pointers use less memory),
  * the `N B read of ...` counters of the streaming summary (the host loads
    whole packages, the Vita streams and releases export bodies),
  * the newlib `%zu` formatting bug prints "zu" instead of the count on the
    Vita in the checkpoint-start line.

Everything else must match exactly, including every `bits` line (raw float
hex) and every `pose` line. `--require-bits` also fails a log pair that has no
bit dump, so a run cannot pass on printed decimals alone.

`--bits-only --expect-bit-frames N` is a separate, narrower comparison of the
raw pawn/controller/route fields emitted by bit_dump_line. It requires valid,
contiguous frames starting at 1 and leaves all other log state unchecked.
It does not turn a failed full-log comparison into whole-engine equivalence.

Usage:
    tools/diff_host_vita.py host.log vita.log [--require-bits]
    AMR_BITDUMP=1 ./build/host-aj/amr_world ... > host.log
    # run.cfg: bitdump 1, then tools/vita3k_run.py ... -> <run>/amr.log

Exit status: 0 identical, 1 different or malformed input.
"""
import argparse
import difflib
import re
import sys

# Vita-only platform lines. They are not part of the scenario's deterministic
# output, so they are skipped wherever they appear.
VITA_ONLY = [
    r"^amr vita world$",
    r"^build [A-Z]",
    r"^log ux0:",
    r"^memory before ",
    r"^clock ",
    r"^package list ",
    r"^heap ",
    r"^heap before ",
    r"^heap after ",
    r"^phase ",
    r"^package .*load_us ",
    r"^run config ",
    r"^run mode ",
    r"^audio out: ",
    r"^audio cues ",
    r"^audio mix: ",
    r"^tick ms ",
    r"^tick steps total ",
    r"^pawn final location ",
    r"^player final pose ",
    r"^scenario result ",
    r"^counts: ",
    r"^fields ",
    r"^instances ",
    r"^config [0-9]+ files",
    r"^package reads:",
    r"^streaming [0-9]+ levels \(1 initial\) [0-9]+ loaded",
    r"^streaming reads:",
    r"^export bodies resident ",
    r"^vm calls ",
    r"^VM log",
    r"^ticks total ",
    r"^end marker ",
    r"^autoexit ",
    r"^about to ",
    r"^vita: ",
    # Resident-byte report (--memory), present when the Vita media folder has
    # the memory marker; it is a heap accounting, not simulation state.
    r"^memory ",
    r"^  packages: ",
    r"^  objects: ",
    r"^  property values:",
    r"^  script bytecode",
    r"^  path index:",
    r"^  collision geometry:",
    r"^  pkg ",
]

TIMING_STARTUP = re.compile(r"startup: [0-9.]+ ms")
TIMING_TICKS = re.compile(
    r"^([0-9]+) ticks of [0-9.]+ s: .* ms total, .* ms per tick, (.*)$")
COLLISION_MB = re.compile(r"\([0-9.]+ MB\)")
COLLISION_MB_TAIL = re.compile(r", [0-9.]+ MB$")
STREAM_BYTES = re.compile(r"[0-9]+ B read of [0-9]+ B in [0-9]+ B")
BIT_ROW = re.compile(
    r"^bits f([1-9][0-9]*)"
    r" loc(?: [0-9a-f]{8}){3} vel(?: [0-9a-f]{8}){3} acc(?: [0-9a-f]{8}){3}"
    r" rot(?: -?[0-9]+){3} ctrl(?: -?[0-9]+){3} stop [0-9]+"
    r" dx [0-9a-f]{8} dy [0-9a-f]{8} dist [0-9a-f]{8}$")


def normalize(line):
    line = line.replace("\r", "").rstrip()
    # The Coalesced_INT.bin path differs by platform (host relative path,
    # Vita ux0:data); the parsed counts after it are the deterministic part.
    line = re.sub(r"^config \S*Coalesced_INT\.bin:", "config <coalesced>:", line)
    # newlib's printf prints "%zu" literally; the count is the same 15.
    if "saved streaming levels" in line:
        line = re.sub(r"\bzu\b", "15", line)
    line = TIMING_STARTUP.sub("startup: <ms>", line)
    m = TIMING_TICKS.match(line)
    if m:
        line = "%s ticks: <time>, %s" % (m.group(1), m.group(2))
    line = COLLISION_MB.sub("(<mb>)", line)
    line = COLLISION_MB_TAIL.sub(", <mb>", line)
    if line.startswith("streaming "):
        line = STREAM_BYTES.sub("<read>", line)
    return line


def is_vita_only(line):
    return any(re.search(p, line) for p in VITA_ONLY)


def is_diagnostic(line):
    # Once-only notes about absent systems. Their set depends on the assets
    # present in the Vita staging (audio) or on the platform, not on the
    # simulation; each has its own technical report.
    return line.startswith("  | ")


def load(path):
    try:
        with open(path, "r", errors="replace") as f:
            return f.read().splitlines()
    except OSError as e:
        sys.exit("cannot read %s: %s" % (path, e))


def reference_lines(lines):
    out = []
    for no, raw in enumerate(lines, 1):
        if not raw.strip() or is_vita_only(raw) or is_diagnostic(raw):
            continue
        out.append((no, normalize(raw)))
    return out


def prefix_lines(lines, prefix):
    return [(no, normalize(raw)) for no, raw in enumerate(lines, 1)
            if raw.startswith(prefix)]


def compare_bits_only(host, vita, expected=None):
    rows = []
    for label, lines in (("host", host), ("Vita", vita)):
        selected = [(no, raw) for no, raw in enumerate(lines, 1) if raw.startswith("bits ")]
        if not selected:
            print("FAIL no bit dump: " + label)
            return 1
        if expected is not None and len(selected) != expected:
            print("FAIL %s bit frame count: expected %d, found %d" % (label, expected, len(selected)))
            return 1
        for frame, (no, raw) in enumerate(selected, 1):
            match = BIT_ROW.fullmatch(raw)
            if not match or int(match.group(1)) != frame:
                print("FAIL %s line %d: malformed/noncontiguous bit frame, expected f%d" %
                      (label, no, frame))
                return 1
        rows.append(selected)
    if len(rows[0]) != len(rows[1]):
        print("FAIL bit frame count: host %d, Vita %d" % (len(rows[0]), len(rows[1])))
        return 1
    for (hn, h), (vn, v) in zip(*rows):
        if h != v:
            print("FAIL raw bit frame: host line %d vs Vita line %d\n  host: %s\n  vita: %s" %
                  (hn, vn, h, v))
            return 1
    print("identical raw bit rows: %d frames; scope pawn/controller/route fields only; "
          "other log state unchecked" % len(rows[0]))
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("host_log")
    ap.add_argument("vita_log")
    ap.add_argument("--require-bits", action="store_true",
                    help="fail unless both logs carry the per-frame bit dump")
    ap.add_argument("--bits-only", action="store_true",
                    help="compare only complete raw pawn/controller/route bit rows, not full logs")
    ap.add_argument("--expect-bit-frames", type=int,
                    help="require this many frames in --bits-only mode")
    a = ap.parse_args()
    if a.expect_bit_frames is not None and (not a.bits_only or a.expect_bit_frames <= 0):
        ap.error("--expect-bit-frames requires --bits-only and a positive count")

    host = load(a.host_log)
    vita = load(a.vita_log)
    if a.bits_only:
        return compare_bits_only(host, vita, a.expect_bit_frames)
    host_ref = reference_lines(host)
    vita_ref = [(no, normalize(raw)) for no, raw in enumerate(vita, 1)
                if raw.strip() and not is_vita_only(raw) and not is_diagnostic(raw)]

    if not host_ref:
        sys.exit("host log has no comparable lines")
    if a.require_bits:
        hb = prefix_lines(host, "bits ")
        vb = prefix_lines(vita, "bits ")
        if not hb or not vb:
            sys.exit("no bit dump: host %d, Vita %d (AMR_BITDUMP=1 / bitdump 1)" %
                     (len(hb), len(vb)))

    # SequenceMatcher aligns the deterministic lines; any replace/delete
    # against the host reference (or insert from the Vita log) is a difference.
    failures = 0
    matcher = difflib.SequenceMatcher(
        None, [t for _, t in host_ref], [t for _, t in vita_ref], autojunk=False)
    for tag, i1, i2, j1, j2 in matcher.get_opcodes():
        if tag == "equal":
            continue
        failures += 1
        print("FAIL %s block: host lines %d..%d, Vita lines %d..%d" % (
            tag,
            host_ref[i1][0] if i1 < len(host_ref) else -1,
            host_ref[i2 - 1][0] if i2 > i1 else -1,
            vita_ref[j1][0] if j1 < len(vita_ref) else -1,
            vita_ref[j2 - 1][0] if j2 > j1 else -1))
        for no, text in host_ref[i1:min(i2, i1 + 3)]:
            print("  host %d: %s" % (no, text))
        for no, text in vita_ref[j1:min(j2, j1 + 3)]:
            print("  vita %d: %s" % (no, text))
        if failures >= 10:
            print("(stopping after 10 difference blocks)")
            break

    # The dumps must be pairwise identical, not merely present.
    for prefix, label in (("bits ", "bit frame"), ("pose ", "pose line")):
        h = prefix_lines(host, prefix)
        v = prefix_lines(vita, prefix)
        if len(h) != len(v):
            print("FAIL %s count: host %d, Vita %d" % (label, len(h), len(v)))
            failures += 1
            continue
        for (hn, hs), (vn, vs) in zip(h, v):
            if hs != vs:
                print("FAIL %s: host line %d vs Vita line %d\n  host: %s\n  vita: %s" %
                      (label, hn, vn, hs, vs))
                failures += 1
                if failures >= 10:
                    break

    bits = len(prefix_lines(host, "bits "))
    poses = len(prefix_lines(host, "pose "))
    if failures:
        print("%d difference(s); %d host lines, %d bit frames, %d pose lines" %
              (failures, len(host_ref), bits, poses))
        return 1
    print("identical: %d host lines, %d bit frames, %d pose lines" %
          (len(host_ref), bits, poses))
    return 0


if __name__ == "__main__":
    sys.exit(main())
