---
title: Do less in the tick in which a level leaves
kind: perf
scope: engine
status: host-proven
commits: [1cdfc550, c0e56b98]
files: [src/core/linker.cpp, src/core/linker.h, src/core/object_set.h, src/core/kismet.cpp, src/core/kismet.h, src/core/me_nav_octree.cpp, src/core/dead_actors.cpp, src/core/streaming.cpp, src/core/me_sp01.cpp, src/core/me_sp01.h, src/core/audio_runtime.cpp, src/core/audio_runtime.h, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
On the Vita the tick that clears `Escape_Off_Spt` (13,737 objects) spends 124 ms in the streaming. The clear itself is
82 ms of it. Another 57 ms go in the tick before, and the music that starts after an unload reads every object again.

## Cause
- The path index took out each object by its path, although nobody can ask for one that left.
- `MusicBankIndex` was built again from all the slots after each unload.
- Two short tables, the arrival of the sequences and the nodes of the navigation tree, were asked about each object that
  left.
- The walk of the metadata and the collection of destroyed actors built the layouts of their classes each time.
- The release of the sounds waited for the mixer thread, also when no sound left, and made the name of every wave of
  every cue first.

## Change
- An entry of the path index goes with the memory of its object, in `Linker::reclaim`. A lookup skips an object that
  left, and a new object with the same path takes the place. An object with several paths still leaves at once.
- The linker lists the slots that it frees. The music index takes these out, and reads again only what fills them.
- `ObjectSet` answers most questions about objects that stay from a table of four bits per slot.
- The two tables are read once against the set.
- The layouts of the classes are kept with the holder list, which forgets them when classes arrive.
- The sounds of a level leave in a later tick, when the mixer thread has nothing to do, after 30 ticks at the latest.
  The choice of the waves needs no pause of the mixer. During a loading screen they still leave at once.

## Why it is safe
The order stays that of the original. The references, the slots, the removal from the object tables and the collection
of destroyed actors are complete in the same tick. What comes later is memory that nothing can ask about: a path entry
that no lookup gives and a wave that no voice plays.

## Proof
- `streaming_departure_leaves_its_paths_to_the_reclaim` and `kismet_music_bank_slot_order_and_live_names` fail with
  `ME_UNLOAD_SLOW=1`. `kismet_music_bank_randomized_slot_reuse` and `object_set_answers_like_a_tree` compare with a plain
  search and with `std::set`.
- The whole Flight route, seeds 1 to 3, with and without the switch: the same state hash on 18,074, 18,011 and 17,962
  ticks.
- The route with `ME_GC=check`, seed 1: no missed reference, and the same 18,074 ticks.

## Gain
Least time of seeds 1 to 3, all unloads of the route together.

| Part | Host | Vita |
| --- | --- | --- |
| Walk that allows the departure | 1.3 -> 0.8 ms | not measured |
| Check of the fields | 1.0 -> 0.6 ms | not measured |
| Kismet | 8.3 -> 2.5 ms | not measured |
| World | 15.6 -> 9.3 ms | not measured |
| VM | 12.0 -> 10.7 ms | not measured |
| Linker | 13.9 -> 7.3 ms | not measured |
| Destroyed actors and sounds | 21.5 -> 10.5 ms | not measured |
| All | 78.9 -> 45.7 ms | not measured |

## Limits and reuse
`unload_slow.flag` on the Vita, `ME_UNLOAD_SLOW` on the host, bring back the old path. The line `stream actions` now says
where the rest of the time goes: `check_us` the walk that allows the departure, `clean_us` the end of the policemen of the
level, `act_us` the hide or the clear, `left_us` the destroyed actors. The part of `Vm::unload_objects` did not change.
With `ME_GC=check` the path entries leave at once, as before.
