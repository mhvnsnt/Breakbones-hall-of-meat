# PS Vita build (M2 world run)

Status: the Vita app ran on the console on 2026-11-14 (commit `9ae861e`): the headless
world, input, route and game-mode runs match the host counts and pawn path exactly; game
mode reaches 27.4 fps. Scene and game rendering on hardware is blocked by DXT texture
uploads (56 of 57 return `SCE_GXM_ERROR_UNSUPPORTED`, details below). Vita3K remains the
functional renderer check; its frames are not console measurements.

## One scenario for the host and the Vita

`src/core/scenario.{h,cpp}` owns the whole run: load the packages, link,
instantiate, load and apply `Coalesced_INT.bin`, release the streamed bodies,
adopt the level, register the world/Kismet natives, start the game (GameInfo,
local player, pawn), tick N frames with scripted input, and print the summary.
Both programs call `amr::run_scenario`:

- `src/host/amr_world.cpp` implements `ScenarioHost` with stdout, `fopen` and
  `std::chrono::steady_clock`; `--ticks`, `--dt`, `--level`, `--input`,
  `--every`, `--errors`, `--coalesced` and `--kismet-trace` map to
  `ScenarioOptions`. Its output is unchanged (the three diff checks in
  `REPORT-M.md` differ only in timing values); `--memory` adds the
  resident-byte report and per-phase host allocator samples without touching
  the default lines.
- `src/vita/main.cpp` implements `ScenarioHost` with `ux0:data` stdio, the
  process clock (`sceKernelGetProcessTimeWide`), `mallinfo` and the log file. It
  adds per-phase time/heap, the count summary, tick min/median/p99/max and the
  pawn's final pose. It reads `ux0:data/amr/run.cfg` for ticks and input, so a
  run changes without rebuilding.

`ScenarioHost` methods: `now_ms`, `heap`, `load_package`, `file_exists`,
`read_text`, `log` (one line), `phase_done(name, ms, heap)` and `error`. The
scenario never prints directly (except the optional Kismet trace, host only) and
uses `%llu` with explicit casts because newlib prints `%zu` literally.
`Streaming` (docs/STREAMING.md) loads the sublevels the starting volumes and
Kismet request through the same `load_package` seam: the 14 packages are not in
`packages.txt`, the app finds them by `PackageName` in `ux0:data/amr/packages`.

Host/Vita compatibility check: every one of the host's 122 lines for
`--ticks 900 --input forward:30-150 --every 30` appears in the Vita3K log in the
same order; only the timing values and the absolute `Coalesced_INT.bin` path
differ.

## Level streaming in the Vita run

The scenario primes the starting LevelStreamingVolumes before building
collision and before `World::begin_play`; the 13 sublevel packages therefore
load through the same streamed loader and linker as the startup set. The 14th
package pair (`Chapter1_L1_Sound_01`, `Chapter1_L1_Music_01`) is requested by
`SeqAct_MultiLevelStreaming` at frame 1 and loads at frame 2.

Run `20261114T063510` (Vita3K, functional check) reports 34 streaming levels,
14 loaded, 0 failed, 30 events, 405 actors added, 10,664 objects and 166,576
tags parsed, with 0 script errors and 527 live actors. The host reports the same
numbers, the same pawn final point `(36470.95, 1512.07, 116782.99)` and 3,808
steps per tick. The streamed packages read 26,623,085 B of their 93,229,063 B
(79,556,915 B of export bodies were opened); startup packages read
23,851,716 B.

Heap (`mallinfo`, bytes): 98,212,248 used after startup, 99,586,488 peak
during the ticks, 68,082,824 at the end; arena 183,664,640 B. The collision
trace world is 40,048,524 B of it on the 32-bit build and the pawn's movement
world is 5,090,504 B, 45,139,028 B together (45% of the peak; it was
143,669,872 B and 73% before the collision storage change). The category
budget and the release rules are in "Memory choices" below. The run folder is
`../amr-data/vita3k-runs/20261114T073748`; the staging copy holds all 23 `.upk`
files (189 MB).

## Prerequisites

VitaSDK at `/Users/anezium/vitasdk` (GCC 15.2), CMake 3.16+, Ninja.

    export VITASDK=/Users/anezium/vitasdk
    export PATH=$VITASDK/bin:$PATH

## Build

    cmake -S . -B build/vita -G Ninja -DAMR_VITA=ON -DCMAKE_BUILD_TYPE=Release
    cmake --build build/vita

Output: `build/vita/amr_vita.vpk` (606,650 bytes as built on 2026-11-14 with
the scenario, player, movement, collision, streaming, the memory report and
Kismet in the link);
`build/vita/eboot.bin` and `build/vita/amr_vita.velf` are intermediates.
`AMR_CORE_SOURCES` now includes `scenario.cpp` and `streaming.cpp` next to
package, linker, script, props, instance, config, vm, natives_core,
natives_engine, world, player, movement, collision, game and kismet. The whole
core compiles with `arm-vita-eabi-g++ -std=c++17`; the only libc difference that
matters is printf (see above).

Host build (tests and the same scenario), separate directory:

    cmake -S . -B build/host-m -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build/host-m && ./build/host-m/amr_unit_tests

## Package loader: whole image or streamed bodies

`Package` has two loaders (`src/core/package.h`):

- `Mode::kWhole` keeps the file image in memory (the pre-streaming path, kept
  for comparison and for tests that build a package in memory).
- `Mode::kStream` reads the summary and the name, import and export tables at
  open, then an export body the first time a parser asks for it. An instance
  body is read only up to the end of its tagged property list; cooked native
  data after it (texture pixels, mesh data, animation curves) stays on disk.

```cpp
pkg = amr::Package::load_file(path, amr::Package::Mode::kStream, &err);
```

The host tools keep calling `Package::load_file(path, &err)`; that uses the
default mode, which `AMR_PACKAGE_MODE=whole|stream` selects. Bodies are cached
per export in 256 KiB arena blocks and dropped by `Package::release_bytes()`,
which also closes the file. The scenario calls it after instantiation and
config, before the world starts (`ScenarioOptions::release_packages`).

Measured on the host (`amr_inspect ../amr-data/packages <9 names> --read-stats`):

| package | file B | export data B | read, stream B | never read B |
| --- | ---: | ---: | ---: | ---: |
| Core | 191,236 | 68,147 | 189,411 | 0 |
| Engine | 10,818,961 | 7,729,500 | 5,505,059 | 4,711,310 |
| GameFramework | 557,234 | 329,489 | 391,595 | 69 |
| IpDrv | 167,280 | 63,488 | 167,010 | 33 |
| GFxUI | 86,521 | 30,452 | 88,071 | 33 |
| Kynapse | 292,071 | 116,499 | 291,355 | 69 |
| AliceGame | 77,112,250 | 73,314,753 | 15,716,291 | 1,651,458 |
| Chapter1_L1_P | 3,245,692 | 3,218,666 | 194,507 | 2,953,228 |
| Chapter1_L1_Doctor_Ins | 12,036,821 | 11,881,428 | 1,308,417 | 5,696,637 |
| total | 104,508,066 | 96,752,422 | 23,851,716 | 15,012,837 |

Stream reads are 7,442,855 B of summary and tables plus 16,408,861 B of body
reads, of which 15,443,970 B are kept. 86,178 of 86,903 exports are opened; the
725 never opened are exports whose class is intrinsic or not linked
(ShaderCache, StaticMesh, Level, LightMapTexture2D, ...).

## Stage the data

    tools/stage_vita_data.sh [destination]

Default destination: `.../amr-data/vita-stage/data/amr`. The script copies
every `*.upk` from `amr-data/packages` into `packages/`, copies
`Coalesced_INT.bin` from `amr-data/` (or from
`mac-run/game/AliceGame/CookedXenon/`), writes `packages.txt` with the nine
names the app loads and writes `run.cfg` (see below). It only creates
directories and copies files; it never deletes anything and writes only under
the destination.

## Run config

`ux0:data/amr/run.cfg` is read at startup. Blank lines and `#` comments are
ignored; keys and values are separated by spaces or `=`; an unknown key or a bad
value is logged and the built-in defaults are used:

    # AMR Vita run: 900 ticks, forward for frames 30..150, pose every 30 frames.
    ticks 900
    input forward:30-150
    every 30
    dt 1/30

| key | meaning | default |
| --- | --- | --- |
| `ticks` | frames to run | 900 |
| `input` | host `--input` grammar: `axis:first-last[:value]`, comma separated; frame ranges are inclusive; `none` means no input (the host run without `--input`) | `forward:30-150` |
| `every` | print the pawn pose every N frames (0 = final only) | 0 |
| `dt` | seconds per tick; a fraction such as `1/30` is evaluated in float and is the exact host default (a decimal `0.0333333` is 9 ulp smaller and breaks bit identity) | 1/30 |
| `bitdump` | 1 prints the pawn/controller float bits every frame (the host/Vita diff dump) | 0 |
| `route` | `chapter1_first_event` or `chapter1_progress` | none |
| `start` | `checkpoint`, `playerstart`, `w1_combat_checkpoint` or `w1_blade_approach` | `checkpoint` |

The axis names follow the cooked `Engine.PlayerInput` bindings: `forward` and
`back` are `aBaseY`, `strafe` `aStrafe`, `turn` the gamepad look axis `aTurn`,
`turnkey` `aBaseX`, `lookup` `aLookUp`, `up` `aUp`, `mousex`/`mousey`
`aMouseX`/`aMouseY`. A temporary 120-tick file (`ticks 120`, `input
forward:10-40,turn:20-60`) changed the run to the host's 120-tick result on the
next Vita3K start, with no rebuild.

### W1 natural fight replay

Use the W1 packages, matching cooked per-level ALC3 collision, and
`Coalesced_INT.bin`. The start resolves the authored `Trigger_9` in
`Chapter1_W1_VoT_04_S` and includes that streaming level automatically.
Set the following in `run.cfg`, then append `input ` followed by the complete,
single-line contents of `tests/replays/w1-shell-wave2-natural.input`:

    mode headless
    level Chapter1_W1_P
    start w1_blade_approach
    ticks 3950
    dt 1/30
    level_collision 2
    collision_source cooked_flags
    bitdump 1
    kismet_trace 1

The host witness is wave-two counter 2 at f3840 and
`SeqAct_FinishSequence_14` at f3902, with no script errors. The Vita releases
package bytes during startup, so compare against the host `--release-packages`
run. Use `tools/diff_host_vita.py --bits-only --expect-bit-frames 3950` for pawn
bits and check both Kismet milestones separately.

## Determinism: host and Vita produce the same float bits

Every run compares the host and the Vita as raw float bits, not printed
decimals. `AMR_BITDUMP=1` on the host and `bitdump 1` in `run.cfg` on the Vita
print one line per frame:

    bits f1 loc 470c4ba6 44d8ffbb 47e41780 vel 00000000 ... \
         rot 0 33072 0 ctrl 0 32406 0 stop 0 dx ... dist 42e76f8f

Location, velocity, acceleration, controller/pawn rotation and the route's
distance to the current waypoint are all hex. `tools/diff_host_vita.py
--require-bits host.log amr.log` compares them pairwise and exits 1 on any
difference; it also checks that every deterministic host line appears in the
Vita log in order. Timing, heap, package-read byte counts, the 32/64-bit `MB`
values and the newlib `%zu` bug are normalized (they are platform or load-policy
numbers, not simulation state).

For an explicit comparison limited to the fields emitted by `bit_dump_line`, use:

    python3 tools/diff_host_vita.py host.log amr.log --bits-only --expect-bit-frames 900

This separate mode requires complete row syntax, contiguous frame numbers from
1, the requested coverage and exact raw row equality. It ignores all other log
state and labels that narrower scope in its output. Missing, duplicate,
reordered, malformed or mutated rows fail, including signed-zero bit changes.
The default full-log comparison and `--require-bits` remain unchanged. On the
ae7bf54 hardware evidence, the explicit 900-row comparison passes; full logs
still differ on renderer diagnostic lines and signed zero in a decimal floor
normal. Neither mode establishes whole-engine state identity.

**What broke before.** `run.cfg` carried `dt 0.0333333`. That decimal parses to
`0x3d088880`, while the host default `1/30` is `0x3d088889`: 9 ulp. The first
difference is frame 2's velocity (9 ulp); the first location bit differs at
frame 175; the `chapter1_progress` stop 15 printed `35011.53` on the host and
`35011.54` on the Vita. No FMA or libm difference was needed to explain it. The
run file now uses `dt 1/30` (a fraction is evaluated in float) and the parser
also accepts a plain decimal; the staged default is `dt 1/30`.

**What is enforced now.**
* `CMakeLists.txt`: `amr_core` publishes `-ffp-contract=off` on both compilers,
  so consumers also compile inline core math with contraction disabled. Host clang contracts by default (`-ffp-contract=on`) and GCC
  for ARM defaults to `fast`, which can make the same expression round
  differently in the movement, collision and Kismet math.
* `src/core/detmath.{h,cpp}`: `sin`, `cos`, `tan`, `asin`, `acos`, `atan`,
  `atan2`, `exp`, `log`, `pow` and `fmod` are fixed double-precision
  polynomial implementations with one final float rounding and no libm call;
  `sqrt` stays the IEEE-correctly-rounded hardware root. The sine table in
  `ue_math.h` and the script math natives use the same functions.
* `detmath::configure_fp()` runs at the start of every scenario: FPCR (host
  arm64) and FPSCR (Vita) get FZ=0, DN=0 and round-to-nearest, so denormals
  survive identically.
* `-DAMR_DET_BASELINE=ON` rebuilds the pre-determinism baseline for timing
  only (libm and the compiler's default contraction); never use it for a
  compared run.

Proof (2026-11-14, `build/host-aj` and `build/vita`, Vita3K run folders under
`../amr-data/vita3k-runs-aj/20261114T1159*`, logs kept in
`../amr-data/aj-proof-20261114T115815/`):

| run | host bit frames | Vita bit frames | host lines compared | result |
| --- | ---: | ---: | ---: | --- |
| default (`input none`) | 900 | 900 | 938 | identical |
| `--input forward:30-150` | 900 | 900 | 939 | identical |
| `--route chapter1_first_event` | 900 | 900 | 958 | identical |
| `--route chapter1_progress` | 900 | 900 | 990 | identical |

Each `diff-*.txt` says `identical: ... 900 bit frames`. Counts also match: the
progress run keeps 16/16 stops, 6 touch firings, 31 event activations, 66 op
activations and ends at `(34985.15, 1453.82, 116783.00)` on both.

Host cost of the deterministic path, `chapter1_progress` over 900 ticks, ten
alternating runs on an idle M5: baseline build 0.298 ms/tick median (min
0.296), current build 0.305 ms/tick median (min 0.302), i.e. +0.007 ms/tick
(+2.3%, 268 ms -> 275 ms for the run). The 16,384-entry sine table is built once
at startup.

## Run in Vita3K

    tools/vita3k_run.py build/vita/amr_vita.vpk --timeout 900

The runner needs an isolated Vita3K copy with firmware (`../amr-vita3k` by
default). It installs the VPK under `portable/fs/ux0/app/AMRV00001`, hard-links
the staged packages, `packages.txt`, `run.cfg` and `Coalesced_INT.bin` into
`portable/fs/ux0/data/amr`, writes the `autoexit` marker (the app exits after
logging; Vita3K only writes a guest file once the guest closes it), starts the
emulator on the title, waits for the `autoexit file present` line and copies
`amr.log` plus the emulator log to `../amr-data/vita3k-runs/<time>/`. A 900-tick
cycle takes about 4 s of emulator time.

Result (2026-11-14, run `20261114T052433`, scenario with input): the host and
Vita3K agree on every count and on the pawn trajectory:

| item | host | Vita3K |
| --- | ---: | ---: |
| packages loaded / failed | 9 / 0 | 9 / 0 |
| objects, exports, imports | 86,983 / 86,903 / 3,056 | 86,983 / 86,903 / 3,056 |
| unresolved / synthesized imports | 0 / 41 | 0 / 41 |
| fields parsed / failed | 56,018 / 0 | 56,018 / 0 |
| bytecode structs exact / failed | 10,866 / 0 | 10,866 / 0 |
| instances (CDOs, archetypes, structs) | 30,160 (2,429, 271, 741) | 30,160 (2,429, 271, 741) |
| tagged values parsed / failed | 295,555 / 0 | 295,555 / 0 |
| config files / sections / keys | 110 / 217 / 4,360 | 110 / 217 / 4,360 |
| config applied / inherited | 540 / 735 | 540 / 735 |
| level actors / actors live | 90 / 116 | 90 / 116 |
| game-startup steps / recorded | 16,635 / 12 | 16,635 / 12 |
| steps per tick (900 ticks, input) | 3,192 | 3,192 |
| game time | 30.000 s | 30.000 s |
| script error groups | 0 | 0 |
| pawn final location | (36064.64, -109.95, 116785.54) | (36064.64, -109.95, 116785.54) |
| pawn final rotation / speed | (0, -18944, 0) / 0.00 | (0, -18944, 0) / 0.00 |
| VM log lines / error groups | 6,404 / 0 | 6,404 / 0 |

Object, field, instance and tagged-value totals for the host are from
`amr_inspect` and `amr_instances` on the same nine packages; the Vita figures
are the scenario counters (the host scenario computes the same values but only
`amr_world`'s printed lines are compared line by line).

Pawn trajectory from the `pose frame` lines (identical on both):

| frame | location | speed | ground speed |
| ---: | --- | ---: | ---: |
| 0 | (36633.00, 2159.00, 116785.54) | 0.00 | 400 |
| 30 | (36633.00, 2159.00, 116785.54) | 0.00 | 150 |
| 60 | (36513.59, 1682.31, 116785.54) | 585.00 | 585 |
| 150 | (36087.14, -20.10, 116785.54) | 585.00 | 585 |
| 180 | (36064.64, -109.94, 116785.54) | 0.10 | 150 |
| 900 | (36064.64, -109.95, 116785.54) | 0.00 | 150 |

Phases and heap in Vita3K (not a Vita measurement; `mallinfo` bytes):

| phase | ms | heap used after |
| --- | ---: | ---: |
| load (9 packages) | 101.6 | 10,146,344 |
| link | 534.7 | 43,177,112 |
| config load | 7.0 | 43,744,160 |
| config apply | 57.2 | 46,431,112 |
| instantiate | 1,432.9 | 68,117,384 |
| release bodies | 0.3 | 49,946,688 |
| adopt | 1.6 | 51,020,816 |
| startup | 38.3 | 51,141,120 |
| ticks (900) | 773.7 | 51,900,928 |

Tick times: min 0.798 ms, median 0.836 ms, p99 0.899 ms, max 14.482 ms
(0.860 ms per tick mean). Heap at the end of the run 16,419,808 B; peak
68,117,384 B at instantiate. `vm calls 220,296 native calls 429,927 max depth
10`.

## Install on the console (manual)

1. Copy the staging `amr` folder to `ux0:data/amr`, so
   `ux0:data/amr/packages/*.upk`, `ux0:data/amr/Coalesced_INT.bin`,
   `ux0:data/amr/packages.txt` and `ux0:data/amr/run.cfg` exist. Only missing or
   changed files need to be uploaded.
2. Back up `ux0:app/AMRV00001/eboot.bin` to `../amr-data/console-backup/`, then
   replace it with `build/vita/eboot.bin`. The title id and `param.sfo` do not
   change, so no VPK reinstall is needed. Write only under `ux0:data/amr/` and
   that eboot.
3. Launch (`vitacompanion`, port 1338: `launch AMRV00001`). With no `autoexit`
   marker on the console, the app waits for START after logging.

## Console runs (2026-11-14, commit `9ae861e`)

Build and stage from a clean export, never the working tree:

    git archive HEAD | tar -x -C ../amr-data/console-build/src-9ae861e
    cd ../amr-data/console-build/src-9ae861e
    export VITASDK=/Users/anezium/vitasdk PATH=$VITASDK/bin:$PATH
    cmake -S . -B build/vita -G Ninja -DAMR_VITA=ON -DCMAKE_BUILD_TYPE=Release
    cmake --build build/vita
    tools/stage_vita_data.sh

Generate the scene with the export's converter (`amr_meshes`; HEAD reads VSC1 v1 only, the
working tree's v2 file is rejected):

    ./build/host/amr_meshes --packages /Users/anezium/vita-j0/madness-spike/amr-data/packages \
      --scene /Users/anezium/vita-j0/madness-spike/amr-data/console-stage/scene \
      --preview /Users/anezium/vita-j0/madness-spike/amr-data/console-stage/preview \
      --textures /Users/anezium/vita-j0/madness-spike/amr-data/vita-textures --no-obj

Back up `ux0:app/AMRV00001/eboot.bin` first, then upload with ONE FTP session (sequential
`storbinary`; concurrent connections wedge the server): the missing `packages/*.upk`,
`Coalesced_INT.bin`, `packages.txt`, `Chapter1_L1.vsc`, `vita-textures/*.vtex`,
`alice/` and `shaders/*.gxp` to `ux0:app/AMRV00001/shaders/`. 111,188,725 B took 73.8 s.
Replace `ux0:app/AMRV00001/eboot.bin`; title id and `param.sfo` do not change.

`ux0:data/amr/run.cfg` per run (all need the `ux0:data/amr/autoexit` marker to exit without
START; scene mode uses it to stop after 300 frames):

    # a: headless default (input defaults to forward:30-150)
    ticks 900
    every 30
    dt 1/30

b adds `input forward:30-150`; c adds `route chapter1_first_event`; d adds `mode scene`;
e adds `mode game`, `autopilot 1` and the route.

Launch, wait for the app to exit, then fetch the log (a `RETR` while the app holds its 256 MiB
heap fails with `550 Could not allocate memory`):

    printf 'launch AMRV00001\n' | nc -w 8 192.168.1.23 1338
    python3 - <<'EOF'
    import ftplib
    ftp = ftplib.FTP(); ftp.connect('192.168.1.23', 1337, timeout=60); ftp.login(); ftp.set_pasv(True)
    with open('../amr-data/console-runs/20261114-a-headless-default.log', 'wb') as f:
        ftp.retrbinary('RETR ux0:/data/amr/amr.log', f.write)
    ftp.quit()
    EOF

Screenshots (device 0 is the Vita's UVC webcam):

    ffmpeg -hide_banner -loglevel error -y -f avfoundation -framerate 30 \
      -video_size 960x544 -pixel_format uyvy422 -i "0" -frames:v 1 ../amr-data/console-shots/<name>.png

Measured on the console, headless run a: load 3,062 ms (Vita3K 104), link 5,240 (601),
instantiate 19,160 (1,439), collision 35,417 (3,841), 900 ticks 28,661 (3,487), tick median
29.70 (3.72) ms, heap peak 106,880,664 B. Counts, 3,808 steps per tick, Kismet and the pawn path
are identical to the host and Vita3K; the route pawn is (35798.38, 1584.69, 116783.00). Game
mode: frame median 36.54 ms, 27.4 fps, tick 26.83 + skin 8.99 ms; 30 fps is not met even before
real draws. Scene/game textures: only the G8 texture loads; all DXT1/DXT5 base levels return
`SCE_GXM_ERROR_UNSUPPORTED` from `sceGxmTextureInitLinear`, so the screen is grey. See
`../REPORT-AG.md` for the full tables and the proposed swizzled-texture fix.

## Log contents

`ux0:data/amr/amr.log`, created under `ux0:data/amr`, stdio with a flush after
every line, mirrored to stdout (Vita3K copies TTY output into its own log).

- build date/time, requested newlib heap and main stack, log path, kernel free
  memory and `mallinfo` before.
- `run config` line, then per package: file size, load time, version, name,
  import and export counts, heap used.
- `phase <name> <ms> ms, heap arena/used/free` after load, link, config load,
  config apply, instantiate, release, release_bodies, adopt, collision, startup
  and ticks.
- the host `amr_world` summary lines: config, level actors, collision, `stream
  fN` events, startup, the startup steps, input, `pose frame` lines, `final`,
  player ticks, tick total, actor summary, streaming summary, script error
  groups, runtime notes, VM log lines.
- `scenario result`, count summary (`counts`, `fields`, `instances`, `config`,
  `package reads`, `export bodies resident`), `tick ms min/median/p99/max`,
  `tick steps`, `pawn final location`, `vm calls`, then kernel memory and heap
  after, then the START wait (or `autoexit file present`).
- when `ux0:data/amr/memory` exists: the resident-byte report (`memory after
  startup` / `memory at end`, one line per category and per package) before the
  count summary.

Out-of-memory, I/O errors and `VmError` are caught inside the scenario or here
and logged; the program then stops the run instead of crashing.

## Memory choices

- `_newlib_heap_size_user = 256 MiB` (`src/vita/main.cpp`). The SDK default is
  128 MiB. The streamed loader reads 23,851,716 B of the startup packages'
  104,508,066 B on disk and keeps 15,443,970 B of bodies; the streamed run adds
  26,623,085 B of reads for 14 sublevels. Peak heap after streaming and the
  collision worlds is 99,586,488 B of the 256 MiB request.
- `sceUserMainThreadStackSize = 1 MiB`, above the SDK default, because linking
  and instantiation recurse.
- `ATTRIBUTE2=12` in the generated `param.sfo` (read back from the VPK), the
  community convention for the extended-memory budget (365 MiB instead of the
  normal 256 MiB). The SDK headers do not document this field; its meaning and
  the real budget are unverified.

### Resident-byte report and budget

`amr_world --memory` prints the report on the host; the app prints it when
`ux0:data/amr/memory` exists, so a default run keeps its old log. Every number
is a counter: `Package::memory()` returns the name/import/export vector
capacities, the body arena block sizes and the parser scratch buffer;
`Linker::memory_report()` walks every object once and adds its dynamic type's
`sizeof`, its property buffer (`props_size`), the Str/Array payloads inside it
(`ScriptArray::max` times the element stride), the bytecode vector capacity,
the field vector/map capacities and the path index; the collision rows are
`CollisionStats::bytes`. "other" is the platform heap sample minus those
counters, so allocator metadata, the config database, the world/Kismet runtime
and the VM logs are visible instead of being guessed into a category.

Runs `20261114T071059` (before), `20261114T071634` (package/linker compaction)
and `20261114T073359` (compact collision storage, the final run), all in Vita3K, 900 ticks,
bytes used after startup. The first two are the split measured in `REPORT-Q.md`
(the before run is the same working tree with only the release calls and the
compacting steps disabled, so its totals match run `20261114T063510` in
`REPORT-N.md` within 5 KB).

| category | before | after Q | compacted |
|---|---:|---:|---:|
| collision trace + movement worlds | 143,669,872 | 143,669,872 | 45,139,028 |
| package name/import/export tables | 5,324,744 | 5,324,744 | 5,324,744 |
| package export bodies (arena) | 8,650,752 | 0 | 0 |
| package parser scratch | 489,906 | 0 | 0 |
| object structs (98,259) | 9,962,952 | 9,962,952 | 9,962,952 |
| object/slot vectors | 1,048,576 | 1,048,576 | 1,048,576 |
| property buffers (40,152) | 9,537,859 | 9,537,859 | 9,537,859 |
| property strings/arrays | 6,972,900 | 6,972,900 | 6,972,900 |
| script bytecode vectors | 2,447,386 | 1,694,611 | 1,694,611 |
| struct defaults | 24,969 | 24,969 | 24,969 |
| field vectors + function maps | 2,212,036 | 1,545,248 | 1,545,248 |
| path index (91,735 paths) | 9,187,766 | 7,304,853 | 7,304,853 |
| interned name table (42,767) | 3,488,528 | 3,488,528 | 3,488,528 |
| other (config, world, Kismet, VM, allocator) | 9,133,882 | 6,167,824 | 6,167,980 |
| **heap after startup** | **212,152,128** | **196,742,936** | **98,212,248** |
| **peak during the ticks** | **214,596,184** | **198,115,720** | **99,586,488** |
| heap after the run (linker gone) | 166,590,584 | 166,613,960 | 68,082,824 |

The reductions: level packages release their export-body arena right after
instantiation and keep the file open for the collision build; after collision
every package releases bodies and closes its file, and later levels release on
adoption (docs/STREAMING.md). `Linker::link()` compacts the field vectors,
bytecode vectors and function maps and uses a pooled, open-addressed path index
instead of a `std::string`/`vector` per path. Property buffers, the object
graph and the name table are unchanged. The collision worlds now index one
shared float vertex pool (exact duplicate merge), a 16-byte triangle and a
32-byte BVH node; docs/COLLISION.md has the split and the exactness argument.

Peak floor in this build: 45,139,028 B of collision + 53,073,220 B of
everything else + 1,374,240 B of tick-time growth = 99,586,488 B, under the
120 MB target. The trace world (899,376 triangles) is 40,048,524 B
instead of 127,653,568 B and the movement world 5,090,504 B instead of
16,016,304 B on the 32-bit build. The exact design reached the target, so the
quantised-BVH proposal in `REPORT-Q.md` was not needed.

## Not tested

The whole run on hardware: heap reservation, malloc behaviour at 70 MB used,
`ux0:data` I/O, timings, log flushing, START polling, `sceKernelExitProcess` and
the eboot replacement were not exercised on a console. No rendering; no VPK
reinstall is needed for an eboot-only update.
