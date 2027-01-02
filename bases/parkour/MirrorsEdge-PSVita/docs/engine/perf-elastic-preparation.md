---
title: Prepare the next levels only in the room that a frame has left
kind: perf
scope: engine
status: proposed
commits: [2e448f31, 151c413f, 253f06fc, 24c8a0fa, 1ebb7fca, 64b81471, 08420c88, afaf65bf, 5d3a86e1]
files: [src/core/streaming.h, src/core/streaming.cpp, src/vita/present_timing.h, src/vita/scene_app.cpp, src/vita/scene_app.h, src/vita/me_main.cpp, src/vita/level_resident.h, src/vita/level_resident.cpp, tools/me_console_stream.h, tools/me_host_display.h, tools/me_auto_player.cpp, tools/console_stream_model.py, tools/routes/flight.console-stream.txt, tests/unit/test_me_campaign.cpp, tests/unit/test_frame_probe.cpp, tests/tool/test_console_stream_model.py]
games: [Mirror's Edge]
---
## Problem
In the trial of the whole Flight route the streaming took 4.9 ms of the mean late frame. The
[preparation of levels](platform-level-preparation.md) that nobody had asked for yet was 2.7 ms of it.

## Cause
The slice time came from the tick before and was never under 1 ms. A tick that was already late still prepared.
Between two clock checks up to eight objects were built.

## Change
The streaming is the last work of the world tick, so it can see how much of the frame is gone. The game gives it the
moment at which the frame is full: the start of the tick, plus the refreshes that a frame may last, minus 1.5 ms, minus
what the game thread still did after the streaming in the frames before.

| Levels | Time per tick |
|---|---|
| Of a hint | the room of this tick, nothing under 1 ms |
| Of a hint, 1,200 ticks after its trigger appeared | the room, or 1 ms for all of them together |
| Asked for by the game | the room, at least the time that the old rule gives, and 1 ms for every 60 ticks of waiting |
| The world stands still for them | 18 ms |

The clock is read before each object. The navigation of a level is one long step. It waits for a tick whose room is
larger than the time that the level before needed for as many objects.

The log says when each expected level is ready and when it appears, whether anybody had asked for a late one, and the room
of the first frames. `tools/trial_spread.py` refuses a trial in which that room never changes.

## Why it is safe
Only the time at which private work happens changes. The visits, the publications and their order come from the game.

## Proof
- `me_campaign_preparation_waits_for_a_tick_with_room` fails with `ME_STREAM_FIXED=1`: the old rule spends time in ticks
  without room.
- `frame_probe_room_ends_before_the_tail_of_the_frame`.
- Fixed arrivals: the same state on seeds 1 to 3 with the new and the old rule.
- With the delays of the console, seeds 1 to 3, and seed 1 with a card and a processor 1.3 and 1.5 times slower: the
  world never waits and no preparation is thrown away.

How long before the request the levels are ready, in ticks, seed 1:

| Levels | Old rule | New | 1.3 | 1.5 |
|---|---|---|---|---|
| The seven of `Escape_R1`, least | 5,038 | 5,038 | 4,728 | 4,522 |
| Those of the plaza, least | 1,949 | 666 | 120 | not ready, see below |

At 1.5 the last three of the plaza are not prepared when the game asks for them. They arrive in the normal way, and the
story still does not wait.

### On the Vita it did not work
Trial 9b, 23 December, window from the checkpoint `Office_AfterCS`. The game asks for the seven levels of `Escape_R1` at
tick 1,687.

| Arm | Launches | All seven prepared at | Shown at | After the request |
|---|---|---|---|---|
| This rule | 3 | not before the request | 2,400, 2,401, 2,400 | 24.6 s |
| This rule, `awake_slow` | 3 | not before the request | 2,402 in each | 24.8 s |
| This rule, `parse_slow` | 3 | not before the request | 2,402, 2,406, 2,402 | 24.7 to 24.9 s |
| Old rule | 3 | about 460 | 1,984 in each | 10.8 s |

In the ticks 0 to 470, where the old rule prepares these levels, 32 to 34 % of its frames are late, against 14 to 15 %
with this rule. That is not a gain: this rule did not do the work there, it moved it behind the request.

Two causes:
- The end of the frame came from the process time and was compared with `steady_clock`, which is the date in our SDK. The
  frame always seemed over. Only the floors were left, 1 ms per tick, also in ticks where the game thread waited 22 ms.
  The host model has one clock, so it could not show this.
- A window that starts at the checkpoint has 1,687 ticks before the request. The table above comes from Flight played from
  its start. In the fight few ticks have room, and the rule then waits 1,200 ticks before it takes any.

So the old rule is the default again. `stream_elastic.flag` on the Vita and `ME_STREAM_ELASTIC` for the host model turn this
one on. It comes back when both causes are repaired and each level is ready in time from every checkpoint.

### Repaired, on the host model
The clock is [one clock](platform-one-clock.md) now, and a requested level gets the time of the old rule at once. The model
runs on the figures of two launches of the Vita from the Office to the plaza (trial 9b). With the old rule it has the Office
levels ready at tick 443; the Vita had 459 to 462. No tick is held in any run.

| Start, last level shown | Speed 1, old -> new | 1.3 times slower | 1.5 times slower |
|---|---|---|---|
| `Office_AfterCS` | 1,951 -> 1,951 | 1,951 -> 1,972 | 2,003 -> 2,183 |
| `Chase` | 1,905 -> 1,905 | 1,916 -> 1,916 | 1,916 -> 1,916 |
| `Chase_SolarPanels` | 2,010 -> 2,011 | 2,145 -> 2,172 | 2,387 -> 2,384 |
| `Avenue` | 2,603 -> 2,603 | 2,636 -> 2,636 | 2,658 -> 2,695 |
| Ticks made late by the streaming alone, all four | 910 -> 128 | 2,909 -> 1,817 | 4,657 -> 2,909 |

Seeds 2 and 3 give the same counts at speed 1. The weak place is the Office on a slow console.

Tried and left out: a floor by the date of the first possible request (never better, up to 180 ticks later), the larger of the
old time and the room (as many late ticks as the old rule), half the old time as a floor (late from `Avenue`).

It becomes the default when the Vita shows every level no later than the old rule and fewer late frames, each beyond the
spread of identical launches.

### On the Vita, trial 12: fewer late frames, three levels later, so it stays off
24 December, `Office_AfterCS` to the plaza, 10,260 ticks, three launches of each rule, alternated.

| Per launch | Old rule | This rule | Change | Spread |
|---|---|---|---|---|
| Late frames | 1031, 1040, 1040 | 928, 931, 941 | -104 | 13 |
| 90th percentile of the interval, ms | 34.35, 34.38, 34.38 | 34.01, 33.99, 34.10 | -0.34 | 0.11 |
| Frames over 55 ms | 96, 95, 95 | 97, 95, 93 | not proven | 4 |
| Frames over 55 ms, ticks 1,680 to 2,000 | 16, 16, 16 | 18, 18, 18 | +2 | 0 |
| Mean FPS | 29.77, 29.76, 29.77 | 29.77 in each | none | 0.01 |

Every level up to tick 7,209 appears at the same tick, the seven of `Escape_R1` included. `Escape_Plaza_LW`, `_Bac` and
`_Lgts` appear about 10 ticks later after their request in all three launches, against a spread of 1. On the host `_Bac` is in
view as soon as it appears, so a player can see it. The rule is not met and the old one stays the default.

Cause: the visit that transfers `Escape_Plaza_LW` uses up its time before the bind has begun, and the bind waits for the
next visit, 11 ticks later. The old rule begins it in the same visit.

### Repaired: the bind begins in the visit of the transfer
When the transfer ends without time left, the bind now goes on in the next ticks, as it does when it has begun.
`me_campaign_bind_begins_in_the_visit_of_the_transfer`: transfer at tick 7, bind at 18 before and at 8 now.

The first version of that repair had a fault, found by `me_flight_paths_are_in_before_the_next_level`: the next level came one
visit sooner, before the paths of this one were in, and entered 7,985 of them in one tick of 85 ms. Its transfer now waits
for them, and goes in the tick in which they are in. In the case: 0 late, longest tick 5.1 ms, as without the repair.

### Repaired: a requested level stays in the room that nearly holds its time
That repair alone made 13 more ticks late at speed 1. The cause is not the bind, which is already cut in steps. A requested level
got the time of the old rule even when the room was only 1.6 ms shorter, and the earlier work met more of such ticks. Now
nine tenths of that time in the room is enough. `me_campaign_requested_level_stays_in_a_room_that_nearly_holds_its_time` is
red without it. Seven tenths was tried and left out: up to 75 ticks later on a slower console.

The console model with both repairs, last level shown, before -> after. The old rule is not changed: 27 of 27 levels are ready
and shown at the same ticks.

| Start | Speed 1 | 1.3 times slower | 1.5 times slower |
|---|---|---|---|
| `Office_AfterCS` | 1,951 -> 1,929 | 1,972 -> 1,964 | 2,183 -> 2,163 |
| `Chase` | 1,913 -> 1,913 | 1,924 -> 1,913 | 1,924 -> 1,913 |
| `Chase_SolarPanels` | 2,011 -> 1,995 | 2,172 -> 2,172 | 2,384 -> 2,392 |
| `Avenue` | 2,603 -> 2,581 | 2,636 -> 2,592 | 2,695 -> 2,698 |
| Ticks made late by the streaming alone, all four | 128 -> 73 | 1,817 -> 1,710 | 2,909 -> 2,845 |

At speed 1 and 1.3 no level is later than before. At 1.5 three are, by 3 to 8 ticks. The rule stays off.
Three pairs of launches on the Vita decide.

### What the console model misses: the two readers share the card and the cores
The model gives each level one fixed time on the reader thread. For `Escape_St1` begun with the scene it expected the level
ready at tick 146; the Vita had it at 326 and 327 (trial 13). The game thread's own part was not slower: 62 ticks. The read was: 264
ticks against 57 in the model, for the same 47 ticks of processor time. The display was reading its levels during 86 % of it.
In the logs of trials 12 and 13, reads with more than 0.2 s of processor time:

| Display reader at work during the read | Reads | Elapsed / processor time, median | Range |
|---|---:|---:|---:|
| Less than 5 % | 339 | 1.8 | 1.3 to 5.7 |
| 30 to 60 % | 18 | 2.9 | 2.7 to 4.9 |
| More than 60 % | 91 | 4.3 | 2.4 to 7.1 |

So the model was good for a read while the display is idle, and two to four times too fast after a checkpoint or a zone change.

### Repaired: a second speed for each level, used while the display reads
A read now has a time alone and a share: the part of its work that it does in a frame in which the display reads too. The display
of the host holds each of its reads for the time that the console needed. `tools/console_stream_model.py` finds both. They were
fitted on five launches of trial 12 and checked on the logs of trial 13, which it had not seen. Reads of more than 10 ticks:

| Trial 13, not used for the fit | Reads | One time: error in ticks, median, p90 | Two: median, p90 | Longest against the model |
|---|---:|---:|---:|---:|
| The display reads for 30 % of it or more | 23 | 110, 151 | 2.8, 10 | 1.05 |

The share is 0.06 to 0.33, and 0.15 for a level without a shared read of its own. Played on the host, the second lift of trial 13:

| Tick, `ahead_trial` on | Vita, two launches | One time | Two |
|---|---|---:|---:|
| `Escape_St1` ready | 326, 327 | 146 | 333 |
| The 21 dates of the window after its start: mean error | | 89 | 63 |

The rest of the error is another: in the last third the Vita is 40 to 100 ticks behind the model, asked dates included.
That is not explained.
`me_campaign_model_read_waits_for_the_display_reader`: eight shared ticks at a quarter of the speed end the read six ticks later.

### The comparison of this rule, played again on the repaired model
Four starts, 19 levels at each speed. "Before" is this rule without the two repairs above. A tick is made late when the streaming
passes its room by more than 0.5 ms.

| Speed | Ticks made late: old rule, before, now | Levels now, against the old rule | Levels before, against the old rule |
|---|---|---|---|
| 1 | 569, 39, 46 | 18 earlier by up to 22 ticks, 1 same, 0 later | 19 same |
| 1.3 times slower | 1,844, 706, 676 | 15 earlier by up to 44, 4 later by 7 to 9 | 15 same, 4 later by 7 |
| 1.5 times slower | 3,337, 2,337, 2,264 | 12 earlier by up to 44, 7 later by 19 to 60 | 12 same, 7 later by 20 to 70 |

The picture is the same as on the first model: nothing later at the speed of the Vita, and far fewer late ticks. The levels that are
later on a slower console are later without the repairs too.

## Gain
| Part | Host | Vita |
| --- | --- | --- |
| Late frames, Office to plaza | does not apply | 1,037 -> 933, trial 12; not in use, see above |

## Limits and reuse
The binding of
the stories, the transfer of the names, the startup of the actors and the clear are single steps of up to 91 ms. They
start when their turn comes, room or not.

A change of the streaming is judged by every case of streaming, level, flight and campaign (407 on 24 December), never by a part
chosen by hand. The first version of the bind repair passed 96 chosen cases, and the one that shows its fault was not among them.
