---
title: Go on from the last key of a track, and leave the queue of the running actions as it is
kind: perf
scope: engine
status: host-proven
commits: [fc367d47, 1f3297dd]
files: [src/core/kismet.cpp, src/core/kismet.h, src/core/matinee.cpp, src/core/matinee.h, src/vita/me_main.cpp, tests/unit/test_matinee.cpp]
games: [Mirror's Edge, Alice]
---
## Problem
A fan, a lamp or a train on a loop is a Kismet action that runs for the whole level. About 35 of them run at
RPA_Lower. Kismet costs 0.17 million host instructions a tick there, 0.28 in the tunnels, and on the console it grew
from 1.00 to 1.35 ms between r13 and g11 (MEASURED).

## Cause
1. A search among the keys of a track started from the first key at each update, so a loop paid more towards its end.
2. The turn between two keys made both quaternions and the angle again, for the same two keys, at each update.
3. An update of a Matinee looked up the class of its action twelve times, once for each field.
4. `tick_chains` asked for each running action if it waits in the queue. `run_chain` had put it there at the end of
   the tick before. Each question searched the whole queue, and each step looked up the lists of its sequence four
   or five times.
5. The outputs of each running action were read at each step, although nearly none had been written.

## Change
1. `MatineeKeyPlace` keeps the key where the last search stopped and the latest time that it passed.
2. `MatineeTurn` keeps what the two ends of a turn give. Both ends are compared at each use, all bits of them.
3. `rules` and `store` look the class up once.
4. `all_wait` goes once through the list and the queue together. If each action waits already, nothing is queued.
   A step looks up the list of its sequence once. What waits for the next tick is written in one go when the kept
   actions are the list.
5. Each running action remembers the two write counters of
   [the output scan](perf-kismet-output-scan.md). Its outputs are read again only after one of them moved.

`matinee_keys_slow.flag` (host ME_MATINEE_KEYS_SLOW) gives 1 to 3 back, `kismet_queue_slow.flag` (host
ME_KISMET_QUEUE_SLOW) 4 and 5. boot.log prints both.

## Why it is safe
- A search passes each key that is not after the time. While the time is not before the latest one passed, the same
  keys are passed again, in order or not. A time that goes back, a loop, or another array starts from the first key.
  The first and the last key are read at each search.
- An action remembers the counters only after its own outputs were taken. A checkpoint makes the running actions
  anew, without them. So the mistake of [the rejected counters](rejected-kismet-scan-counters-v1.md), a sleeping
  sequence that counts as seen, cannot come back this way.
- The list of a sequence and its queue are dropped at the same places, and `run_chain` held the queue already.

## Proof
Same actors, script steps and poses with and without the two switches: Office, RPA_Lower, Avenue and tunnels, three
seeds each, 16,239 ticks.

The order of the actions, from `me_kismet_order_of_real_maps` over 94 maps and ten sets of 120 random graphs of
`me_kismet_graphs_for_the_pc_bench`: 104 files, 35 MB, the same with and without the switches.

ME_CHECK_MATINEE_KEYS=1 searches from the first key again and makes each turn again. Flight: 783,447 searches and
49,700 turns, 0 differences. The maps: 6.1 million searches, 32,350 turns, 0 differences. ME_CHECK_KISMET_QUEUE=1 looks
again at what is passed over. Flight: 405,342 actions in the queue, none absent, 927,782 outputs, none with an
impulse. The maps: 3.0 million actions and 7.4 million outputs, the same.

Wrong programs, each red: a search that does not go back, one that does not see another array, one that keeps the time
of the last key passed instead of the latest, a turn that does not see its other end (all four in the unit cases); a
queue that always counts as complete (187 actions absent at RPA_Lower), outputs that are never read again (27 of 104
order files), a queue left in the other order (13 files), a queue left without a look at the list (7 of the check).
The last one changes no file and no tick, only the check sees it.

Unit cases: `matinee_keys_go_on_from_the_last_search`, `matinee_kept_turn_gives_the_same_bits`.

## Gain
MEASURED on the host, million instructions a tick, mean of three seeds:

| Scene | Host, Kismet | Host, whole world | Vita |
| --- | --- | --- | --- |
| RPA_Lower | 0.174 to 0.136 | 1.239 to 1.202, -2.9 % | not measured |
| Tunnels | 0.280 to 0.250 | 2.318 to 2.294, -1.0 % | not measured |
| Avenue, without the ticks that load a level | 0.235 to 0.202 | 2.773 to 2.741, -1.2 % | not measured |
| Office fight | 0.117 to 0.106 | 3.005 to 3.010, lost in the noise | not measured |

At RPA_Lower the queue gives about 26,000 of the 37,000, the keys, turns and names the rest.

## Limits and reuse
Code that writes the times of the keys of a track in place, while its Matinee plays, must drop `MatineeKeyPlace`. We found none,
and the check saw none. Code that sets `bHasImpulse` of an output must count it in `output_epoch_`, as before.
