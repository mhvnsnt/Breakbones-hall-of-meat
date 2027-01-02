#!/usr/bin/env python3
"""Measure live story ticks in a private Apple Silicon host executable.

Use the same staged environment as stream_identity.py. Counters are process
wide and include concurrent worker activity. The measurement of a clear is
nested inside an update, which is itself inside a story tick.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess

from stream_identity import build, CASES


PROBE = r"""
#include <libproc.h>
#include <sys/resource.h>
#include <unistd.h>
#include <cstdlib>
#include <cstdio>

namespace {
unsigned long long instructions() {
    struct rusage_info_v4 ri = {};
    if (proc_pid_rusage(getpid(), RUSAGE_INFO_V4, (rusage_info_t*)&ri) != 0 ||
        !ri.ri_instructions) std::abort();
    return ri.ri_instructions;
}

struct Interval {
    const char* type;
    int frame;
    unsigned long long start = instructions();
    ~Interval() {
        auto n = instructions() - start;
        if (frame > 0) std::fprintf(stderr, "count %s f%d %llu\n", type, frame, n);
    }
};
}
"""


def instrument(path):
    code = path.read_text(encoding="utf-8")
    if path.name == "streaming.cpp":
        spots = [
            ("void Streaming::update_streaming(int frame) {", '"update", frame'),
            ("void Streaming::clear_member(size_t index) {", '"clear", frame_'),
        ]
    else:
        spots = [('bool Session::tick(const PadSample& pad) {', '"story", scene.world.frame() + 1')]
    for anchor, args in spots:
        if code.count(anchor) != 1:
            raise RuntimeError(f"probe site has changed in {path}: {anchor}")
        code = code.replace(anchor, anchor + "\n    Interval interval{" + args + "};")
    return PROBE + code


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build_dir", type=Path)
    parser.add_argument("--units", nargs="+", type=int, default=[0, 8192])
    args = parser.parse_args()
    exe = build(args.build_dir.resolve(), instrument, ("streaming", "me_sp01"), "stream_instructions")
    for units in args.units:
        env = dict(os.environ, AMR_STREAM_UNITS=str(units), AMR_TRACE_ARRIVALS="1")
        for case, _ in CASES:
            log = exe.parent / f"{case}.{units}.log"
            with log.open("w", encoding="utf-8") as out:
                result = subprocess.run([exe, case], env=env, stdout=out, stderr=subprocess.PIPE, text=True)
            log.with_suffix(".counts").write_text(result.stderr, encoding="utf-8")
            result.check_returncode()
            if "1 passed" not in log.read_text(encoding="utf-8"):
                raise RuntimeError(f"incomplete replay {log}")
            print(units, case)
            for phase in ("story", "update", "clear"):
                samples = re.findall(rf"^count {phase} f(\d+) (\d+)$", result.stderr, re.MULTILINE)
                if not samples and phase == "clear" and units == 0:
                    continue
                high, tick = max((int(n), int(t)) for t, n in samples)
                print(f"  {phase} f{tick} {high:,} instructions")


if __name__ == "__main__":
    main()
