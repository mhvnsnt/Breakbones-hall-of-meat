# World and skeletal tick replay

Use Linux x86-64, GNU ld, the VitaSDK GCC 15.2.0 toolchain, Clang 18, Python 3 with
Unicorn 2.1.4 and pyelftools. Set VITASDK if it is outside ~/vitasdk.
Use a scratch working directory. Supply SP01a, Heat and Mall there, each with
zone.levels, plain/ (UPK), zone0/ (ALC), game/ (INT) and optional chapter.tsv.
The measured inputs used Edge_p, Cranes_p and Mall_p respectively, without AMB.
Keep the staging directories read-only. No commercial content is in this bench.

Set BENCH to this directory, BASE and HEAD_SRC to the checkouts and A_BUILD
and B_BUILD to independent Release builds of amr_core. Enable AMR_TEST_SWITCHES
and AMR_FIGHT_DIAGNOSTICS in both. Keep generated collision revisions identical
and verify the same input manifests. Run from a fresh scratch directory.

```bash
bash "$BENCH/compare.sh" "$BASE" "$A_BUILD" "$HEAD_SRC" "$B_BUILD"
taskset -c 13 python3 "$BENCH/abba.py" ./A ./B
bash "$BENCH/arm.sh" "$BASE" "$A_BUILD" arm-a
bash "$BENCH/arm.sh" "$HEAD_SRC" "$B_BUILD" arm-b
cd A-t
for compiler in gcc clang; do
    for level in 3 2; do
        python3 "$BENCH/replay.py" "$compiler" "$level" ../arm-a ../arm-b || exit 1
    done
done
```

Choose an available CPU for taskset. The first command compares per-frame world digests and
five raw byte streams per scene. It makes a temporary instrumented copy of world.cpp.
The timing build has no trace writes. Its allocation counter counts calls to ordinary
new/new[], malloc, calloc and realloc from linked objects on the ticking thread.
It excludes boot, digest calculation and library-internal calls. ABBA reports nearest-rank
p50, p95 and p99 in ns, then total calls over 720 frames per version per scene.

The replay columns are compiler, level, function, scene, calls, baseline instructions,
reads, writes, then the three candidate counts and the number of calls that regressed
on each metric. Identical inputs run once per version and carry their exact multiplicity.
The replay expects the 32-bit World vector offsets of 34b4f1e2. Recheck offsets and
calling convention against objdump after ABI changes. The independent bitmap oracle
checks every return. Clang awake requires identical ELF files and uses code hooks alone
because a Unicorn memory hook perturbs its conditional LDRD loop.

For the host suite, run amr_unit_tests --no-skip once per substring in groups.txt with
the local data environment. For mutation checks, change one expression at a time in a
scratch checkout, rebuild arm-b, then run the GCC 3 replay. The four changes are
listed in [the engine entry](../../../docs/engine/perf-world-skelmesh-tick.md).
Require an assertion on a hostile input, then rebuild the unmodified candidate and
require a zero exit status. Never use Python's optimized mode for these tests.
