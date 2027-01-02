---
title: The start of the match reaches every level that is in
kind: rule
scope: engine
status: host-proven
commits: [ecb676715]
files: [src/core/kismet.cpp, src/core/kismet.h, src/core/natives_engine.cpp, tests/unit/test_me_kismet_handlers.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
A graph can wait for `SeqEvent_LevelStartup` or `SeqEvent_LevelBeginning`. Neither was ever sent. In the chase of chapter 7,
eight emitters of steam that should be off at the start stayed on; a light of the office of chapter 1 kept its first value.

## Cause
`WorldInfo.NotifyMatchStarted` read its three arguments and did nothing.

## Change
- `Kismet::match_started` does what 0x00c108f0 does: every graph of every level that is in. In each graph (0x00e37ae0) the
  nested ones come first, then its own events, with the world as originator and no instigator.
- `GameInfo.StartMatch` calls it through the native, for `startup` and `beginning`. Nothing asks for the third, `loaded`.
- The start comes with the first tick, after the levels of a checkpoint have come in, as on the PC. Only the prologue plays its
  introduction before that, and none of its levels has one of these events.
- A restart after a death does not open the map there either: no second start.

## Why it is safe
Only levels with one of these two events can change. Searched in all packages of the ten chapters (READ): five events, in
`Boat_Chase_Spt`, `Escape_Off_Spt`, `Mall_HW_Spt`, `Mall_p` (no output) and `Convoy_Chase`.

### Cost
One walk over the graphs at the start of a match, nothing in a frame.

## Proof
MEASURED on the host:
- `me_flight_match_starts_with_the_levels_of_the_checkpoint`: the start asks as many graphs as the PC game has, counted there with
  its calls of 0x00e378f0, one for each graph: 43 at the start of chapter 1, 126 in the office, 75 on the plaza, 84 on the roofs.
  The one startup event of the chapter has run once. The PC calls 0x00e37ae0 itself 85, 251, 149 and 167 times, see the limits.
- `me_kismet_start_of_the_match_turns_the_steam_of_the_chase_off`: 0 of the 8 emitters of `Boat_Chase_Spt` are switched before the
  start, 8 after it.
- With a native that does nothing again the first test is red, 5 checks: 0 graphs asked at each of the four points, and the startup
  event of the office has not run. The parameter of the light of the office is then never written; with the rule it is 0.
  The second test calls `match_started` itself, so it does not see that fault.
Not seen on the console.

## Limits and reuse
Expected in every UE3 game that has these two events.
The PC also hangs the graph of a level that comes in under the main graph (0x00b84e8b), so its start asks every graph but the main one
twice: 2N - 1 calls for N graphs. Ours asks each once. In Mirror's Edge that is the same, all five events have a `MaxTriggerCount` of
1. In another game an event without that limit (0) would run twice on the PC and once here.
