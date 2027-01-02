---
title: Keep display resources across sublevel changes
kind: platform
scope: engine
status: host-proven
commits: [4cfd54b0, 09688499, 2293c895, eb8bc3e3, 9acf1e12]
files: [src/vita/level_pack.h, src/vita/level_resident.h, src/vita/level_resident.cpp, src/vita/me_level_display.h, src/vita/me_sp01_vita.h, src/vita/me_main.cpp, tools/me_host_display.h, tests/unit/test_me_sp01_vita.cpp, src/vita/render.cpp, src/vita/scene_app.cpp, tools/me_stream_pack.cpp, tests/unit/test_level_resident.cpp, tests/unit/test_level_resident_faults.cpp]
games: [Mirror's Edge]
---
## Problem
Crossing a checkpoint can tear down the renderer and all persistent uploads. Even two adjacent
scenes can exhaust video memory. A long session can leave too small a hole for a fresh LOD array.

## Cause
Several restore sets refer to the same sublevel. Their individual VSC and VSL files have separate
copies of that level, and the scene loader rebuilds the same HUD, rigs and texture descriptors.

## Change
After the [sublevel cook](format-sublevel-scenes.md), pack the reachable overlaps. VLP1 holds a
directory, metadata, GPU-ready vertices, LOD groups, clusters, index words and exact-group flags,
then GPU-ready textures. Its offsets are little endian and relative to the file or the named pool.
Assign a preferred range per chunk or image. Only mutually exclusive lifetimes may share a range. A
reference count keeps each shared texture resident. The game supplies the names, visibility and
predicted overlap. Flight predicts E2 from E0, E6 from E1 or E4 and otherwise the next set through E8.
Volume 2214 can fire while the E4 connector still lives. E5 needs no new geometry after E4.

One reader transfers at most 128 KiB per read to the final ranges. Only metadata and CPU selection
state need separate allocations. The renderer builds descriptors and offsets for visible levels,
keeps the existing HUD and cast, and maintains separate LOD history per chunk. The chapter mixer
keeps its voices. No zone geometry prefetch, large scene-array fallback or texture staging runs
alongside the level pools. A cold restore still reads the zone binding table for validation.

Any chapter can have a pack ([how](rule-story-level-pack.md)). A set of levels that the pack did not foresee
[does not end the game](rule-level-without-room.md).

## Why it is safe
A prediction cannot show a level. The owner samples committed loaded and visible flags after the
render thread joins, cancels superseded reads and waits for required ones. It publishes only
complete tickets after both payloads are ready. The last GPU use retires before a visible range is
released or reused. A failed required read or mapping stops submission. A Continue drains
the previous renderer and reader before opening its replacement. No third zone is prefetched.

The [zone fallback](platform-fragmented-heap.md) can occupy all 26 MiB of contiguous RAM
with E3 vertices and indices. The streaming path skips both the startup geometry read and
the speculative zone reads. Opening the fixed pools refuses any outstanding scene blocks
after the prefetch join. The published memory line must report zero zone blocks. The two
paths have mutually exclusive peaks. Combining the observed 26 MiB with the modeled
25 MiB below would require 51 MiB and cannot work.

A failed prediction used to end the game. Drop its claims and log the failure once until the
prediction changes or the level is required. Retry on demand. A conflicting prediction or
hidden level can also own a requested slot. After the fence, retry a failed claim after releasing
only conflicting hidden owners. Shared texture IDs keep their references. A visibility change
that needs no geometry read leaves the worker running.

### Joint game and display publication

For sliced arrivals the story and renderer share one chapter gate. The host samples it at the
same boundary as the console, after the previous submission joins. A ticket can appear or
disappear with no visibility change. The display reads it ahead of predictions and marks the
payload ready after the reader joins. Boot and speculative reads use local tickets. A completed
guess can donate its bytes to a game request, never its publication. A real read failure names
the package and stops the trial.

The game publishes after both halves are ready. Keep the display allocation through actor
integration and any later hide. Draw only when the game sets visibility. On release or Continue,
cancel stale reads and retire submitted geometry before freeing the spans. The session retains
the gate through story teardown. The zone renderer uses synchronous loading even if the trial
file is present.

## Proof
The synthetic alias test keeps two users of one planned slot visible, refuses a third when full and
recovers all space on release. Flight tests compare vertices, LOD payloads and shared images to their
file bytes after missing 2210, 2214 and both. A separate replay of 79 intermediate sets of the review
failed on seven routes with fixed placement. The fallback passed all 79 with and without read-ahead.

The generated packs in test_level_resident_faults exercise truncated reads, aliases and
visibility-only changes. All three regressions failed on bd482e6d. The fixed path must keep
drawing the current level, avoid repeated I/O, retry the required level and reject an incomplete
required read. A hidden owner must yield its slot and remain eligible for a later prediction.

The [release recipe](../DEPLOYMENT.md) runs the full source check before issuing a
receipt and again before installation. It also checks a cached cook and an override.
Use a fresh sublevel cook of the same Flight stage. Set ME_FLIGHT_STAGE to the chapter
directory. Include the route that misses both 2210 and 2214 in the first overlap row.
Without it the welded layout ran out of contiguous space for Plaza art on one route.

```sh
./me_stream_pack SP01b chunks levels.vlp \
  8+Escape_Off-R1_Slc+Escape_Off-R1_Slc_Lgts+Escape_Off+Escape_Off_Art+Escape_Off_Lgts+Escape_Off_Spt+Escape_Intro-Off_Spt \
  4+6 0+2 2+3 3+4 4+5 5+6 6+7+Escape_Off-R1_Spt 7+8+Escape_Off-R1_Spt 1+6 --cap 83886080
./me_stream_pack --check levels.vlp --stage SP01b "$ME_FLIGHT_STAGE" --cap 83886080
export ME_LEVEL_PACK="$PWD/levels.vlp" ME_LEVEL_CHUNKS="$PWD/chunks"
./amr_unit_tests --no-skip level_pools
./amr_unit_tests --no-skip level_resident
./amr_unit_tests --no-skip flight_display
```

To exercise joint publication use ME_SP01_DATA and the matching nine-zone stage above.
Run the same cases without AMR_STREAM_UNITS and ME_JOIN_ROUTES for the synchronous control.

```sh
export ME_GC=check AMR_STREAM_UNITS=8192 ME_JOIN_ROUTES=1
./amr_unit_tests --no-skip me_flight_story_streams_each_zone_from_the_one_before
./amr_unit_tests --no-skip me_sp01_vita_flight_pope_exit_and_direct_restore
```

The extended route starts in the intro and omits combinations of touches 2210, 2284 and 2214.
It compares the visible list with the streaming table, checks bindings, and exercises Continue
with the two Office triggers missed. The Office case follows the cutscene, death, respawn, exit
and return. The synthetic sliced tests cover a prediction taking a required slot, failure,
same-name cancellation, hidden residency and GPU retirement without game files.

An overlap row accepts a zone number or the exact package name in the chapter. Missing
trigger 2284 can leave Escape_Off-R1_Spt visible as far as the avenue. The earlier 6+7
and 7+8 placement failed at Escape_St1. Including the connector in both rows keeps every
requested draw without a visibility override. The missed-trigger test visits E4, E6, E7 and
E8 with the connector present. For VLP1 at an 80 MiB cap the modeled peaks are 83,886,080
bytes in video memory, 26,214,400 contiguous and 51,994,624 user, up 380,928 user bytes.

A scripted death reloads script objects, even for a visible level. In
me_flight_display_keeps_visible_levels_through_respawn the player fires the lift trigger,
dies and returns with a new pawn and a reset trigger. For 200 frames the host compares
the visible levels with the published chunks, checks binding resolution and submitted
geometry, and requires continuously visible levels to keep their tickets.

With ME_SP01_DATA and ME_FLIGHT_STAGE set, the Flight checkpoint and story tests also drive
publication from live game state. The pack comparison shuffles restore and level order, comparing
draws, transformed vertex bytes, bindings, material constants and referenced GPU texture bytes
against the source chunks. The route test checks largest free ranges after three passes, then
cancels a read during a backward Continue. Run me_pad_bench with and without ME_LEVEL_PACK and
compare frame numbers and gameplay hashes. Only Flight activates this path.

The early live trace touched volume 2214 while the connector from E4 was still visible.
Without the 4+6 overlap, Escape_R1-R2_Slc failed its claim. The overlap lets the same trace
reach Plaza. Changing one vertex byte of the persistent level in a disposable copy failed
the comparison at all 14 checkpoints. On the Mac the host ASan and UBSan run passed all
six pool, visibility and residency cases. With E1 staged, all 14 checkpoints survived 1,800
ticks each. Their initial camera selections, remapped draws and index slices matched the
loose chunk VSLs for all 5,264 submitted draws. These are command inputs before GXM.

Use matching VSC inputs for all sets. The reference stage omits E1. Combining its Linux
scenes with a separately cooked Mac E1 failed the identical-chunk check for Escape_Off-R1_Bac.
The comparison above uses the original Linux E1 alongside the matching staged scenes.
No difference is ignored.

The packer replays the runtime allocator before publishing a file. The default Flight estimate
starts at the g28 Flight `before_pools` sample with 82 MiB of video, 26 MiB of contiguous
and 50 MiB of user memory. This already accounts for the HUD and cast. For default haze and bloom
the packer charges the light block and moves scene depth from user RAM to video memory. Supply measured
`before_pools` counts in bytes (already net of those allocations) to
override it. A plus sign separates holes, in allocation order. Replay a pack without cooking it
with the same options. For example, with the estimated counts, run

```sh
./me_stream_pack --check levels.vlp --free 82837504 27262976 54517760 --cap 83886080
```

The check reserves the reader and two pipeline stacks separately. It rejects a nonzero
--zone-blocks count. The VLP1 field test rejected both zero contiguous RAM at the observed
user budget and a 32,000,000 plus 26,500,000 byte user split. With 80 MiB of free user RAM,
zero contiguous memory succeeded by placing all overflow in user RAM. The newlib reservation
is already outside the reported free counts. This check covers kernel banks only. Dynamic
game and selection tables and reader metadata still need heap telemetry on the device.

Script-only visibility changes update tickets without fencing or rebuilding the draw list.
A binding pass now looks up each texture name once, keeping the first slot on duplicate names.
Use `tools/me_stream_overlaps.py` on chapter packages to find exchanges outside the planned
pairs. The tool approximates trigger reachability and lists live streaming volumes separately.

## Gain
Host estimates for Flight use 39,644,976 vertex bytes, 7,014,272 index bytes, 9,498,976 diffuse
bytes and 70,385,664 lightmap bytes. The E6 and E7 VSL inputs total 33,930,581 bytes. The packed
LOD pool occupies 33,984,542 bytes outside the newlib heap. Its first 21 MiB use cached contiguous memory when
available. The rest uses cached user memory. These figures exclude CPU bookkeeping and the reader
stack. At the 80 MiB cap the host allocator modeled 22 blocks, 83,886,080 bytes of
CDRAM, 26,214,400 bytes of contiguous RAM and 51,613,696 bytes of user RAM. Moving
the last 3,276,800 lightmap bytes to user RAM leaves 21 MiB in contiguous RAM and
54,890,496 bytes in user RAM. No frame time or bandwidth gain has been measured on Vita.

## Limits and reuse
Install levels.vlp in the sp01b directory. No pack or a zones.flag at the data root selects the
old path. A malformed pack or a mismatched stage at boot also selects the zone renderer.
Look for 'stream open failed' and 'using zones' in the log. This choice happens before allocation.
A required read failure during play still stops submission. Keep the existing game packages,
banks and staged scenes for validation and comparison.
The default reserves 2 MiB from the CDRAM free count after post, HUD and rig uploads.
One MiB covers the objectives page and one remains free. The host checks that the page
fits a single free span. See [the chapter budgets](format-sublevel-scenes.md). Place whole
lightmap pages in video memory, then contiguous memory, then user memory. With levels_phy.flag
or levels_user.flag at the data root, cap the same video budget at 80 MiB. The user flag routes
overflow lightmaps straight to user memory. It takes precedence if both flags exist.

The historical VLP2 and VLP3 figures below used a 1 MiB reserve, before default haze.
For the first Flight VLP2 trial, read `stream_memory phase=before_pools`. The original stop
limits were 40,414,603 bytes of `user_free` and 58,984,896 bytes of `cdram_free`. The complete
cook with chapter lighting needs more video memory. **Stop below 40,414,603 user bytes or
60,030,976 video bytes**, then replay the actual three bank counts with `me_stream_pack --check`
as above. Check heap telemetry separately. With 27,262,976 contiguous bytes, the minimum video
count is 60,030,976 for 58,298,368 user bytes and 76,808,192 for 40,414,603 user bytes. The
first fit in each case fails with one fewer video byte. With zero contiguous bytes and
58,298,368 user bytes the 80 MiB cap fails even with 85,983,232 video bytes available.

The complete candidate checks all 158 occurrences of 58 levels, including 33 shared levels
(23 with geometry), with the same chunk identity check. It compares 40,729 draws. The 58
lower LOD differences are from locking neighbouring seams. The pack checks all 170,028 ranges
against the locked chunks. Host placement at the estimated bank sizes reserves 81,264,640
video, 19,922,944 contiguous and 39,755,776 user bytes plus the three thread stacks.

Missing 2210 or 2214 can leave levels whose preferred ranges overlap. After retiring the previous
frame, try the preferred range and evict conflicting predictions first. If two visible levels still
need the same range, discard remaining guesses and take the first aligned hole in a single physical
block. Keep the actual claims on the chunk and shared images until release. Log `stream_relocated`.
The connector after a missed 2284 has its own range. A fragmented or genuinely full pool still
fails the demand. Do not treat the pair list as proof of all routes.

### VLP3 placement

The host packer used 85,983,232 free video bytes, 27,262,976 contiguous and 58,298,368
user with a video cap of 80 MiB. The user column excludes 655,360 bytes for stacks.
The survey pairs use their two restore sets and the union, with shared textures by digest.
These estimates exclude transient heap allocations and fragmentation.

| Set | Video | Contiguous | User vertices |
|---|---:|---:|---:|
| Flight with missed triggers | 83,361,792 | 15,728,640 | 37,298,176 |
| Heat E4 and E5 | 81,002,496 | 23,068,672 | 54,804,480 |
| Jacknife E7 and E8 | 81,264,640 | 14,680,064 | 52,625,408 |

After fixed index and diffuse uploads, each light page goes to video if it fits. Otherwise
try contiguous memory when enabled, then user memory. A failed allocation stops admission.
The full Heat video set needs 89,391,104 bytes after rounding. Without the flag cap the
renderer then retained 1 MiB spare, so it needed at least 90,439,680 free video bytes to keep
everything there. With 85,983,232 free, uncapped Heat takes 84,148,224 video and 19,922,944
contiguous. Check the real banks before changing any cap.

For the Flight VLP3 joint trial, use levels_phy.flag and put 8192 in sp01b/E0/stream-units.txt.
The display reader and both pipeline stacks add 655,360 bytes to the user column. With
27,262,976 contiguous bytes, the host admission check needs at least 55,836,672 video bytes at
58,298,368 user bytes, 59,244,544 at 57,688,064 or 76,021,760 at 37,953,536. With no contiguous
bank and 58,298,368 user bytes, it needs 80,216,064 video bytes. These are first fits with one
free span per bank. Use the actual before_pools counts and reject an over-budget pack. Check
the newlib heap separately for private game arrivals. The package worker starts before the sample.

### Joint trial telemetry

The QA bundle contains the pack and the 8192-unit setting. Use zones.flag for the old
renderer and synchronous loading, stream_sync.flag for synchronous arrivals with the pack,
or gc_full.flag for the full collector. Each marker belongs at the data root. The optional
automatic player reads flight.route there. Remove that route to drive manually.

stream_zone starts on the first frame with a changed load request and ends on the display
callback of the first frame of the new zone. It counts gaps strictly over 50 and 100 ms.
A late checkpoint or entry into a visibility volume opens stream_late for each missing
level. stream_wait measures until game visibility or cancellation, which can precede
presentation. These events do not detect an unmarked physical boundary. stream_usage reports
claimed pool bytes and heap use. At exit stream_tick lists busy ticks with the world frame,
whole simulation time and streaming time. Match them to stream slice rows for the records
processed per phase. A phase nested in a larger timer must not be added again.

The positive integer in stream-units.txt caps records per private tick. The console
also checks the clock every 32 records, every eight during instancing, and between
publication steps. The time target is the remainder of 33.333 ms after the preceding
tick's non-streaming work and a 3 ms reserve, clamped to 1 to 18 ms. No minimum
record count overrides the deadline. The transfer, field link, collision bind and
actor startup are indivisible and can still exceed either limit. Host
replays use a fixed allowance for repeatability. The QA file flight.watch identifies the lift
ride, the two Kismet switch impulses, door opening and Office exit. stream_door reports time
at the landing until the open action, including authored delays. stream_exit_ready ends on
the first visible destination level. No marker sends a gameplay event.

The trial records stream_zone request and flip timestamps on the process clock. The
stream_demand margin is the first visibility request from a volume or checkpoint minus
the first visible tick of that residency. Negative means the request preceded visibility.
It can include a safe run through a connector. Use the door, route position and lift
markers to distinguish an actual interruption from an early request. The first lift uses
the landing impulse and the start of door movement. The second uses arrival at the
upper floor and the door reaching its open position. Route logs include nearby bots
during the approach. The driver allows 60 seconds of simulation to cross a lift door.

Compare the same route from Start through Plaza, then Continue backwards during a read. Record
stream_memory before pools and after each publication, stream_pool rounded bytes, stream_chunk
placement, stream_publish wait_ms and stream_restore_wait_ms. Each stream_shown reports the
longest interval between successful display callbacks since the previous publication through the
first shown frame of this one. Check the frame IDs and reject runs with presentation errors or drops.

The valve class default names an inherited component even before the first
interaction streams in. Retain its mesh and animation sets before releasing
TdGame. The campaign test decodes the clip after the source package closes.

The worker also stages animation tails, skeletal meshes, brush models and the
start of the native actor array. It compresses one candidate at a time in its
private name context. Only the live template and sequence selection can retain
a candidate. Publication discards the rest. The session caches template export
indices by package and normalized paths by string, and checks current values
on each selection. Collision samples warm only the matching version of a file
in a cook with the portable sample index enabled.

The next levels are read and built [before their turn](platform-level-preparation.md).

Once private component references resolve, the reader gets the offsets and
sizes of local mover and breakable meshes. The second batch shares the
32 MiB allowance. It checks the source version and reads no live objects.
The normal material and collision parsers still run after admission, using
the original package for any missing range. A cancelled read owns its bytes
until the worker finishes.

The body reader uses its remaining 32 MiB allowance for the first staged ALC3
and its volume image when present. It validates the bytes without a live linker.
At admission the game recomputes the identity and binds group indices only on
an exact key match. Missing images, budget misses and different field roots
use the usual checked load. The worker reports its separate collision time.

A geometry bind can succeed even when a stale source index forces a full
package hash. The chapter cooker prints the revision after an @ on the
first line of alc3.sources. Every row still checks against the runtime
revision. Older headerless indices keep the same checks. For those files
the diagnostic labels the adjacent Core.amb revision when available.
The release pack check opens every installed zone index with the runtime
reader and checks coverage of the level files. Missing or stale indices,
strict overrides and missing geometry reject a timed stage. The game keeps
its normal fallback and records slow reads in the boot log.

Each sliced publication and clear emits one `stream owner` line. Exclusive
microseconds exclude intervening ticks and worker time. Reads and bytes cover
package and collision payload reads on the game thread. The longest block is
one owner call, including its nested reads. A private block uses the name of
its first phase. The hide, safety checks and clear share one departure total.

A sliced script departure checks its references again after the hide tick. The clear
shares that second metadata walk with the collector until the first world mutation.
A class default can acquire a reference between ticks without changing the linker
revision. The loader keeps the open package's file version through name relocation
so a file-backed departure needs no whole-package read.

A callback interval below 100 ms is a target. Game thread arrival and departure work can still block.

### Binding the collision of an arriving level

A timed visit can yield while scanning exports, following the collision source
graph, assembling the stable key, binding groups or finding movable instances.
The visit resumes on the next tick. Its normal interval starts at the first
call, so a short bind fills the gap before the next permitted startup.
A longer bind that exhausts its final batch leaves startup eligible on
the following tick. Only startup itself consumes the next visit.
Only the owner reads live references. The admitted ticket excludes another
transfer or clear. The main and volume images stay private until both are
complete. A synchronous flush drains the same cursors. A stale key or bad
group still takes the checked file path.

The host tests force expiry while building a key and binding an ALC3, then
compare the key bytes and triangles with uninterrupted results. The campaign
test holds the binding hook for four ticks and checks that no actor, loaded
flag or visible flag escapes before the last call.

### Transferring private paths

Publication inserts each object in allocation order. An unambiguous entry
with unchanged export names and local outers can reuse the private spelling
and its hash. An imported outer, alias or synthesized object takes the full
path walk. The live index owns its text before the private linker leaves.
The transfer remains atomic because callbacks can resolve names immediately.
