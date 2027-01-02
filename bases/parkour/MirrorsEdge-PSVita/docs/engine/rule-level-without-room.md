---
title: A level that finds no room in the display does not end the game
kind: rule
scope: engine
status: host-proven
commits: [01cdfa48, d20ca0f6, 9af34129, 134e0e47]
files: [src/vita/level_resident.h, src/vita/level_resident.cpp, src/core/level_stream_gate.h, src/core/streaming.h, src/core/streaming.cpp, src/core/me_sp01.cpp, src/vita/scene_app.cpp, tools/me_host_display.h, tools/me_auto_player.cpp, tests/unit/test_level_resident_faults.cpp, tests/unit/test_level_resident.cpp, tests/unit/test_streaming.cpp, tests/tool/test_level_sets.py]
games: [Mirror's Edge]
---
## Problem
The pools of a [level pack](rule-story-level-pack.md) are cut for the sets of levels that were foreseen. Any other set
ended the game with "full display pool".

## Cause
The rows of the pack hold what a run was seen to hold. A death or a detour in the middle of a change can bring together
levels of three zones. Their places meet, or their bytes are more than the pool.

## Change
In this order, until the level has a place:

1. Its own place, once the levels that are only read ahead have left it.
2. Any free hole.
3. The place of a level that the game holds and does not show. Its picture is read again when it shows.
4. If some level on the screen is about to leave: the world stands still behind the loading picture until it has left.
   All that must hide goes first. The normal order clears the first one before it hides the second, and that clear waits
   for the very level that has no room.
5. If none leaves, and all fit side by side: loading picture, empty pools, and all levels read again.
6. If they do not fit even so: the level comes with its ground and without its picture. The log names it and the missing
   bytes, once: `stream_too_big level=... missing vertices=341696`. Its picture follows with the first room.

A level that the game loads and does not show never waits for its picture.
An error remains for a read that fails, and for a level that is too big for empty pools.

## Why it is safe
With the pack as cooked no step of the rule runs on the routes, so nothing changes there. Step 5 is tried on paper first
and runs only when it makes the scene complete, so the same set of levels cannot start it again and again.

## Proof
- `level_resident_full_bank_waits_for_a_departure`, `..._in_pieces_is_packed_again` and
  `level_resident_demand_uses_a_free_slot_until_release` failed before.
  `..._in_pieces_is_read_again_behind_the_loading_picture`, `level_resident_a_claim_that_fails_half_way_leaves_the_others_their_memory`
  (failed with the first version of this rule), `streaming_a_level_without_room_lets_all_that_leave_hide_first`.
- Jacknife with smaller pools (`ME_BANK_CUT="0:4"`: 4 MiB less for the vertices). All of them reach the end of the chapter.

| pool, MiB less | loads all again | too big | frames of 30,000 that lack a level |
|---|---|---|---|
| none | 0 | 0 | 0 |
| vertices 1, 2 or 3 | 1 | 0 | 0 |
| vertices 4 | 0 | 1 | 4,452 |
| vertices 6 | 1 | 1 | 4,452 |

- How often the rule runs with the pack as cooked:

| | runs | runs that use it |
|---|---|---|
| route, seeds 2 to 7 (5 loses its first fight) | 6 | 0 |
| start at each checkpoint | 37 | 0 |
| death 1, 5, 12 or 30 ticks into a change of levels | 28 | 0 (4 before their sets were added to the rows) |
| put back to every earlier place that loads levels, or on to the next four | 66 | 8 |

In 12 of the 28 deaths the route itself stops later, at Chute2 or after the boss is loaded. Three of them were played
without the pack too and stop at the same frame.

The last eight are jumps that a player cannot make: from the containers into the waterfall, and from the roof back up the
drops. There the game goes on and up to 847 frames lack a level.

## Limits and reuse
- Step 6 shows a hole. Only a reserve of the right size prevents it: count `stream_too_big` and `stream_reloaded` in the
  logs of the console.
- Step 5 reads as much as a zone. Its time on the console is not measured.
- `ME_ROUTE_KILL`, `ME_ROUTE_PUT` and `ME_BANK_CUT` of `me_auto_player` make these runs for any chapter. `ME_ROUTE_FLY` starts one in the air.
