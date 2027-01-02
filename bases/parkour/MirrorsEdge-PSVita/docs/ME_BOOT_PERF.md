# SP00 boot: host measurements, GOG 41238

The default v536 reader now coalesces adjacent exports. The larger gain
requires **13 optional AMB1 files plus `plain/me-boot.id`** alongside the
original packages. No new file format, replacement package or background
loader is required. The native tails still come from the original UPKs.

These are **host** results, not a new console receipt. `MeRuntime::boot`
loads the loose config and the 13 **already expanded** `plain/*.upk` files,
links, instantiates and registers the VM. `parse_summary` rejects compressed
input. There is **no LZO or zlib inflate in this boot**. VSC1, VTX1, uploads
and presentation are outside `me_boot`; do not extrapolate these numbers to
first frame or subtract them from the [physical run](ME_SP00.md).

## Measurements

Ubuntu 24.04 WSL2, GCC 13.3, Ninja, C++17 `-O2`, data on `/mnt/e`.
The instrumented baseline is `6e951db` (unchanged reader at `e02ef83`),
the optimized core `526a9b6`. Five new processes per variant, interleaved
on the same staged tree, FRA, no OS cache flush. Raw runs use
`AMR_BODY_BLOB=0`. Each phase column below is **one actual run** selected
by median `boot_us`, not a sum of independent medians. Times in ms.

| Phase | Before | Raw | AMB1 |
|---|---:|---:|---:|
| Loose config, 140 files | 1159.315 | 867.534 | 916.070 |
| Open, summaries and tables | 167.174 | 139.120 | 140.002 |
| Link including scripts | 349.881 | 209.567 | 145.626 |
| Of which transcode | 14.585 | 11.862 | 12.344 |
| Struct and class defaults including config | 172.796 | 116.842 | 63.679 |
| Of which `apply_config` | 20.336 | 22.978 | 17.140 |
| Archetypes and other instances | 2481.633 | 1752.592 | 220.441 |
| Release and graph census | 51.337 | 49.938 | 57.392 |
| VM and final checks | 6.083 | 4.695 | 4.316 |
| **Boot through VM** | **4388.219** | **3140.288** | **1547.526** |
| Runtime `elapsed_ms` log field | 4337 | 3090 | 1495 |
| Boot min to max | 3909.935-4773.777 | 2936.076-3405.395 | 1492.151-2830.791 |
| Separate plain CLI launch to exit, median of 5 | 6126.660 | 4405.543 | 2258.558 |

`--profile` splits at the live runtime log callbacks. The legacy elapsed
field can precede the memory census due to expression evaluation order.
The process timing includes launch and graph destruction, without profiling
or hashing. File system latency on WSL varies considerably; the read counts
and bytes, not the absolute latencies, are the portable comparison.

| Package IO / memory | Before | Raw | AMB1 |
|---|---:|---:|---:|
| `fread` calls | 6053 | 3154 | 65 |
| Tables / link / defaults / other instances | 26 / 315 / 297 / 5415 | 26 / 83 / 114 / 2931 | 49 / 5 / 5 / 6 |
| Disk bytes including lookahead | 64237581 | 64213780 | 8200438 |
| Mean B per read | 10612.52 | 20359.47 | 126160.58 |
| Timed seek + read, ms | 2481.361 | 1706.975 | 87.597 |
| AMB1 CRC + decode, CPU ms | 0 | 0 | 45.392 |
| UPK bytes served / logical bytes | 40564182 / 232750284 | 40564182 / 232750284 | 53248 / 232750284 |
| `resident_graph`, B | 71759656 | 71759656 | 71759656 |
| Peak heap, glibc `memusage`, B | 116574827 | 116184330 | 114373444 |
| Max sampled glibc allocator footprint, B | 120589104 | 120204656 | 118384800 |
| Kernel peak RSS, KiB, median-time run | 121644 | 121708 | 121748 |

IO and decode are **nested** in the phase times, not additional phases.
`read_us` is wall time in package seek/read regions (including valid stamp
opens/closes). It excludes the loose config, package opens and sizing seeks.
`fread` counts are not kernel syscall counts. The 65 reads include 13 small
stamp reads. AMB1 `package_bytes` measures the original UPKs only: thirteen
4096-byte summary requests. The 13 sidecars occupy 7827000 bytes. They are
read by section; the request counters include readahead and overlaps.

Peak heap is a separate unprofiled `memusage` run per variant. The phase
samples use `mallinfo2().uordblks + hblkhd` (allocator rounding and mapping
overhead included); they are not a high-water mark. RSS is `ru_maxrss` before
hashing: the largest observed across five runs was 121920 / 122200 / 121896
KiB. Raw RSS rose by up to 280 KiB comparing these maxima, despite lower
live heap. Neither x86-64 RSS nor this heap measurement proves a Vita peak.
No heap reservation was increased.

## Reproduce and stage

Build from the same source bytes as the target. CMake hashes core files,
including line endings, into the AMB1 revision. **Recook after merging or
changing core sources.** The pack ID is SHA-256 over the concatenation of
the 13 binary UPK SHA-256 digests in runtime order. Use a fresh staging
directory outside Git. This example uses links only for host testing.

```bash
set -eu
D=/mnt/e/PSVita/Mirrors-Edge/MirrorsEdge-Data
B="$D/wt-boot-build"
S="$D/wt-boot-out/stage-new"
cmake -S . -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE=-O2 -DCMAKE_PREFIX_PATH="$D/deps/usr" \
  -DCMAKE_CXX_FLAGS="-I$D/deps/usr/include"
cmake --build "$B" -j 12 --target me_boot amr_body_cook amr_unit_tests
P=(Core Engine GameFramework Ts Tp TdGame Tutorial_p Tutorial_Art Tutorial_LW
   Tutorial_Spt Tutorial_lgts Tutorial_Bac Tutorial_Aud)
mkdir "$S" "$S/plain"
ln -s "$D/game" "$S/game"
for name in "${P[@]}"; do ln -s "$D/plain/$name.upk" "$S/plain/"; done
id=$(python3 -c 'import hashlib as h, pathlib as p, sys; print(h.sha256(b"".join(h.sha256((p.Path(sys.argv[1])/(n+".upk")).read_bytes()).digest() for n in sys.argv[2:])).hexdigest())' "$S/plain" "${P[@]}")
"$B/amr_body_cook" --packages "$D/plain" --out "$S/plain" \
  --packs "$(IFS=,; echo "${P[*]}")" --pack-id "$id"
printf '%s\n' "$id" > "$S/plain/me-boot.id"
for lang in FRA INT; do
  AMR_BODY_BLOB=0 "$B/me_boot" "$S" "$lang" --profile
  "$B/me_boot" "$S" "$lang" --profile
done
memusage "$B/me_boot" "$S" FRA
(cd "$B" && D="$S" ./amr_unit_tests && D="$S" ./amr_unit_tests me_skel_pc_sp00)
```

Treat UPKs, sidecars and stamp as **one immutable deployment**. Verify the
source hashes offline. Keep the UPKs, stage the sidecars, publish the stamp
last. Omit the stamp for the raw path. The same directory convention works
on the target; no host link or proprietary file belongs in Git. At runtime
AMB1 checks the stamp, core revision, source size, header and block CRCs,
and export index. It does **not** rehash the source UPKs. Never reuse a
stamp after editing a package, including a same-size edit. A missing or
rejected cache falls back to raw reads. Check `amb1=13`, `misses=` empty,
and 65 reads on the host; an explicit owner/worker pack ID takes precedence
over automatic directory discovery. The PC stamp never configures v690.

## Correctness and remaining work

All three paths: 116490 exports, 4717 imports, 46 shells, 0 unresolved,
11820/11820 scripts, 62417 instances, 2086 CDOs, 475176 tags, 1500 applied,
5713 inherited, 108 localized (107 INT), 0 failures, 191 Core bindings.
The post-timing SHA-256 covers the interned names, import/export resolutions,
object IDs and relationships, script bytes, reflected values including CDOs,
arrays, strings and struct defaults. It is a same-host comparison of those
values, not a hash of allocator addresses, padding or unused native tails.
All five FRA runs per variant and one INT run per variant matched:

```
FRA 5ed24f4e95da8fb34ea58fa8193d1c1347e5cc81a304570b3f4246f29dc466d2
INT e6bb1d509c05d720998e58eabdd9ceb519d4925206b7678ae63271ef92af8dfb
```

The full harness reported 1137 cases, 0 failures, 0 failed checks. Of these,
463 reported `SKIP:` for unavailable optional fixtures, notably Alice retail
data. The separate GOG offline-cook test also passed with the cache active.
Synthetic coverage includes dense runs with 512 KiB tails, unordered and
empty exports, release/reread, local stamp isolation, mismatches and malformed
stamps. The raw reader uses a 64 KiB v536 run window, stops at a 3 KiB prefix
of bodies over 10 KiB and uses 64 KiB instead of 256 KiB arena blocks.
A blind 64 KiB baseline window alone read 79114593 B (2675 calls).

An isolated host sweep read and checksummed **all** exports (not just the
114431 bodies requested during boot). One private name table and load
context per package, 13 results kept live, no concurrent linker or VM.
Raw and AMB1 agreed on 24309670 visible bytes and the ordered CacheHash
`f07e010ae0536c5c`. Five AMB1 runs per worker count, 71 reads per sweep:

| Participants | Median sweep ms | Median peak RSS KiB |
|---:|---:|---:|
| 1 | 205.336 | 44808 |
| 2 | 115.720 | 45164 |
| 3 | 90.054 | 47656 |

This does not measure ordered name relocation or a parallel boot. No runtime
workers were enabled: the extra private arenas, stack and merge work and
the single memory card need target evidence. First check the 65-read path
and actual heap on device, then time the 140 config opens and the separate
scene/texture stages. If IO still dominates, overlap one bounded section
read with owner-side parsing, without sharing mutable name tables.
