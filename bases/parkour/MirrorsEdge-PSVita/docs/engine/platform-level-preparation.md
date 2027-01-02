---
title: Prepare the next levels in the free time of a frame and keep them across departures
kind: platform
scope: engine
status: host-proven
commits: [71ee733a, 586fb982, 21fe0a79, 658351ad, 04368c66, 4bb93867, a519732b, 34e2a9c3, c757c767]
files: [src/core/streaming.h, src/core/streaming.cpp, src/core/linker.cpp, src/core/linker.h, src/core/async_package_loader.cpp, src/core/async_package_loader.h, src/core/me_sp01.cpp, src/vita/me_sp01_vita.cpp, src/vita/scene_app.cpp, tools/console_stream_model.py, tools/me_console_stream.h, tools/flight_stream_route.py, tools/stream_ahead.py, tools/routes/jacknife.stream-ahead.txt, tools/routes/jacknife.console-stream.txt, tests/tool/test_stream_ahead.py, tools/routes/flight.stream-ahead.txt, tools/routes/flight.console-stream.txt, tests/tool/test_flight_departures.py, tests/unit/test_me_campaign.cpp, tests/unit/test_me_sp01_vita.cpp, tools/routes/factory.stream-ahead.txt, tools/routes/shard.stream-ahead.txt, tools/routes/mall.stream-ahead.txt]
games: [Mirror's Edge]
---
## Problem
On the console the story of Flight [waited for its levels](rule-block-while-loading.md) three times in the middle of the
map: 1.3 to 2.3 s at the vent and after the second lift, 14 s on the stairs to the plaza. The host never showed it.

## Cause
- A hint started `Escape_R1` and `Escape_Plaza` early, but another level left before they were finished and the work was
  thrown away: `Escape_R1` after 1,352 frames, `Escape_Plaza` after 1,924.
- The package reader could only use core 2. During play it got about a tenth of it: 14.3 s for `Escape_Plaza` ahead
  against 3.4 s on demand, for the same bytes.
- A hint had 128 records per tick and nothing after a tick above 40 ms, whatever the frame had left. The levels that the
  game had already asked for were read one after the other, each after the arrival of the one before.
- The host counts records and reads from a fast disk, so every level was in time there.

## Change
The optional `E0/stream-ahead.txt` lists one visible level and one target per line. For Flight, copy
`tools/routes/flight.stream-ahead.txt`, 21 lines. Remove the file to have no hints.

| Levels | Prepared from | Why then |
|---|---|---|
| The seven of `Escape_R1` | the end of the first lift | The office leaves 18 ms per tick, the fight before the vent 1 ms. |
| `Escape_R1-R2_Slc` | the last level of `Escape_R1` | |
| `Escape_Plaza` alone | the roofs, from `Edge_SL01_Mus`, which stays loaded | It takes 14 s to read. |
| `Escape_St1` alone (on trial) | the roofs before the second lift, from `Escape_R1-St1_Spt` | The lift waits for it. It is ready 2,300 ticks before. |
| The four behind the second lift | `Escape_St1` | |
| The other six of the plaza | `Escape_St1-Plaza_Slc` | The free time after the lift is enough to build them. |

A line ending in `paced refresh` allows one more private build with the bytes already read. It applies only
after the game requests the level and only when a timed slice has room. If the bindings have changed, check
the providers and defaults before spending that time. The ordinary admission checks still run at transfer.
Other hints keep the original schedule.

The conveyor hall and its exit are requested together. Begin both reads when the lights of the loading bay
connector appear. In the arena the script is already prepared when the request arrives. The arena then supplies
`A_VO_SP06_2`, changing an import of `Factory_Arena_Spt`. Use `refresh` on this script to rebuild it while the
arena starts. Waiting for the script's own turn delayed the last two levels beyond the corridor.
`me_campaign_arena_refreshes_the_prepared_script_before_its_turn` exercises this change with the retail packages.

At the Mall shutter both backgrounds were ready before the request. Binding the first one used up
the tick. Its startup waited for another visit, leaving too little time for the second background.
On a line ending in `paced resume`, an admitted level that finishes binding in an eligible visit
with no time left keeps that visit open for startup. The next level still waits the full interval.
This uses the existing reader and display checks. The option has no effect on a cold load, a
rejected prediction or a run without a time budget. In `me_campaign_prepared_visit_resumes_after_collision`
startup moved from tick 19 to tick 9 after a bind on tick 8.

A trigger must stay visible until the game asks for its target. `Escape_St1` as the trigger of the plaza did not: it
leaves 750 ticks before.

`Streaming::prepare_ahead` runs in each tick in which no level is between two of its visits. It gives the rest of the
slice time to the levels that the game asked for, in plan order, then to those of the hints. One level is read at a time
and none starts while 32 MiB wait. What the reader brought is taken before anything else, or a long build
leaves the card idle: that alone makes levels ready 58 to 190 ticks earlier. A second reader fetches the meshes of a prepared level, so that the body of the next one does not
hold it back. The slice time is what the frame before had left, 1 to 18 ms. [The room of the running frame](perf-elastic-preparation.md)
is off by default. The reader runs on any core, below the game.

The order of the visits, and the ticks between them, are those of the [PC](rule-stream-visits.md).

A preparation survives a departure. It binds only objects that outlive every level: an import or a template that can
leave stops it. When its turn comes the owner checks its package object, looks up its imports again if the linker
changed, and compares the templates that it copied. After a miss it builds the level again from the package in memory.

A level with code is prepared to the end as well. Its scripts name objects by slot, and a departure changes the free
slots. `Linker::plan_object_ids` gives each object the slot that it will get and writes it into the scripts. A planned
slot is free in the live linker, so no operand for a live object can have the same number.

Without a slice time the host counts records. `paced` in the hint file charges what was prepared against the
allowance after the request, so a level arrives in the tick of a cold read. A held world ignores that debt.

Names can be interned early. Objects, collision, actor lists and script registrations stay outside the world. A
checkpoint restore drops the preparations, and their triggers start them again.

The trigger of the first hints can stay to the end of the chapter: `Scraper_Out_Lgts` of Shard does. After a death it
prepared the seven levels of the first roofs again, and nothing took them. They held 20 MB to the end, and the levels
that the story needed next were ready later. So `Session::select_checkpoint` names the levels behind the player: those that a checkpoint before
the active one has in its zone and no later one has. `Streaming::set_passed` keeps their hints from starting. A level that no
checkpoint has can still come and is prepared as before. If the game asks for a level behind her, it is read on demand.

## Why it is safe
A hint creates no request, no ticket and no loaded level. The visits and their order come from the game alone. A failed
preparation costs time, never the route.

## Proof
`tools/console_stream_model.py` turns the logs of a console run into the cost of each record, the frames of each read
and the time left per tick. With `ME_STREAM_CONSOLE` the route player streams at that speed, the same each time. A read beside a read
of the display [has its own speed](perf-elastic-preparation.md). The tables below come from the figures before that.

| Flight route with the console's delays | Before | After |
|---|---|---|
| Discarded preparations | `Escape_R1` f9254, `Escape_Plaza` f17902 | none |
| Held at the vent | 523 ticks | 0, last level 706 ticks before |
| Held after the second lift | 54 ticks | 0, last level 99 ticks before |
| Held on the stairs to the plaza | 380 ticks | 0, last level 394 ticks before |
| Arrivals of the first lift | 769 ticks | 361 ticks |

The console had discarded the same two levels, at f9316 and f18927. "Before" was measured on e0d0872e, "after" on
0cb26aa7 with the change.

With a card and a processor 1.3 and 1.5 times slower no level is held either. The last levels come 707, 99 and 395 ticks
before the story needs them at 1.3, and 684, 99 and 406 at 1.5. The 99 ticks do not grow with a faster card: the lift
asks for its levels late and one visit takes 11 ticks.

Without delays the route gives the same values in every row and the same 43 publications in the same ticks as
before, with 8192 and with 512 records.

- `test_console_delays_hold_no_level`: the whole route at the console's speed and 30 % below it, no wait and no discard.
- `test_prepared_level_survives_eight_clears`: rows equal with one hint and with all of them.
- `me_campaign_prepared_code_gets_its_final_slots`: every script operand of `Escape_Plaza_Spt` names the same object
  after a cold read and after a preparation that another level's departure moved to other slots.
- `me_flight_death_before_the_preparation_is_ready` and its three neighbours.
- `me_flight_a_level_behind_the_player_is_not_prepared_again`: a level of the office is not begun in the second lift, before
  and after a death, and one of the roofs is begun both times.

The estimate of the console's heap in `ME_ROUTE_LIMIT=measure` peaks at 245 MB in the office, where the levels of
`Escape_R1` wait, and at 254 MB on the stairs, where those of the plaza do. Before the change, with an
older cast that is 5 MB smaller, it was 211 and 218 MB. The heap has 285 MB
(272 MiB). The estimate for the console's last run was 216 MB, and the console measured 216. Hints for the levels of the
second lift as well cost 260 MB and saved 230 ticks in that lift: left out.

### Other chapters: computed lists

The console has played only Flight, so the times of another chapter are COMPUTED. `tools/stream_ahead.py` does it in
three steps. T is the output of `me_chapter_table.py --table`, which reads the Kismet and the streaming volumes of the
maps, P the folder of the chapter's packages and F that of Flight.

```sh
python3 tools/stream_ahead.py figures T SP02 P F > tools/routes/jacknife.console-stream.txt
# Play the watching and the skipping route (skipping_films() of flight_stream_route.py), without a model or a list:
AMR_STREAM_UNITS=8192 AMR_TRACE_ARRIVALS=1 ME_ROUTE_UNHURT=1 me_auto_player ... 2> watch.log
python3 tools/stream_ahead.py plan T SP02 tools/routes/jacknife.console-stream.txt watch.log skip.log > tools/routes/jacknife.stream-ahead.txt
```

- A level takes 49 ticks to read and 5.4 more per megabyte. That line covers 90 % of the 43 levels measured in Flight.
- 2,807 us per tick are free for streaming. Three quarters of Flight's ticks leave more.
- Every checkpoint needs a `mark` in the figures. Without one the model gives it the 18 ms of an idle console.
- The plan works backwards from the first checkpoint after each request whose restore set has the level. It takes off
  the visits of the game, the building and the reading, each 1.3 times as long, and 150 ticks more.
- The trigger is the last level that leaves this time. It is visible before the request and stays until then on every
  route, and a respawn on the way brings back the trigger or the level itself.

| Jacknife with the computed delays | No list | 53 hints |
|---|---|---|
| Story held at Container | 587 ticks | 0 |
| After that | shut in at Gate1, the next zone comes too late | the end of the chapter |
| Level waits, watching or skipping the films | 1 each, up to Gate1 | 0 |
| Level waits with everything 1.3 times slower | | 0 |
| Discarded preparations | | 0 |

Eight seeds with damage reach the end with no level wait, through ten deaths. Only the respawns drop preparations there.

The estimate of the heap peaks at 257.0 MB in E3, where the levels of StdE wait, against 254 MB for Flight and
an arena of 268.4 MB. A plan that has each level ready at its request, and not at its need, peaks at 260.9.
The list was computed again on 34e2a9c3, with the levels as they are drawn from the pack and the shared collision: 54 rows.
The estimate then peaks at 234.3 MB in E7 (two passes), and 4 to 6 MB more with the pause menu open. At both speeds no
level is waited for. Two levels are read twice, and still in time. `Stormdrain_StdE_Lgts` is dropped when the level
that triggers it leaves before the request. `Stormdrain_boss_Slc_spt` is prepared before a package that it takes
objects from, and starts again when that one arrives. The test allows these two by name.
`test_stream_ahead.py` checks the rules on a toy chapter and plays Jacknife both ways at both speeds.

### Running through the Factory and Shard loads

On the host, play each chapter from the start with `tools/chapter_play.py`, its level pack,
console read times and `ME_GC=indexed`. Repeat with `--forward-hint keep_ours`. The baseline
was `d963ad136` with the 4.5 s, 4 s and 3 s stops removed. Both columns count ticks for
which the game held the world at 30 Hz, with no route stop in either run.

| Passage | Default before → after | `keep_ours` before → after |
|---|---:|---:|
| Steam room to conveyor hall | 15 → 0 | 15 → 0 |
| Arena lift corridor | 3 → 0 | 3 → 0 |
| Helipad stairs | 0 → 0 | 54 → 0 |

All three passages kept their floor and had zero frames missing a level. The earlier arrival
in the training arena also changed the chase. The route now takes the upper walkway from
the landing it reaches and jumps from the end of the beam.

In Shard, the old trigger for the background left at tick 21,575 on the `keep_ours` run.
The request came at 21,593, before the helipad lights could trigger the art and sound.
Use `Scraper_SB02_Mus` for all three hints. After the last server room restart, the art
was ready at 19,022 and the last of the three levels was visible at 21,808, before the
old hold at 22,124. The reader still observes the 32 MiB limit.

The final runs reached `Pursuit_chase_end` in 19,351 and 19,099 ticks without a death,
and `End_game` in 26,341 and 27,751 ticks with two and three deaths respectively.
All seven display pool counters were zero on all four runs. These runs do not count missing draws.

### Levels behind the player

Shard on the host with the level pack, the console's read times and `ME_ROUTE_LIMIT=measure`, seed 3: one death in the server
room at tick 15,645, the same ticks in both plays. The Vita has 272 MiB.

| Highest estimated heap of the console | Before | After |
|---|---:|---:|
| Play with one death | 234.0 MiB | 214.9 MiB |
| Plays without a death (seeds 4, 5 and 7) | not measured on this route | 212.5 to 212.6 MiB |

A play without a death is the same as before in every logged row (seed 2, 24,275 ticks). The Vita has not played it.

## Gain
No wait in the middle of the map on the host with the console's delays. The free cores are not in that figure. The
console has not played it yet.

**`Escape_St1` before the second lift**, on the host with the delays that the console had in trials 11 and 12, simple streaming
rule, one play each with and without the row. The play is the same up to the lift.

| Card and processor | Lift, without | Lift, with |
|---|---|---|
| as measured | 737 ticks | 643 |
| 1.3 times slower | 843 | 707 |
| 1.5 times slower | 992 | 820 |

A death on the roofs after the level is ready throws it away. It is begun again 125 ticks after the restart, ready 226 ticks later, and the lift is 94
ticks shorter too. The estimate of the heap has the same peak, 259 MB in the avenue.

Without delays the game is the same with and without it, tick by tick. The display pack does not change: the levels of the
sixth and of the seventh zone already have their places side by side. The console has not played it.

### Checks without timed stops

Host player, 8,192 units per slice, level pack, console read times and indexed collection.
Counts are ticks of a level wait on the faster route, before and after the hint change.
The last two columns give total ticks including automatic retries. Both stick settings reached
the end of each final chapter route with zero display pool faults. Missing draws were not measured.

| Chapter | Timed stop tested | Wait ticks | Default | `keep_ours` |
|---|---|---:|---:|---:|
| Flight | Kept the joined route and its door checks | 0 → 0 | 17,376 | 17,158 |
| Stormdrain | Removed 15 s after Gate1 and 12 s at Sluice_Out_RoofUp | 0 → 0 | 29,759 | 30,443 |
| Heat | Removed 4.5 s on the approach to the last disarm | 0 → 0 | 24,628 | 24,716 |
| Ropeburn | Kept 10 s at subway_traintunnel, later replaced by a look at the trains | 0 → 0 | 23,089 | 22,639 |
| Mall | Removed 0.5 s at Mall and 0.3 s at the corner | 1 → 0 | 26,043 | 25,839 |
| Boat | Kept 5 s after the fight at Approaching_Sniper | 0 → 0 | 19,605 | 19,328 |
| Kate | Kept 4 s before entering the lift, removed 5 s in the atrium | 0 → 0 | 16,841 | 15,437 |

A separate Flight trial omitted 8.2 seconds after Office_AfterCS, Chase and Chase_SoftLanding
and on the solar panels. Both runs reached Plaza without a level wait or pool fault. Dropping
the stop before the office vent as well broke the approach to the vent. The recorded Flight route
stays unchanged for comparison. Its default tick and camera files and state hashes matched the base.
Training also kept its tick log and final world hash through C33 (8,219 ticks).

Without the retained stops both runs failed in the train tunnel and after the fight on the boat.
The default stick also failed to approach the lift button in Kate. None waited for a level before
failing. In Mall the two backgrounds were requested together at tick 18,588 with `keep_ours`.
The first finished at 18,590, the second at 18,601. The shutter asks at 18,605.

In Ropeburn the fixed stops in the train tunnel fitted only one arrival. The pause between two trains is random, and
the same steps after a death always met a train. She now goes from recess to recess on the northbound side and
waits at each until no train will be on the next stretch. She does the same before the jump to the bar above the southbound
track. Started at the tunnel with 20 first stops of 0 to 15 s, the old steps reached the far door without a death
twice. The new ones did it for all of seeds 1 to 40, each with another first stop. Moved by 1 to 3 units or started up to
4 s later, 24 of 24 whole plays reached the end with no death in the tunnel. One died at the last train ride. These figures are
of that first version of the crossing. The old
route reached the end in 7 of 12 such plays with the default stick and stopped in the tunnel in 4.
From the checkpoint of that ride the fixed stops failed with seeds 1 to 16. The first train left at another moment than
after the tunnel, and on the second she stood at the side of the roof, where the rings of the tunnel hit her.
She now lets one train pass, boards the next, and crosses to the second just behind a ring. On both roofs she crouches near the
middle and looks along the train. A ring has a random bar, and some span the whole roof, so a few still hit her.
After the look at the trains (`until clear:`) comes `wait 7.3`. It is the delay from the train that has just passed to her jump on
the next one. It waits for no level and is not a stop for the loading.

Measured again with this last version of the route, on the Mac, without a death:

| Start | Plays | Reached |
|---|---|---|
| Whole chapter, points moved by 1 to 3 units or steps 0.9 to 6.3 s later | 14 of 14 | the end |
| `subway_traintunnel`, 20 seeds with each stick setting | 40 of 40 | `FanP` |
| `Train_Ride`, seeds 1 to 40 with each stick setting | 80 of 80 | the end |

Two weak places stay in this route:
- Line 204 (`run -58 -12550`, checkpoint `Renovation_Fight`): the default play with a pause of the menu every 1,000 ticks from
  500 to 9,500 dies at tick 10,487, after its tenth and last pause, and stops there at tick 11,033. The memory check counts the
  pauses, so it has all of them.
- Line 131 (`mount -2690 -10525`, at the pipe): a play that starts at `Start_subway_after` or `subway_inside_renovation` stops there in
  31 of 32 tries, as it nearly always did before. Whole plays pass. The way that holds from both checkpoints moves all later
  fights, so it was not taken.

A console plays without a seed and with `keep_ours`. The Ropeburn route stopped there at tick 13,323, on the console and
on the Mac alike. The shutter of `after_scaffolding` was down before she came to it. She now passes it 51 to 57 ticks after it
starts, out of about 80. On the console one play still missed the slide before it, 40.03 units from a point of radius 40, turned
back and found the shutter down, so that radius is 60. A blow can push her while she turns in the platform fight, so the turn has
5 s. A train beside the bars carries a trigger that hides the next bar from the search of the game. She looks at both tracks
just before she lets go, and after a wait she first swings up again, because the search reaches only as far as she is fast.
The shutter itself is right: measured from her touch of the trigger, it is at the same five heights after 49, 65, 78, 90 and
164 ticks here and in the PC game.
The last version, played on an x86-64 host with the time limits doubled as on the card:

| Play | Reached the end | Deaths |
|---|---|---|
| no seed, `keep_ours`, 22,573 ticks as on the Mac | 1 of 1 | 0 |
| the same, 1 to 8 ticks later from line 89 on | 7 of 8 | 4 in three plays, all on the platform |
| seed 1, both stick settings, menus and pauses | 5 of 6 | 0; the one that stops is that of line 204 |
| `Train_Ride`, seeds 1 to 8 | 8 of 8 | 0 |

The delayed play that stops (4 ticks) meets a second train on the bars and stops at line 426. The platform stays the
place where a play dies by chance; she starts again at its checkpoint and goes on.

The Kate route of the table took all flights of the last stairwell, where the guards on the landings killed her in about four of
ten tries. The route now starts at `kates_convoy` and leaves the stairs at the fourth landing, over the sill onto the ledge in
the shaft, with a roll at each of the two drops. A guard stands on that landing at (280, 23366). On the PC the play without a
seed and with `keep_ours` ran into him and died there three times, so she turns toward the shaft 115 units before the corner, not 80.

| Play, no seed, `keep_ours` | Reached the end | With one death |
|---|---|---|
| PC, plain (14,711 ticks) and 24 delays of 1 to 8 ticks | 25 of 25 | 3 |
| Mac, 20 delays of 1 to 8 ticks | 20 of 20 | 1 |
| Mac, 14 whole plays, seeds none to 4, both stick settings, menus | 14 of 14 | 3 |

The plain play on the Mac has one of these deaths, at the foot of the stairs, and goes on from the checkpoint. The two hosts do
not play the same ticks: speeds differ in the last digit from the first wall jump on, with the same route and stick values.

## Limits and reuse
A row can end with `trial`. It is followed only with `ahead_trial.flag` (`ME_AHEAD_TRIAL`). `Escape_St1` before the second lift is
such a row: it stays off until the Vita has shown its gain and the memory that is free while the level waits. The host cannot
tell that memory.

The figures of the model come from two plays of one route. The hints are for the way through Flight without a detour: a
player who runs a shorter way can still meet a wait. For another chapter, compute them as above. A route
that no log shows is not covered.
