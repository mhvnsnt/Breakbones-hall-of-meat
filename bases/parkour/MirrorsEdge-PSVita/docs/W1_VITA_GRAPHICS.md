# W1 on Vita with PS3 data

This build starts the player on the approach to the blade in `Chapter1_W1_P`.
The verified section runs from the first encounter with the Cat through
three enemies and the scripted gate at the end of the fight. Progression
from the title screen, later chapters, checkpoint recovery and free
exploration outside this section have separate requirements.

See the [physical console measurements](W1_VITA_HARDWARE.md) for timings,
the controller recording and outstanding audio issues.

## Build and stage

Start with the [BLES01265 host cook](COOKED_PS3.md#assemble-the-first-combat-for-host-verification).
Use absolute paths and one checkout for the host tools, data and Vita code.
The PS3 data must be provided locally. Keep all generated data and logs
outside the source tree. The first stage supplies a trace of audio requests
for the [shared effects](W1_SHARED_AUDIO.md). Run the second stage into a new
directory so the pack ID, prefetch list, body and retention caches agree.

```sh
"$BUILD/amr_audio" --packages "$WORK/ps3" \
    --shared-cues "$WORK/ps3-w1/sync.log" --convert --ffmpeg ffmpeg \
    --out "$WORK/shared-w1"
python3 -B tools/console/stage_w1_ps3.py --build "$BUILD" --kit "$KIT" \
    --packages "$WORK/ps3" --cooked "$PS3" --audio "$WORK/audio-w1-fra" \
    --shared-audio "$WORK/shared-w1" --out "$WORK/w1-live"
python3 -B tools/console/check_w1_pad.py --build "$BUILD" \
    --amr "$WORK/w1-live/amr" --out "$WORK/pad"

cmake -S . -B "$WORK/vita-ps3" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DAMR_VITA=ON -DAMR_VITA_PS3_DATA=ON
cmake --build "$WORK/vita-ps3" --parallel 2
cmp "$BUILD/generated/collision_revision.h" "$WORK/vita-ps3/generated/collision_revision.h"
```

The same supplement works with the INT bank. Choose one language per
installation. In both languages the staged tree has 4,028 files before
adding a run configuration. `manifest.json` contains every relative path,
length and SHA-256. The two load modes agree on 542 audio events, including
83 starts from AliceGame. A pickup request at tick 779 has no first node in
the cooked cue and is still empty. The small startup list covers 24 IMA
files (9,211,280 bytes). Reading it starts after the startup tables load,
overlapping the linking phase. Unavailable entries fall back to normal reads.

### Optional route past the gate

Pass `--through-gate` to both staging and controller checks, using two
new output directories. This adds the gameplay and scenery packages
`Chapter1_W1_VoT_06` and `Chapter1_W1_VoT_06_S`. The similarly named
`VoT_06b` is already part of the approach.

The extended cook resolves all 250 materials, loads 115 preview textures
and checks six terrains and eleven light shafts. It needs three additional
texture references from AliceGame. Memory pickups now select the glow mask
for their sprite, keeping the specular lookup in the material audit.
The output contains 4,077 files. Do a complete replacement on a test
installation. Mixing the two sets of assets invalidates the package ID.

The original automatic test ends before the new levels load. The longer
controller recording steers through the gate for another 330 samples.
Staging compares the 13 original collision files byte for byte, adds the
two new files, and checks every pawn, UI and streaming row in both loading
modes against the raw run. Both packages load at tick 6,375 and become
visible at 6,376. The 6,570-row pawn digest is `8e02b389c3f908e1`.
This verifies entry to the next area. The route ends against a rock and
provides no coverage of the following platforming section.

For the extended scene, append these settings to a copy of the live
profile. Use a Vita executable that supports `lod_index_cdram`. Keep
`lod 1` and `lod_index16 1` from the supplied configuration.

```text
lod_index_cdram 1
touch_broadphase 1
```

The longer scene needs 53,375,016 bytes of vertices and 15,148,500
bytes of indices. The normal scene left 13 MiB of main memory free
after actor setup on the console versus 22 MiB free in Vita3K. With
the additional levels, Vita3K had just 9 MiB free. Moving the streamed
index buffer into CDRAM raised that to 23 MiB and left 11 MiB of CDRAM
free. Check for `render: LOD index buffer in CDRAM` in the log. This is
an explicit memory tradeoff. The default profile keeps its index buffer
in uncached main memory.

The touch broad phase was also enabled for the extended test. The host
checked 24,312 ordered queries on the longer route. Six alternating pairs
on the 6,240-sample route retained the same pawn, UI, camera and level
records, with a median 16% reduction in collision time across pairs on
the host. The hardware measurements above used the default setting.
The extended profile still needs a physical console run.

### Separate installation

| Build | LiveArea ID | Data and saves |
| --- | --- | --- |
| Standard | `AMRV00001` | `ux0:data/amr` |
| `AMR_VITA_PS3_DATA=ON` | `AMRP30001` | `ux0:data/amr-ps3` |

The PS3 VPK contains the executable and shaders. Install the matching
`amr_vita.vpk` and copy the **contents** of `$WORK/w1-live/amr` to a fresh
`ux0:data/amr-ps3`. Copy [w1_ps3_live.cfg](../tools/console/w1_ps3_live.cfg)
as `ux0:data/amr-ps3/run.cfg`. Preserve any previous directory and saves
before replacing a build. Keep the two data trees separate. A receipt can
only be generated locally after verifying the installation, as described in
[ALC3 receipts](alc3-source-receipt.md). Leave it absent for a normal full
check. Do not copy a receipt from another device.

The controller profile uses a fixed 1/30 simulation step. It has no scripted
input or frame limit. Gameplay unlocks after 30 settled ticks. Walk forward
to start the conversation. The left stick moves, the right stick controls
the view, Cross confirms or jumps, Square attacks or interacts, Circle
dodges and L locks on. Hold Start and Select together for one second to
leave the live session. The startup and streaming pauses can last several
seconds, especially on the first run.

## What the regression covers

`check_w1_pad.py` feeds the UI and player through `--pad-ui`. It uses no
world, camera, damage or inventory writes. Sample numbers include UI input.
The longer recording contains only integer stick/button values and hold
lengths at 30 Hz. It is an offline controller test on the host.

| Route | Samples | Observations on BLES01265 FRA and INT |
| --- | ---: | --- |
| Wait | 2,220 | One meeting despite the unload and reload. The camera stays at least 205 units away horizontally at 44 stationary samples. |
| Encounter | 3,180 | Blade attachment at 1,552. First visible enemy at 1,962. |
| Clear | 6,240 | Three full health sequences with seven hits each. Scripted deaths at 3,298, 5,445 and 5,912. Gate sequence at 5,975 and destroy output at 6,219. Final pawn digest `40a9025557301128`. |

The independent 3,950-tick benchmark uses its original scripted movement,
camera path and timing. It retains the pawn digest `1325c0ef1c661beb`
and 29 streaming events. Timing results for this benchmark describe this
specific route. The input scripts and their frame numbers are different.

### Optional controller replay on Vita

The same fixed input can exercise the controller camera, UI and combat
inside the Vita executable. On a private test copy, place
`$WORK/pad/clear.pad` beside `run.cfg` as `pad-replay.txt`. Start from the
live profile, replace `ticks 0` with `ticks 6240`, set `pawn_bit_hash 1`
and add `pad_replay 1`. Set `kismet_trace 1` for the event log when checking
the encounter. Restore the normal profile to resume manual play.

The opt-in test disables the save directory. It requires a positive sample
count matching the file, fixed step, a recording up to 1 MiB, and no
simultaneous autopilot or pad recording. It feeds the recorded stick and
button state into the usual UI and player callbacks, leaving the physical
Start and Select exit chord available. The file format has no Start column.
It cannot reproduce Start-menu input or a session with variable frame times.

## Rendering and timing choices

- The camera checks the visible geometry inside hollow passages. On W1 the
  controller camera also ignores nonblocking touch cylinders. Only a
  consumed one-shot touch directly linked to both a movie and cinematic
  mode survives a sublevel reload. That memory belongs to the current world.
- The [meeting](W1_MEETING.md) uses the director camera, movement, visibility
  and skeletal tracks from the game. The scripted replay shows 739 Alice
  poses and 642 Cat poses. Voice starts are at ticks 118, 462 and 538.
  Timing comes from the paired FaceFX sound keys. Facial morphs and lip
  animation remain incomplete.
- The W1 scene uses the local world post-process volume and a separate
  lookup shader. The light probe cook normalizes cells by the full sample
  count and limits the grid to the playable area. W1 probe spacing is
  about 213 units. The occupancy byte remains compatible with AMRP1.
- [Scenery](W1_SCENERY.md) covers the higher resolution terrain, masks and
  approximated water transmission. [Hair](WONDERLAND_HAIR.md) documents
  the opaque guide mesh. `contact_shadow 1` adds depth-tested, fading
  ground decals on visible characters. This approximation does not cast
  silhouettes or light the environment dynamically.
- The scene is a cooked subset. Some effects, hair movement, combat
  animations and transitions still differ from the original. A visible
  enemy can hold a pose while moving. The encounter checks binding,
  movement, damage and completion independently of animation fidelity.
