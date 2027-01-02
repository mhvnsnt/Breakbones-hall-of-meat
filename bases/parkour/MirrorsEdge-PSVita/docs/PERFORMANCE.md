# Performance: the script VM and the world tick

Measured on an Apple M5 (macOS 26.6, clang -O3 `Release`) with `amr_world` on the first-level
run: two levels, 14 streamed sublevels, local player, walking with collision. Vita3K numbers are
emulator numbers, not a console measurement (see the end of this file). Every figure here comes
with the command that produced it; nothing is extrapolated from the console.

## Result

The work in this brief (commits `e61d28a`, `4dcb2b0`, `8565fea`, `10b43b6`) was measured
against the same tree with only those changes reverted, so the other work in the checkout
(actor collision, animation trees, streaming) is identical on both sides.

| 900 ticks, `amr_world ../amr-data/packages` | before | after | change |
|---|---:|---:|---:|
| default levels | 1.263 ms/tick | 0.182 ms/tick | -85.6% |
| `--input forward:30-150` | 1.217 ms/tick | 0.183 ms/tick | -85.0% |
| `--kismet-trace` | 1.182 ms/tick | 0.181 ms/tick | -84.7% |
| steps per tick (default / input) | 3,784 / 3,808 | 3,784 / 3,808 | identical |
| script steps per second (input) | 3.1 M | 20.8 M | 6.6x |
| heap allocations per tick | 2,364 | 949 | -60% |
| allocated bytes per tick | 669,207 | 104,869 | -84% |

Medians of three runs each, 900 ticks. A second five-run pair gave 1.208 -> 0.189 ms/tick for the
input command, so read the ranges as about -84% to -86%. On the tree as this work started (before
the actor-collision tick existed) the same changes measured 0.307 -> 0.106 ms/tick, i.e. -65%; the
new engine-side collision code performs many more property lookups per tick, which the caches
below remove, so the same code saves more on the current tree.

No behaviour changed: the three `amr_world` outputs above, the `amr_run` CSV (9,385 rows) and
the 190 unit cases are identical before and after, apart from the timing lines. Verified by
diffing the before/after binaries built from one frozen snapshot. The tracked
`tests/golden/script_smoke.csv` is older than other agents' native work and already differed
before this change; `REPORT-V.md` has the detail.

## Method

- Host time: `amr_world` prints `st->tick_total_ms` around the tick loop only, so load, link,
  startup, streaming and teardown are excluded. Three runs per command, median.
- Where the time goes: `xctrace record --template 'Time Profiler'` and `sample` over 20,000 and
  60,000 tick runs. The tables below are self-time shares from `sample` (1 ms interval, 6 s
  window, about 4,630 samples each) and inclusive shares from `xctrace` for the tick phase.
- Counts per tick: temporary counters compiled into a private build (per token, per native
  index, `find_function`, name interns) and a global `operator new`/`delete` interposer linked
  into a private `amr_world`; each was run with `--ticks 0` and `--ticks 900` and the difference
  divided by 900. The counters are not in the committed build.

## Profile before

Tick phase of the pre-change tree, 20,000 ticks, 6,495 samples (inclusive shares of the run;
`World::tick` is 91% of the samples, the rest is load/link/startup):

| category | share |
|---|---:|
| `World::tick` | 91% |
| `World::event` (Tick on every actor) | 36% |
| `Vm::call` / `process_internal` | 30% / 29% |
| `World::prop_of` | 27% |
| `Struct::find_prop` | 25% |
| `NameTable::make/intern` | 16% |
| `Kismet::tick` (Matinee 12%) | 19% |
| `LocalPlayer::tick` | 18% |
| `World::get_float` / `get_bool` | 11% / 11% |
| `World::prop` | 10% |
| `World::is_live` | 9% |

Self time on the final tree with only this work reverted, 200,000 ticks, 4,633 samples:

| function | samples | share |
|---|---:|---:|
| `Struct::find_prop` | 3,097 | 67% |
| `NameTable::intern(std::string)` | 174 | 3.8% |
| `memmove` / `memcmp` | 130 / 125 | 2.8 / 2.7% |
| `unordered_map<string>::find` | 91 | 2.0% |
| `Vm::step` | 74 | 1.6% |
| `World::prop` | 71 | 1.5% |
| `memset` | 52 | 1.1% |

The host called `Struct::find_prop` about 9,000 times per tick (2.3 M times on `Engine.Actor`
alone in 900 ticks) because the engine-side helpers look properties up by name on every actor,
every frame. Each call scanned the class's inherited property list.

## Counts per tick

Pre-change tree, 900 ticks, `forward:30-150`:

| item | per tick |
|---|---:|
| script steps | 3,808 |
| script function calls (bytecode `call_function`) | 204 |
| host-driven calls (`Vm::call`: events, timers) | 525 |
| native calls | 475 |
| `find_function` lookups | 713 |
| name interns (`NameTable::intern`) | 5,109 |
| heap allocations | 1,472 |

Top opcodes and natives (identical after, the script is unchanged):

| token | per tick | | native | per tick |
|---|---:|---|---|---:|
| `EX_InstanceVariable` 01 | 683 | | `AndAnd_BoolBool` | 78 |
| `EX_Nothing` 0B | 593 | | `NotEqual_ObjectObject` | 67 |
| `EX_LocalVariable` 00 | 453 | | `Not_PreBool` | 40 |
| `EX_JumpIfNot` 07 | 229 | | `OrOr_BoolBool` | 30 |
| `EX_Context` 19 | 206 | | `EqualEqual_ObjectObject` | 29 |
| `EX_VirtualFunction` 1B | 188 | | `Greater_FloatFloat` | 28 |
| `EX_Let` 0F | 180 | | `Multiply_FloatFloat` | 21 |
| `EX_BoolVariable` 2D | 142 | | `EqualEqual_IntInt` | 17 |
| `EX_NoObject` 2A | 107 | | `Abs` | 13 |
| `EX_PrimitiveCast` 38 | 82 | | `Less_FloatFloat` | 13 |

## Profile after

Self time on the same tree with the changes, 200,000 ticks, 4,633 samples:

| function | samples | share |
|---|---:|---:|
| allocator (`deduplicated_symbol`) | 446 | 9.6% |
| `Struct::find_prop` | 361 | 7.8% |
| `memcmp` | 313 | 6.8% |
| `Vm::step` | 265 | 5.7% |
| `memmove` / `strlen` | 163 / 157 | 3.5 / 3.4% |
| `Kismet::process_impulses` | 142 | 3.1% |
| `Object::is_a` | 140 | 3.0% |
| `NameTable::intern(const char*)` | 114 | 2.5% |
| `free` / `trace_node` | 111 / 111 | 2.4 / 2.4% |
| `World::prop_of` / `Object::path` | 106 / 96 | 2.3 / 2.1% |

`find_prop` fell from 67% to 7.8% of the samples. File reads from on-demand streaming did not
sample in this window; they show up in runs that cross a level body read and are out of scope.

## What changed

1. **Name lookups are pointer-memoised** (`names.h`). `NameTable::intern(const char*)` keeps a
   memo keyed by the caller's pointer and re-checks the text, so a hit is a pointer hash and one
   `strcmp` instead of building a lower-case string and hashing it. The engine helpers all pass
   string literals; the memo is also correct for any other buffer because of the text check.
2. **Property lookups are cached** (`linker.cpp`). `Struct::find_prop` caches `(struct, name)` once
   the struct has more than 16 properties, including misses. Layouts are immutable after linking;
   a generation counter bumped by each `Linker` construction keeps a recycled `Struct` address in
   the unit tests from hitting a previous table's entry.
3. **The world binds its hot properties once** (`world.*`). `bDeleteMe`, `bTickIsDisabled`,
   `LifeSpan`, `Timers`, `bStatic` and `bNoDelete` are resolved in the constructor; the tick loop
   reads their offsets directly. `prop_of` has a small direct-mapped `(class, literal)` cache with
   a text check, `get_bool`/`set_bool` no longer look the property up twice, and the per-tick actor
   snapshot is a reused buffer instead of a fresh `std::vector`.
4. **Event parameters live on the stack** (`world.*`). A host event allocates nothing for the
   common small parameter block; a large one falls back to a vector. The destroy walk after the
   call only visits kinds that can own heap memory.
5. **The VM allocates less** (`vm.*`). Out-parameter lists up to 16 entries, temporaries up to
   64 bytes and the discarded-result buffers are frame members or stack buffers; `foreach` takes
   the native's lambda directly instead of a `std::function`. `find_function` caches
   `(class, state, name)` in a 1,024-entry direct-mapped table and a one-entry cache answers the
   state-frame lookup that every event, virtual call and `ProcessState` performs.
6. **Scalar copies are a memcpy** (`props.*`). `prop_copy` (and the VM's variable reads) copy
   byte/int/float/name/object kinds directly; only bool bitfields, strings, arrays and structs
   take the general path.

## Console risks

The Vita is a 444 MHz Cortex-A9: in-order, 32 KB L1, no store forwarding of the kind the M5 has.
The host figures say which work was removed, not what the console will cost:

- Every cache here is a pointer-keyed hash map or direct-mapped table. They remove O(props)
  scans, but they still chase nodes; on the A9 a hash miss costs more than on the M5. The
  property cache in `Struct::find_prop` is bounded by the number of distinct (struct, name) pairs
  the engine asks for, about a few thousand, a few hundred KB at most.
- The function cache is 32 KB per VM and the world caches about 30 KB; together under 100 KB,
  acceptable against the 99.6 MB peak measured for the Vita run.
- First use of a (class, name) or (class, state, name) pair fills a cache entry during gameplay,
  so a frame that introduces new script names is slower than the steady state. The 900-tick run
  fills them during startup; a level change may refill a few.
- Floating point: nothing here changes arithmetic order. `collision.cpp` keeps
  `-ffp-contract=off`; the VM's scalar memcpy fast path does not touch float math.
- The removal of the per-call 1 KB zero fill of the statement buffer relies on the evaluator
  writing the destination before reading it (it does for every token, and discarded values are
  destroyed at the use site). If a future native reads its result buffer before writing, it must
  zero its own buffer.

## Next candidates

1. The streaming module reads package bodies during ticks (`read` is the largest remaining self
   time). Prefetching a level's body before the frame or reading it in bigger chunks would remove
   that I/O from the tick.
2. `Vm::step` is now the largest code-side item. A computed-goto dispatch (GCC/Clang support it
   on both targets) and caching the property pointer in the bytecode stream at load time are the
   next two wins; both need a bytecode pass that is out of scope here.
3. `Object::is_a` walks the class chain per actor per query. A per-class depth or a precomputed
   `(class, target)` bit would make it a compare.
4. Matinee still resolves its curve and track properties by name every frame; resolving them once
   per `Play` (as `Matinee::curve` already caches some of them) would remove the rest.
5. The actor collision tick allocates about 1,100 times per frame on the current tree (the
   remaining dominant allocation source); a per-actor scratch shape would remove most of it.

## Startup: load, link, instantiate and collision

The console startup (34.8 s to the first tick, `REPORT-CONSOLE-att6-9550f10.md`) is card-I/O bound
in the collision phase and allocation bound in instantiation, not tick bound. Host Release,
`amr_world --start checkpoint --release-packages --ticks 1`, medians of eight alternating pairs
against the same tree with these commits reverted:

| host phase | before | after | change |
|---|---:|---:|---:|
| load | 6.5 ms | 6.8 ms | noise |
| link | 56.1 ms | 50.1 ms | -11% |
| config load / apply | 0.9 / 4.2 ms | 0.9 / 4.0 ms | -5% |
| instantiate | 88.2 ms | 55.2 ms | -37% |
| collision (cooked L1 world) | 11.7 ms | 42.5 ms | +31 ms of decode for 23.0 MB less transfer |
| startup (game start) | 1.1 ms | 1.0 ms | - |
| whole process CPU | 0.30 s | 0.24 s | -20% |

Instantiation destroyed and deep-copied every property buffer twice per object (the body parser
resets the same buffer), interned a two-name diagnostic key for every tag, interned the property
kind's Name per tag, and rebuilt each object path through one new string per outer level. Per run
the deep copies drop 62,240 -> 32,081 and name interning 709,197 -> 242,845; the instantiated
world is unchanged (900 raw bit rows identical).

The collision cache is now an LZ4 block container (ACC1 v3, `docs/COLLISION.md`): 36,599,676 ->
13,588,143 bytes for L1. The device reads multi-megabyte `fread`s from ux0 at 3-4 MB/s (M0's
whole-file package read 3.06, the scene load 3.7, the v2 cache 3.9), so those 23.0 MB are the
phase. Host CPU rises by 31 ms for the decode; at the A9's memcpy-scale LZ4 decode speed that is
well under a second there. The loader also reads in 64 KiB pieces, the shape `PackageFile` uses
for package bodies, which measures several times faster per byte than one huge read on this
device (config apply reads 3.94 MB of bodies in 250 ms).

Device I/O volumes per phase, measured on the host through the same package reader: load 0.59 MB,
link 5.17 MB, config apply 3.94 MB, instantiate 24.17 MB, collision 21.08 MB (13.59 MB cache +
7.43 MB streamed level bodies). Expected console effect: instantiate 17.1 s -> about 11 s (its
console/host ratio is ~177x, dominated by newlib allocation), collision 10.3 s -> 3-5 s
(22.9 MB less transfer at 3-4 MB/s minus the decode), link 4.3 s -> about 4 s. That is roughly
34.8 s -> 23-25 s to the first tick, a host-model estimate, not a console measurement.

## Reproduction

    cmake -S . -B build/host-v -DCMAKE_BUILD_TYPE=Release && cmake --build build/host-v
    ./build/host-v/amr_unit_tests
    ./build/host-v/amr_world ../amr-data/packages --ticks 900
    ./build/host-v/amr_world ../amr-data/packages --ticks 900 --input forward:30-150
    ./build/host-v/amr_world ../amr-data/packages --ticks 900 --kismet-trace
    ./build/host-v/amr_run ../amr-data/packages Core Engine GameFramework IpDrv GFxUI Kynapse \
        AliceGame Chapter1_L1_P Chapter1_L1_Doctor_Ins --csv /tmp/smoke.csv

Vita build and emulator run (Vita3K, not a console):

    VITASDK=~/vitasdk cmake -S . -B build/vita -G Ninja -DAMR_VITA=ON -DCMAKE_BUILD_TYPE=Release
    VITASDK=~/vitasdk cmake --build build/vita
    tools/stage_vita_data.sh
    python3 tools/vita3k_run.py build/vita/amr_vita.vpk

Vita3K figures are recorded in `REPORT-V.md`; they are emulator numbers and say nothing about
the console's frame time.

## The tick's audio share: the mix runs inside the tick

`run_scenario` calls `audio_tick(dt)` between `world.tick` and the frame timer, so the whole mixer
is billed to `tick ms`. On the console that is not a rounding error: att12 (`bc00ca6`, frames
601..900) reports `tick 16.04 ms` with `audio mix: ... 6.161 ms per tick`, i.e. **38% of the tick
is the software mixer**, 9.9 ms is the world. The host agrees on the share (`amr_world --audio-trace`
with the checkpoint route: 0.067 ms of a 0.151 ms tick, 44%), which is why the two ends calibrate
per zone: host tick 0.151 ms <-> console 16.04 ms is about 106x, host mix 0.067 <-> 6.161 is 92x.

Most of that mix was silence. In this level every distance-attenuated emitter sits outside its
`radius_max` for the whole paced route: 7 of the 8 voices, 90% of all voice-frames, have
`distance_gain == 0` exactly (`--audio-levels`: 5,913 of 6,529 voice-ticks `attenuation=0`). The
mixer resampled 1,600 frames of it per voice per tick anyway. A zero-gain voice now skips the
decode, the interpolation and the accumulate, while still advancing its cursor one `step` per
output frame and running the loop wrap, so the source position, `frames_played` and the Finish
event are unchanged; Vorbis is excluded because its cursor advance also consumes the decoder ring,
which one refill cannot skip a long silent stretch of. The two per-tick float scratch buffers are
also reused instead of allocated.

Proof (`bc00ca6` + this work, `amr_world ... --audio-wav`, the same cue activation as the console:
13 cues, 26 nodes, 976 assets, 9 requests): 20,000 ticks of mixed PCM are **byte-identical**
(`b03faafd...`, 128,000,048 B WAV) and so is every `audio` trace line; mix 0.0667 -> 0.0479 ms per
tick on the host (-28%), tick 0.151 -> 0.130 ms. The console estimate is the mixer's own split from
att12: IMA voices and their block decodes are 3.27 s of the 5.54 s total (59%), so ~2.5-3.6 ms of
the tick goes away. `game` logs `audio mix voices:` with the silent share so the next run settles it.

## One skin dispatch per frame

The game loop ran Alice (body split over the lanes) and then the level's rows (whole rows) as two
dispatches, each with its own wake and barrier, and copied every skinned outfit vertex into the
renderer's buffer afterwards. Both now share one item list - Alice's stream in 256-vertex chunks
plus one item per visible row - assigned largest first to the least loaded lane, with a single
barrier and no copy (an outfit skins straight into the renderer's part buffer). Positions stay
byte-identical: the body's `255/total` divide became a `constexpr` table that holds the same
correctly rounded value (`tests/unit/test_skin_normals.cpp` checks all 1,020 sums against the
core's division and both loops against each other).

`amr_skin_cost` prints the frame attribution the device total calibrates to (5.53 ms of skin at
att12): Alice's body 3.12 ms (56%), her four London outfit pieces 0.43 ms (8%), the kept level rows
1.98 ms (36%), from 49.2 us of host Release work per frame (89x). The body is the expensive half
because its positions take the actor matrix after the palette (two `mat4_point`s per vertex, which
the byte-identity rule keeps separate); precombining them would halve it but changes the rounding.

## Frame records of the Mirror's Edge build

Every run on the console records every frame: the real interval, the time of each stage on both
threads, the GPU completion times, the pawn position and the draw count (`src/vita/frame_probe.h`).
A record is 96 bytes in memory reserved at boot; the last 32768 frames are kept (18 minutes at
30 FPS). Nothing is formatted or written while the game plays: the records go to
`ux0:data/MirrorsEdge/frames/<date>.bin` when the pause menu opens and when a scene ends. Quitting with the
PS button without opening the pause menu loses the frames since the last write.

`python tools/frame_probe.py RUN.bin` prints the rate, the percentiles, the share of late frames
and the mean of each stage per scene; `--worst 20` lists the slowest frames with their position and
`--csv` exports all of them. An empty `ux0:data/MirrorsEdge/frames.off` turns the probe off, to measure what
the record itself costs.

## Instructions per tick on a whole route

`ME_ROUTE_COST=1` makes `me_auto_player` write `TABLE.cost.tsv`: per tick the retired instructions of the
world, script, animation, collision and Kismet phases, and a hash of every actor's place, turn, speed and
physics. It needs an Apple Silicon host. The touch index then runs as on the console, without its audit.
`tools/route_cost.py table` prints median, p95 and mean per section, `same` compares two runs tick by tick.

The hash in that table covers only the place, the speed and the physics of the actors. `ME_ROUTE_STATE_HASH=N` writes
`TABLE.state.tsv`: a hash of `LastRenderTime` of all actors after each tick, and of every property of every object, also
of those that the game made, after each Nth. `N:FROM:TO` also hashes each tick from FROM to TO. One hash takes 0.2 s, so
use 60 for a whole route. Give both runs the same measuring switches, and `ME_SKIN_HASH=1`: the time when a guard was last
drawn depends on his skinning, and without a capture nobody is ever drawn.

`ME_ROUTE_WRONG=timer:7075` spoils one thing of one guard at that tick, on purpose: `timer`, `weapon`, `enemy`, or `skip`
for a tick that he misses. A check that stays green on such a run proves nothing.

`me_auto_player` refuses a stage where a zone of the chapter has no collision, or an `alc3.sources` that is absent or of
another core. `ME_ROUTE_PART_STAGE=1` plays it all the same. A run ends with exit 1 when the zones that it entered are not
those of its checkpoints.

`ME_ROUTE_PAUSE=0,300` prints the heap in play at these ticks of `me_auto_player`, and ends the run at the last. With
`ME_ROUTE_MENUS=FOLDER:FOLDER` (the packages of the real menus) it also opens the pause, its options and four pages there.
A pause that a film refuses ends the run; `ME_ROUTE_PAUSE_REFUSED=1` prints a line and goes on.
`ME_ROUTE_HEAP=1` writes the least and the most heap of each chapter part to `TABLE.live.tsv`, on Linux from every tick.
`tools/menu_memory/README.md` is the gate that uses both.

`ME_ROUTE_DUMP=1441,2000` writes the whole world after these ticks to `TABLE.1441.dump`, 125 MB each.
Take the ticks around the first difference and delete the files after that.
`tools/world_pairs.py A.dump B.dump` pairs the objects of two of them, the loaded ones and those that the game made, and
prints each difference by object and property, and the actors that stand elsewhere in the list. The runs may make their
objects in another order. What C++ keeps outside the properties is not in it.

`ME_ROUTE_COST_STACKS=FROM:TO` adds the callers of each collision query between two frames and
`ME_ROUTE_COST_SAMPLES=FROM:TO` a sampling profile of the tick. Build with `-gline-tables-only` to read the
profile per source line (`lines`). The hooks in `perf.h` do not exist in the console build.

`ME_ROUTE_COST_OVER=N` keeps only the callers of the ticks whose collision costs at least N instructions, to see what
fills the slow ticks. The number of ticks kept goes to the error output.

`cmake -DME_CACHE_MODEL=ON` builds a player that sends every load and store through a model of the console's data cache:
32 KB L1, 2 MB L2 (`ME_CACHE_L2_KB` for a smaller share), 32-byte lines. `ME_ROUTE_COST_CACHE=FROM:TO` counts between two
frames and `route_cost.py cache` prints, for each phase of the tick, the misses and the distinct lines it touches,
then the functions and source lines of one phase. The distinct lines agree with the console best: 2,825 for Kismet in Office,
0.83 ms of measured wait at 290 ns a line. The model runs the
host's code, with 64-bit pointers, no prefetch and one core. Use it to compare two layouts, not to predict a time.
