# Porting progress

A milestone is marked passed only with the command, the evidence and its limits. Host results
come from an Apple M5; console results from the user's PS Vita (192.168.1.23).

| Milestone | Status | Evidence |
|---|---|---|
| M0 runtime builds and starts on the Vita | **passed on hardware** (2026-11-13) | below |
| M1 package loading and valid objects | **passed on host** (console: loading and linking only) | below |
| M2 UnrealScript and native dispatch | **passed on hardware** (2026-11-14): real script, GameInfo, PlayerController and Pawn, 900 ticks, no script error; every count and the pawn path equal the host and Vita3K | below |
| M3 scene with a controllable camera | **in progress on hardware**: complete assets, Alice/outfit visible, remaining black/material regions; physical camera qualification open | latest pass below |
| M4 animated character with movement and collision | **in progress on hardware**: 900 AnimTree poses, public-axis route and common collision; physical-pad and dynamic-collision qualification open | latest pass below |
| M5 first interactive sequence (Kismet, Matinee) | **in progress**: natural context event and touch progression on hardware, violinist cue path; visible UI/camera effects remain placeholders | latest pass below |
| M6 sustained gameplay, save/load, performance | not started | |

## Latest integrated hardware evidence (2026-11-14, ae7bf54)

Complete staging resolves the earlier Pubs/outfit/audio omissions. All 14
checkpoint packages load, 976 audio assets register, and the character remains
on its live AnimTree. Natural progress reaches 16/16 stops through public axes
and the same collision policy as manual input: six touch firings, one context
event, zero script-error groups. The 900 raw pawn/controller/route bit rows match
the host byte-for-byte. This does not cover the whole engine: the full log
comparator still flags added renderer lines and signed zero in a decimal floor
normal. Physical-pad play and visible UI/camera effects remain open.

The uninstrumented paced 7940e0e run measures median35.02ms work/frame (28.6fps),
including9.010ms audio mix/tick and7.80ms skin. Audio accepted/played1440000 frames,
dropped0/output errors0, but padded106240 silent frames. The ae7bf54 per-frame
bit-logging pass is more expensive and is not a controlled performance pair.
Alice/outfit visibility improved; black/material defects remain. No M3–M6 pass
or audio quality acceptance follows from these bounded runs.

All original AMR candidate files were restored/read-back and final LiveArea
inspected; owned drivers/captures stopped, FTP and TCP9999 free, explicit slot
returns recorded. Evidence and limitations: ../REPORT-CONSOLE-7940e0e.md and
../amr-data/console-bits-ae7bf54/{receipt.json,shutdown.json,raw-bit-comparison.json}.

## M0 on the console (2026-11-13)

Build: `cmake -S . -B build/vita -G Ninja -DAMR_VITA=ON -DCMAKE_BUILD_TYPE=Release &&
cmake --build build/vita` (commit `d388666`), VPK 171,525 B. Data: the 7 script packages,
uncompressed by `tools/amr_unpack.py`, copied by FTP to `ux0:data/amr/packages/` (100 MB with the
two level packages, 40 s). VPK installed by hand from VitaShell, launched with vitacompanion
(`launch AMRV00001`), log read back by FTP. Log kept outside the repository at
`amr-data/m0-console-20261113.log`.

Measured on the console:

| Item | Value |
|---|---|
| Packages loaded / failed | 7 / 0 |
| Load time AliceGame.upk (77,112,250 B) | 25.23 s (3.06 MB/s) |
| Load time Engine.upk (10,818,961 B) | 3.82 s |
| Link time, all 7 packages | 2,980 ms (host: 62 ms) |
| Objects | 85,361 |
| Fields parsed / failed | 56,018 / 0 |
| Bytecode bodies transcoded exactly | 10,866 / 10,866 |
| Unresolved imports | 0 (38 native-only objects synthesized) |
| Kernel free memory outside the heap, before and after | user 106,954,752 B, CDRAM 117,440,512 B, phycont 27,262,976 B |

Reading: the console produces exactly the host's linker results. The 256 MiB newlib heap was
granted and 102 MiB of user memory remained outside it, so the extended-memory attribute
(`ATTRIBUTE2=12`) took effect: 256 + 102 is about the documented 365 MiB budget.

Limits found:
- The free-memory probe sits outside the newlib heap, so it cannot show how much of the heap the
  packages and objects use. Next probe: heap statistics (`mallinfo`) before and after each step.
- Loading is slow: 29 s for the script packages, mostly AliceGame.upk read whole. The full file
  holds sounds, meshes and animations next to the script. Next step: an offline script image
  (only classes, functions and defaults), and streaming reads for the rest.
- The 48x link-time gap (2.98 s against 62 ms) is the first CPU data point for this design. It is
  one-off work, not per frame.

## M1 on the host

`amr_inspect ../amr-data/packages Core Engine GameFramework IpDrv GFxUI Kynapse AliceGame
Chapter1_L1_P Chapter1_L1_Doctor_Ins`: 86,903 exports, 3,056 imports, 0 unresolved, 41 native-only
objects synthesized, 56,018 fields parsed and 0 failed, 10,866 / 10,866 bytecode bodies whose
memory-layout size equals the stored ScriptBytecodeSize. Unit tests (synthetic packages, no game
data): `build/host/amr_unit_tests`.

## M1 and M2 on the host (2026-11-13, commit `1fa22b4`)

- Objects: 30,160 instantiated from 295,555 tagged properties, 0 parse failures
  (`amr_instances`); config and localized values from `Coalesced_INT.bin` applied to class
  defaults (`amr_config`: 110 files, 4,360 keys, 0 import failures).
- Script: `amr_run` calls 4,609 candidate functions of the game with 3 input sets each:
  8,954 calls succeed, deterministic across runs; the rest fail on natives not written yet
  (audio, animation, player, Scaleform, Kismet), ranked in `docs/SCRIPT_SMOKE.md`.
- World: `amr_world` adopts the 90 actors of `Chapter1_L1_P` and `Chapter1_L1_Doctor_Ins`, routes
  BeginPlay (3 more actors are spawned by script), then runs 900 ticks at 30 Hz with 0 script
  errors, 112 script steps and 0.024 ms per tick on the M5 (not a Vita figure).
- Unit tests: 70 cases (synthetic packages, plus 5 that use the real packages when present).

Not done for M2: no GameInfo, PlayerController or Pawn yet (`WorldInfo.Game` is None), config
is applied to class defaults only (level objects were created before it), Kismet sequences do
not run, no collision or physics. Those gaps were closed later (M2/M3 console section below).

## M2/M3 on the console (2026-11-14, commit `9ae861e`)

Build: clean `git archive HEAD` export in `../amr-data/console-build/src-9ae861e` (VitaSDK GCC
15.2, Release), eboot 850,803 B, VPK 846,186 B. Data installed through one FTP session:
111,188,725 B in 73.8 s (14 streamed sublevels, `Coalesced_INT.bin`, `packages.txt`, v1 scene,
196 `.vtex`, Alice assets, `shaders/*.gxp`); the 9 startup packages were already there from M0.
`ux0:app/AMRV00001/eboot.bin` was backed up first (175,140 B, SHA-256
`a0c1147c3314635fda3da1e2687e1f32417729bb0df044d7e929969fb1fce963`). No VPK reinstall.

Five runs, each launched through vitacompanion and exited by the `autoexit` marker, all exit 0
with 0 script errors: headless default 900 ticks, headless `input forward:30-150`, headless
`route chapter1_first_event`, `mode scene` (300 autoexit frames), and `mode game` with autopilot
route. Logs: `../amr-data/console-runs/20261114-{a-headless-default,b-headless-input,c-headless-route,d-scene,e-game}.log`.

Console against host `amr_world` and Vita3K on the same commit (a/b values):

| item | host | Vita3K | console |
| --- | ---: | ---: | ---: |
| packages loaded / failed | 9 / 0 | 9 / 0 | 9 / 0 |
| objects / exports / imports | 86,983 / 86,903 / 3,056 | same | same |
| unresolved / synthesized | 0 / 41 | 0 / 41 | 0 / 41 |
| fields / bytecode exact | 56,018 / 10,866 | same | same |
| instances / tagged values | 30,160 / 295,555 | same | same |
| config files / keys / applied | 110 / 4,360 / 540 | same | same |
| level actors / startup steps | 90 / 44,492 | same | same |
| streaming levels / loaded / actors | 34 / 14 / 405 | same | same |
| steps per tick | 3,808 | 3,808 | 3,808 |
| VM / native calls | - | 659,669 / 446,672 | 659,669 / 446,672 |
| pawn final location | (36470.95, 1512.07, 116782.99) | same | same |

The route run also matches exactly: pawn (35798.38, 1584.69, 116783.00), 3,427,807 tick steps,
Kismet 1 touch / 22 events / 43 ops. Only the console's package body reads differ, by
1,850,946 B.

Console timings (ms), run a against Vita3K: load 3,062.3 vs 103.6, link 5,240.0 vs 601.3,
config load/apply 252.4/327.0 vs 7.4/61.0, instantiate 19,159.7 vs 1,439.0, collision 35,416.8
vs 3,841.0, startup 123.4 vs 45.4, ticks 28,661.4 vs 3,487.4. One-time startup to first tick is
about 64 s. Tick min/median/p99/max: a 25.23/29.70/46.97/1,150.12, b 25.14/26.52/34.16/1,153.56,
c 24.95/26.17/33.63/1,149.51; Vita3K a 3.05/3.72/5.02/83.56. The 1.15 s max is the first frame.
Heap peak is 106,880,664 B of the 256 MiB heap (110,981,400 B in game mode).

Scene mode runs 300 frames in 5.37 s (55.9 fps, frame median 17.87 ms) but loads only 1 of 57
textures. Game mode runs 900 ticks at 27.4 fps: tick 25.75/26.83/34.12, skin 8.76/8.99/9.41,
submit 0.48/0.50/0.59, GPU wait 0.00/0.01/0.01, frame 35.42/36.54/44.23; Vita3K is 60.0 fps.
Alice's AnimTree pose is used for 900/900 frames and the pawn path is exact.

Reading:

- M2 passes on hardware: the console runs the same script, world, streaming and Kismet with
  byte-identical results and no script error; only execution speed differs.
- M3 does not pass yet. `sceGxmTextureInitLinear` returns `0x805B0009`
  (`SCE_GXM_ERROR_UNSUPPORTED`) for the 56 DXT1/DXT5 base levels (and all 3 Alice textures); only
  the G8 texture loads. The screenshots are grey with one diagonal line, with no hallway or
  Alice. Linear layout is accepted by Vita3K but not by the hardware for compressed formats.
  Proposed fix: swizzled compressed textures (all base mips are power-of-two), keeping the
  linear path for G8; `src/vita/render.cpp:809,1070,1182`.
- The 30 fps budget is not met: game frame median 36.54 ms, with tick+skin = 35.82 ms already
  above 33.33 ms, before any level draw (draws were 0 because of the texture defect). At least
  3.2 ms must come out of tick+skin, plus room for real GPU work.

## Measurements that size the remaining work

Latest integrated hardware check (2026-11-14, commit 19e9590): a clean archive
builds all host targets and the Vita VPK; 241 unit, 3 scene and 1 context cases
pass. One 900-frame game-mode run exits normally with zero script-error groups.
All 60 level textures and 3 Alice textures initialize; inspected USB capture shows
textured geometry with substantial black regions/pale lines, without a clearly
identifiable Alice. M3 is not passed. Frame median 22.88 ms / p99 30.31 ms, tick
median 15.18 ms, skin 6.79 ms; 43.7 fps is derived from the frame median. This is NOT a
controlled before/after comparison: Pubs is missing (13 loaded / 1 failed), outfit
meshes and audio data are absent. Audio runtime mixes zero frames, so output
quality/queue pacing remain untested. CPU 444 MHz. Prior AMR files restored with
read-back; slot explicitly returned. Full evidence and limitations:
`../REPORT-INTEGRATED-CONSOLE.md`,
`../amr-data/integrated-console-20261114T124921/`.

- `docs/NATIVE_INVENTORY.md`: 2,781 natives declared, 1,224 referenced by bytecode, 200 by index.
- `docs/NATIVE_CLOSURES.md`: the recompiled code reachable from those natives through direct
  calls is 18.2 MB (7.8% of the game's code). 50,658 indirect calls are not followed, so each
  figure is a lower bound.
