# Flight heap growth, 22 December 2026

Deleted police pawns retain their animation trees. From E4 to E6, VM object
storage grows by 10,246,052 bytes even as linker storage shrinks by 5,532,240.
Encoded audio plus pending reservations grows separately by 7,735,000.
The clearest sign of unnecessary retention is the ownership of the animation
nodes by destroyed pawns. A smaller export count does not measure those nodes.

## Evidence

Two Mac arm64 host runs on the 42a62324 game code with the route at 9a29b9c2,
counters at 42059950 and the enclosing actor split at fa8fc3a7. Both ran
Start through Avenue without a death, one 30 Hz session per run, with the
60 Hz fall step. At frame 15324 both timed out on a preliminary balcony
target. The counts at matching swaps agree. E1 is an alternate start.
Counters sample immediately after the swap commits, before the next pad tick.

| Zone | Frame | Linker objects | Linker bytes | VM objects | VM bytes | VM bytes under deleted actors | Mixer bytes |
|---|---:|---:|---:|---:|---:|---:|---:|
| E0 | 0 | 134228 | 99664713 | 582 | 642595 | 0 | 16776760 |
| E2 | 2296 | 156430 | 113410769 | 857 | 847131 | 25536 | 21685820 |
| E3 | 6464 | 162167 | 114152154 | 1086 | 1583975 | 25536 | 29949140 |
| E4 | 8178 | 162950 | 115612923 | 3245 | 8864727 | 1452894 | 32230640 |
| E5 | 9653 | 157414 | 111495720 | 5368 | 14380403 | 12886814 | 35651720 |
| E6 | 11059 | 154056 | 110080683 | 7118 | 19110779 | 17361360 | 39965640 |
| E7 | 13592 | 171315 | 121988644 | 8386 | 23969971 | 22139497 | 44589740 |

"Under deleted actors" counts descendants with a bDeleteMe actor in their
outer chain, excluding the dead actor itself. The linker total includes its
tables and packages. VM storage covers object headers, property buffers and
owned arrays and strings. These are component estimates, with no allocator
overhead or graphics buffers. Some caches overlap other measurements.

| Class or cache, bytes | E4 | E5 | E6 |
|---|---:|---:|---:|
| TdAnimNodeDirBone | 5626016 | 9139008 | 12150144 |
| TdAnimNodeAimOffset | 668984 | 1081844 | 1435724 |
| TdAnimNodeWeaponPoseOffset | 406352 | 602688 | 770976 |
| TdAnimNodeSequence | 290816 | 425984 | 570368 |
| TdMove_Disabled | 175200 | 318720 | 413760 |
| Decoded clips | 3251772 | 4727764 | 4919764 |
| Packed clips | 14340222 | 13453668 | 13371499 |
| Mesh cache | 5803111 | 5546646 | 5707899 |
| Name pool | 3758288 | 3769368 | 3784312 |

## Ownership and lifetime

- The persistent Escape_p level owns 11, 18 and 24 TdBotPawn_Assault
  instances at E4, E5 and E6. Of these 2, 18 and 24 have bDeleteMe set.
  The pawn owns a TdSkeletalMeshComponent which instances an AnimTree and its
  children (src/core/animtree.cpp, lines 1492 to 1496). At E6 the 24 deleted
  officers own 72 DirBone nodes totaling 12,044,544 bytes, 120 AimOffset nodes
  taking 1,415,520 and 24 WeaponPoseOffset nodes taking 673,152. The player's
  eight DirBone nodes stay at 105,600 bytes. The move objects belong to the
  bot directly. At E7 the 29 deleted assault officers and two deleted patrol
  officers together retain 15,557,536 bytes in DirBone alone.
- TdEmitter also grows, from 66 to 152 to 213, including 23, 119 and 175
  deleted. The persistent level owns them. Their particle, sprite and arrow
  components grow too, at a much smaller cost.
- World::destroy removes the actor from play and marks it deleted
  (src/core/world.cpp, lines 1189 to 1199). Vm::unload_candidates follows the
  outer chain or an unloaded actor archetype (src/core/vm.cpp, lines
  2641 to 2653). A deleted actor with a persistent owner and a surviving
  archetype can remain in created_ together with its entire instance tree.
- On PC a destroyed actor and private components with no remaining live
  references would normally be eligible for garbage collection. A persistent
  level as Outer alone cannot establish that the parent still references the
  child. The retail recorder did not walk GC roots. The exact collection
  time, other strong references, pools and bytes freed on PC are unverified.
- AudioMixer::encoded_bytes includes reservations in warm plans. The asset
  catalog stays at 7881 entries. The mixer keeps already loaded assets and
  budgets new warm reads (src/core/audio_runtime.cpp, lines 1070 to 1074 and
  3040 to 3075). The console's 16.8 to 19.2 MB and the host totals above have
  different budgets. The clip cache belongs to the animation runtime. The
  interned name count rises from 39903 to 40424, only 26024 extra bytes.
  Neither asset residency nor interned names prove a leak. Their PC lifetimes
  depend on streaming, playback and cache policy.

The console observation of 175.9, 186.7 and 194.9 MB on E4 to E6 comes from
finding 6 of engine-review-opus-2026-12-22.md. Host pointer widths, cook
options, audio and graphics allocations preclude equating the totals. No
runtime lifetime or eviction policy was changed.

## Reproduction

Use the host setup in docs/FLIGHT_PLAYER.md, with a matching Flight cook.
Set ME_ROUTE_HEAP=1 when invoking me_auto_player. The sibling .heap.tsv
contains every class grouped by package or enclosing actor, with counts,
bytes, live actors and deleted actors. Compare the vm rows by zone and
owner. The total linker row already covers the linker class rows.

## Host allocation limit for Flight

Run these separately, using the same stage and full route each time.
Keep `ME_ROUTE_HEAP` and `ME_ROUTE_DRAWS` unset. Their object maps and
host-side skin buffers add storage outside the calibrated workload.

~~~sh
player=build/host/me_auto_player
route=tools/routes/flight.route
ME_ROUTE_LIMIT=measure "$player" "$ME_SP01_DATA" "$ME_FLIGHT_STAGE" "$route" measured.tsv
ME_ROUTE_LIMIT=console "$player" "$ME_SP01_DATA" "$ME_FLIGHT_STAGE" "$route" guarded.tsv
ME_ROUTE_LIMIT=268394496 "$player" "$ME_SP01_DATA" "$ME_FLIGHT_STAGE" "$route" arena.tsv
ME_PLAYER_EXE="$player" ME_SP01_DATA="$ME_SP01_DATA" ME_FLIGHT_STAGE="$ME_FLIGHT_STAGE" python3 tests/tool/test_flight_limit.py
~~~

`measure` records without a limit. A decimal value sets a budget in
estimated Vita bytes. `console` uses a conservative 250,635,410 bytes.
The sibling `TABLE.limit.tsv` records host bytes, estimated Vita bytes,
zone peaks, the limit and any rejected request. `swap` samples follow the
streaming tick and precede the scene commit. `enter` starts the new zone.
`reject` reports the last accepted live bytes and the projected peak
including the rejected block. In that row the destination is inferred
from the last observed checkpoint. `over` covers an excess at a sample.
Both fail the process. A failed allocation can leave the ordinary table
at the previous running frame. The checker rejects that incomplete table.

Only me_auto_player links the allocation hooks. Tracking starts with the
first gameplay sample after boot, using the console character pack and
pose capture. Each tick reads allocator bytes in use on Darwin or glibc.
In between, C++ new and delete update the count with allocator block sizes,
so a transient load and release inside one tick can trigger a failure.
The hook rechecks against the allocator before denying the allocation,
frees it and throws std::bad_alloc. A consumed allocation failure remains
latched. C allocations freed between samples can escape accounting.
Other threads can race a sample. RSS, CDRAM and external kernel blocks
are separate. The scale below is calibrated on Apple Silicon only.

### Calibration against the owner's 22 December run

The source is `pc-oracle/w3/play-1222b/new2.log` on eff0e748. The host uses
the same gameplay code, the automatic route and a private Mac cook.
The two players move at different speeds. Pair swaps by destination and
play samples by the nearest approach or checkpoint. Two samples while the
owner remained at the lift share the same approach on host. These residuals
measure the fit to one recording. They do not bound future builds.

The least-squares ratio through zero on the four swaps without a geometry
preload is 0.843912. Use 0.844 times host bytes. The renderer is absent
on host. Add the rounded median play residual of 25.5 MB for E0 through
E3 with LOD indices on the newlib heap, and 9.3 MB thereafter with those
indices in kernel blocks. E7 and E8 extrapolate that last regime. Swap
samples omit the renderer. The first swap includes preloaded E2 geometry,
approximated by the 45,849,528-byte before/after delta of the next successful
preload. No observed transition peak is available from the Vita.

Since then the LOD indices take the contiguous pool first, so E0 and E3 need
about 16 MB less than this limit counts. The limit stays as it is until a
console log shows it: it is too strict there, never too kind.

| Sample | Vita frame | Host frame | Observed bytes | Estimated bytes |
|---|---:|---:|---:|---:|
| E0 play | 1795 | 1665 | 176669544 | 177262840 |
| E0 play | 3594 | 2245 | 178092456 | 178165542 |
| E0 to E2 | 3713 | 2296 | 225914992 | 221203329 |
| E2 to E3 | 1346 | 6464 | 179773800 | 181720681 |
| E3 play | 1428 | 8130 | 219497872 | 218842426 |
| E3 to E4 | 1482 | 8178 | 198821672 | 201857981 |
| E4 play | 1309 | 9380 | 219322608 | 220553564 |
| E4 to E5 | 1582 | 9653 | 211811616 | 208627414 |
| E5 to E6 | 1482 | 11059 | 216919616 | 215596396 |
| E6 play | 1791 | 12000 | 228499064 | 228238839 |
| E6 play | 3440 | 13100 | 234761656 | 235103125 |
| E6 play | 5236 | 13200 | 235048384 | 235104246 |
| E6 Avenue | 6376 | 13591 | 234651968 | 234261191 |

Mean and maximum absolute errors are 0.450 and 1.231 MB for play and
2.840 and 4.712 MB at swaps, respectively. MB here means 1,000,000 bytes.

### Budget and baseline

The Vita reserves 272 MiB. Its arena stayed at 268,394,496 bytes for
five measured swaps and reached 270,290,944 at the final play sample.
The five largest available blocks were 16,793,287, 22,858,817,
17,759,086, 17,740,977 and 17,773,534 bytes. The console regression
budget reserves one median largest block from the steady arena for
fragmentation. This is a conservative test policy. The device log gives
neither its failed request nor the exact hole distribution at the crash.

With that guard the run had zero deaths through Avenue f13591 at
(8518.0,48511.9,3943.8). At f13592 a 16,471,112-byte request took
the estimate from 236,977,939 to 250,889,004. The guard refused it and
the process exited 1. A separate 171,000,000-byte limit failed at f3
in E0 on a 56,160-byte request. The threshold is independent of route
position. With the full 268,394,496-byte arena the same run reached Plaza.
Only the six E7 actions still failed on that baseline. The table shows
that control run. A memory pass in isolation does not prove a hardware
pass. Recheck on the device, especially if the margin is within the fit error.

| Transition or end | Host frame | Host live | Host peak | Estimated live | Estimated peak |
|---|---:|---:|---:|---:|---:|
| E0 to E2 | 2296 | 207720688 | 207953968 | 221165788 | 221165788 |
| E2 to E3 | 6464 | 215303296 | 232467488 | 181715981 | 221702559 |
| E3 to E4 | 8178 | 239139664 | 239139664 | 201833876 | 227333876 |
| E4 to E5 | 9653 | 247190496 | 252236160 | 208628778 | 222187319 |
| E5 to E6 | 11059 | 255455584 | 259650112 | 215604512 | 228444694 |
| E6 to E7 | 13592 | 276518896 | 290278992 | 233381948 | 254295469 |
| E7 to E8 | 15858 | 288891040 | 303282656 | 243824037 | 265270561 |
| E8 Plaza | 16707 | 301348112 | 301355136 | 263637806 | 263643734 |
