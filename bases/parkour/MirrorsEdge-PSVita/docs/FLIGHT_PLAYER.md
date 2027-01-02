# Automatic player

The same controller reads a route at runtime on the host, Vita and GOG 41238.
It observes the live pawn and checkpoint and supplies pad samples. It never sets
a pose, issues script commands or requests a checkpoint during traversal.
The [Start to Plaza table](flight/start-plaza-42a62324.tsv) records the first
continuous run with route 7bcce784 and engine 42a62324. On the Mac host,
Plaza activated at frame 16692. The run ended at frame 16707 after 556.9
simulated seconds and 31.28 wall seconds with heap snapshots enabled.
All 13 checkpoints activated in order with zero deaths. The alternate
ChaseFlyby start is outside this route. Exit 1 records six missing actions
in E7, three AIImmobile, one TdAIStasis and two TdSetCrowdVelDamping.
The maximum stall was 110 simulation ticks (3666 ms rounded down) approaching
the E6 lift on line 188. Around frames 13035 to 13140 the pawn edged sideways
at y=48306 to 48315. The counter resets when distance to the current target
improves by more than five units or the step ends. Deliberate waits do not
count. Frame presentation gaps and elapsed host time are separate metrics.

## Host

Run from the repository root on the host. Use one configured build and a matching
Flight cook with the corrected PrePivot placement. The variables below come from the release's retail environment.

~~~sh
cmake -S . -B build/host -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C build/host -j2 me_auto_player amr_unit_tests
build/host/amr_unit_tests route_
python3 tests/tool/test_flight_check.py
P=build/host/me_auto_player
R=tools/routes/flight.route
mkdir -p build/flight
play_flight() {
  "$P" "$ME_SP01_DATA" "$ME_FLIGHT_STAGE" "$@"
}
time play_flight "$R" build/flight/full.tsv 2>build/flight/full.log
python3 tools/flight_check.py "$R" build/flight/full.tsv
~~~

Simulation runs at 30 Hz with a 60 Hz maximum fall step and the console's
default ledge setting. The host uses the Vita session and loads scene bindings
on zone changes. It does not render. Diagnostics on stderr identify the frame,
zone, last checkpoint, route line, pawn, view yaw, move state and requested pad.
The TSV file is separate from the engine's boot output. Exit 0 means the route
completed with no local check failure, 2 means the player stopped, 1 means a
check, startup or runtime error. A crash or missing terminal row fails validation.
A local pass alone says nothing about PC parity.

For a separate diagnostic start, give a checkpoint as the last argument.
It uses the regular Continue path and never counts as a continuous run.

~~~sh
play_flight "$R" build/flight/office.tsv Office_AfterCS
python3 tools/flight_runs.py build/flight
play_flight build/flight/roofs.route build/flight/roofs.tsv
play_flight build/flight/deaths.route build/flight/deaths.tsv
play_flight "$R" build/flight/continue.tsv --continue Plaza 01bPlaza_Tunnels
play_flight build/flight/death-E5.route build/flight/death-E5.tsv Chase
~~~

For a short continuous regression through the office, use the same commands with
`tools/routes/flight-office-deaths.route`. In E3 the first two approaches expose
the pawn to enemy fire in the corridor. Both resume at Office_AfterCS. The third
passes the vents to After_Office. On the 07016c80 engine, deaths occurred at frames
7470 and 8571, respawns at 7565 and 8666, and the final row at 10361 had 2 planned
deaths, 9 enemies and a 2033 ms longest stall. Compare the events as well as the
counts since a different combat outcome can change those times.

Two more short routes, both repeatable on the host:

- `tools/routes/flight-details.route`, for a recording with sound. It skips the first film, stands
  still for 15 s, looks straight down standing and then running along the corridor to the first lift,
  and presses the outside and inside buttons with 5 s after each. It ends in the office on frame 2554.
- `tools/routes/flight-e6-straight.route`, from Chase_SolarPanels. It keeps the straight way to the
  lift at the end of E6, in front of the policemen.

The optional `--chapter ID` goes before the data root. A route must name
checkpoints and use positions from that chapter. It supplies no route conversion.

The roofs variant waits 600 simulated seconds at the first playable checkpoint.
The death variant attempts one hazard per staged zone. Some zones have no
confirmed fatal path. A surviving pawn times out. Continue destroys the first
story after reaching Plaza and starts another in the same process at
01bPlaza_Tunnels. The first table has the extra suffix `.before`. No save is written.

### History checks

The first row was measured on 42a62324, the others on 7a61658c with today's route.
The ordinary run is the baseline. The table below reports the terminal frame of
each attempt. A failed hazard cannot satisfy the death requirement. Separate legs
begin at the indicated checkpoint and stop at the next checkpoint. They are
independent measurements and do not establish an uninterrupted death run.

| Variant | Frame | Observation |
| --- | ---: | --- |
| Continue from Plaza to 01bPlaza_Tunnels | 16707 then 843 | Six E7 actions in the first table. The second returned to Plaza with zero errors. |
| Office_AfterCS | 9902 | Reached Plaza, no death. |
| Ten minutes on the roofs | 34474 | Reached Plaza, no death. |
| Deaths from Start | 3708 | Died on E0 frame 676, resumed at 708. Office's scripted sequence continued without a death on E2. |
| E0 after_intro_flight | 1518 | Death 166, respawn 198, reached RPA_Lower. |
| E2 Office | 1200 | Survived through the scripted scene. |
| E3 Office_AfterCS | 2954 | Death 1173, respawn 1268, reached After_Office. |
| E4 After_Office | 810 | Survived in the vent. |
| E5 Chase | 3493 | Death 1746, respawn 1778, reached Chase_SoftLanding. |
| E6 Chase_SoftLanding | 1345 | Death 152, respawn 184, reached Chase_SolarPanels. |
| E7 Avenue | 2910 | Death 542, respawn 574, reached 01bPlaza_Tunnels with six missing actions. |
| E8 01bPlaza_Tunnels | 2011 | Death 1073, respawn 1168, reached Plaza. |

The generator places hazards at named approaches in the supplied Flight route.
When changing the route, update the corresponding approach in the generator.

A run from each checkpoint of the route to Plaza, on the same engine:

| Start | Last frame | Deaths |
| --- | ---: | --- |
| Start | 16463 | 0 |
| after_intro_flight | 15812 | 0 |
| RPA_Lower | 15571 | 1, at the lift doors at the end of E6 |
| Office | 14047 | 0 |
| Office_AfterCS | 9902 | 0 |
| After_Office | 8236 | 0 |
| Chase | 7083 | 0 |
| Chase_SoftLanding | 7613 | 2, at the same doors |
| Chase_SolarPanels | 4287 | 0 |
| Elev_R1-St1 | 4168 | 0 |
| Avenue | 3187 | 0 |
| 01bPlaza_Tunnels | 843 | 0 |

At the end of E6 the route waits for a lift in front of policemen, which is not the
way the level intends. Whether they hit her depends on the run.

`tools/flight_entries.py` writes 20 ways into the vent of E4, from other drops and at
other speeds. All 20 pass, 150 to 490 units/s in the corridor.

The route goes straight at the first Chase door, so a run that gets there with
other guards, such as the one with the 600-second wait, needs no targets of its own.

## Route grammar

One operation per line, whitespace separated. A hash starts a comment. All
time limits are in simulated seconds. The first operation must be `check`, the last
`check`, `event complete` or `event completed`. The interpreter evaluates the current point before emitting a sample.

| Operation | Meaning |
| --- | --- |
| `check NAME LIMIT` | Wait for that actual checkpoint. Establish the retry cursor. |
| `check NAME LIMIT resumed` | The same, but a run that starts at the check just before goes on without it after the limit. For a checkpoint that the PC game does not award after a resume there. |
| `event ground LIMIT`, `event hang LIMIT`, `event interact LIMIT` | Wait for movement state 1, 3 or 39. |
| `event film LIMIT` | Wait for a film that the player may skip. |
| `wait SECONDS`, `use SECONDS`, `attack SECONDS` | Idle or hold the indicated button. |
| `skip` | Press the skip button once, then wait up to 2 s for the film to end. Fails at once when no film that may be skipped is playing. |
| `look PITCH TICKS [X Y Z R]` | Turn the view to PITCH degrees (-89 to 89, negative is down), hold it for TICKS thirtieths of a second, then come back to level. With a target, steer towards it at the same time. Fails when the view does not get there in 2 s. |
| `run X Y Z R LIMIT` | Aim at the target, correcting stick and yaw every tick until within a 3D radius R in game units. |
| `jump`, `climb`, `slide`, `barge` with the same five arguments | Apply jump, repeated jump, crouch or repeated attack while steering. Place a run point at the take-off. |
| `face X Y LIMIT` | Turn on the spot until the view points at X Y. |
| `mount X Y Z R LIMIT` | `climb` that counts only once she stands or crouches within R. A pass through the air does not. |
| `check NAME LIMIT from OTHER` | The same, but a restart in this lesson stands at the start of the checkpoint OTHER, so the steps after OTHER run again. |
| `until SIGNAL LIMIT` | Wait for something that the game shows. The signals are below. |
| `press KEYS SECONDS` | Hold one or two buttons and leave the sticks alone. `slide+attack` is two. The names are jump, slide, use, attack, select, turn, react, weapon. |
| `ahead KEYS SECONDS` | The same with the stick forward and the view left to the game. `-` is no button. |
| `hold KEYS X Y Z SECONDS` | The same, steering towards the target. |
| `go KEYS STATE X Y Z LIMIT` | The same, until her movement state is STATE. |
| `straight` as the last word of `jump`, `climb`, `hold` or `go` | On the ground the stick is straight ahead and the view alone steers. The game takes the sideways part of the stick into the jump, so a small correction at the edge sends her off to the side. |
| `foe DISTANCE LIMIT` | Run to the partner or the enemy of the lesson and turn to him. |
| `swing X Y Z R LIMIT` | Swing on a bar and let it go on the way up, in front of it. |
| `edge X Y Z R LIMIT` | Move along a ledge with her face to the wall. |
| `roll X Y Z R LIMIT` | `run` that presses crouch once, 0.15 s before the ground. |
| `cross X Y Z R LIMIT` | `run` that also ends when the game has given the next checkpoint. |
| `descend Z LIMIT`, `ascend Z LIMIT` | On a ladder or a pipe: go down or up until she is past the height Z. |
| `ride R DROP LIMIT` | On a moving platform: run between two points R from its middle, which turn with it, until it has gone down by DROP. R 0 stands still. |
| `near X Y Z R N` | The next N steps are only for a player who is within R of the point. Others go on after them. |
| `crouch SECONDS` | Hold the crouch button. |
| `event complete LIMIT` | Wait for the completion screen or a menu order to the chapter's destination. |
| `event completed LIMIT` | Wait for the session's script completion destination. This stays empty when real menus own the transition. |
| `ambush R LIMIT` | Stand still and face the nearest armed enemy, seen or not, until he is within R or the time is over. Put it behind a corner, before a `disarm`. |
| `fight BLOWS LIMIT R` | Go up to the nearest armed enemy, strike as he begins to strike (or to provoke him, when he waits) and count his stumbles. After BLOWS of them press the weapon button 0.4 s into a stumble. BLOWS 0 never does: she strikes until he is down. Over when she takes it, or when no armed enemy is within R. Celeste needs 8 (5 on Easy). With BLOWS she jumps aside from his other strikes, to a side that has floor, if both have towards the place where the step began. Without floor on either side she walks back there. Fails after the limit. |
| `disarm LIMIT [R [keep]] [early]` | Go up to the nearest armed enemy, stand within 110 units, press the weapon button when the game opens the disarm window, then drop the weapon. With `early` she also presses a third of a second into his strike, for this step only. Goes to one side for half a second when an obstacle holds her. Fails after the limit. With R, she lets the enemies be when none with a weapon is within R of her at the start of the step. With `keep` she retains the weapon for the next step. |
| `gun R LIMIT [REST]` | Fire at an armed enemy in sight within R and 69 degrees of the view. Stop after REST seconds without a target (default one), on losing the weapon, or at LIMIT. |
| `shoot TARGET SIZE LIMIT [zoom]` | Track `Package.Object` or `at X Y Z`. With `zoom` she looks through the scope first. Fire once after a tenth of a second within SIZE of the target. Check the effect with the next event or checkpoint. |
| `die`, `fatal_jump` with the same five arguments | Run or jump towards a hazard. Only observed death completes the step. Waiting within the radius for the hazard does not count as a stall. The deadline still applies. |

The game performs respawns. A planned fatal leg is consumed once. Two retries
are allowed after unexpected deaths, which still count against a pass. A
checkpoint event and a target's capture radius are independent. The usual roof
line activates RPA_Lower and does not enter the alternate ChaseFlyby start.

A melee target comes from the enemies that the controller has seen, and the console marks those as it draws them.
The host draws nothing, so in a route with a `disarm` or a `fight` the player marks the enemies inside the view, and those within
300 units. It does not test for walls. Other routes do not mark anybody.

`ME_ROUTE_UNHURT=1` gives her full health in every tick, to find a way. Such a run proves nothing and ends with code 3.

To find a way, on the host (`tools/me_route_eyes.h`):

- `ME_ROUTE_FLOORS="FRAME X0 Y0 X1 Y1 TOP BOTTOM STEP [RADIUS HEIGHT]"` prints every floor under a grid at that frame, as
  `floor X Y Z HEADROOM ACTOR`. With 34 and 86 at the end, only floors where her body fits.
- `ME_ROUTE_PICTURE="FRAME FILE.ppm X Y Z YAW PITCH;..."` draws what a body can touch, seen from that point.
- A route that stops on a time limit prints `blocked towards X Y at D by ACTOR MESH` for what stands within 100 units.

## Heat, the whole chapter

`tools/routes/heat.route` plays SP03 from its start to its end over 14 checkpoints: `--chapters TABLE --chapter SP03`.
On the first roof the player steers toward the landing until her feet touch down. A sideways
jump can put her behind the lip of the lower roof. Only that landing needs another vault.
On the next roof a short first takedown leaves her exposed to the second rifleman. She goes
around the end of the wall from cover. She looks for the catwalk guard while still on the
platform (400 units). Back on the ground she only takes a weapon within 240 units so she
does not chase him from below.

Use the SP03 recipe with `tools/chapter_play.py` and `ME_GC=indexed`. The console timing
table and level pack go together. Recompute the read plan after a new cook.

On the g22 host (`ff501f602` with these route changes), all 18 plays reached
`SP03_Plaza_04` with no deaths, level waits or display pool faults. For each play,
use the command and doubled limits from `chapter_play.command`, setting
`ME_ROUTE_SEED` in the returned environment or removing it for the first row.

| Seed | Default ticks | `keep_ours` ticks |
|---|---:|---:|
| Unset | 24832 | 24508 |
| 1 | 24951 | 24435 |
| 2 | 24771 | 24755 |
| 3 | 24881 | 24485 |
| 4 | 24727 | 24530 |
| 5 | 24739 | 24418 |
| 6 | 24740 | 24676 |
| 7 | 24797 | 24505 |
| 8 | 24805 | 24570 |

## Checkpoint probes on chapters 8 and 9

Host, 30 Hz, damage on, engine `127e41f68`. These are diagnostics. The report counts a death injected with
`ME_ROUTE_DIE` as unplanned. It fails even when the last instruction finishes. Only deaths at a route's own
`die` and `fatal_jump` steps count as planned.

### LandingAfterChase

The PC check of 25 December found two different worlds at the same save. The host agrees in both cases.

* From `kates_convoy` in E0, shorten the approach with `ME_ROUTE_PUT='330 -20600 8040 6206'` and jump
  into the landing trigger. The checkpoint changed at frame 515. With `ME_ROUTE_DIE=600` the player returned
  at 696, z 4480.4. The next roof held her at (−16849.7, 6983, 4101).
* A cold Continue at `LandingAfterChase` puts her at the same height in E2. On the way forward she fell
  to z −133 three times. The probe stopped there. Neither probe covers the rest of the chase.

The cold load selects the checkpoint's level set, which omits `Convoy_Roof-Conv_slc_Building`. Death reloads
the visible script and lighting levels (`_Spt` and `_Lw`) in the live world and retains the building.
`me_convoy_death_keeps_the_building_that_continue_omits` checks visibility and a pawn sweep on the next roof.
Start earlier to test the chase across a death.

Both cold starts use E2. In `Convoy_p`, `TdCheckpoint` exports 1439 (LandingAfterChase) and 1433
(Elevator_to_Conv) list the same 14 levels. None of the 12 streaming volumes lists the building.
The elevator start itself stands at z 4101. The sweep at (−16850, 6983) misses in both cold starts.
The absence of the floor there matches the package lists. Only the landing has a documented PC comparison.

### Scraper

The three route files and the combat commands came from `469102f51`. A separate host player used that route
interpreter against the engine above for 05 and 13. The base player can already run 15. Start each at its first
checkpoint with `ME_ROUTE_SEED=1` unless specified. The observations below concern these starts, not a full chapter run.

* **05, Lobby.** With both seed and `ME_ROUTE_JITTER` set to the same number, 2 of 5 reached
  `Scraper_Inside_elevator_lobby`, none cleanly. Seeds 3 and 4 arrived at frames 2185 and 2107 after one death
  each. Seeds 1, 2 and 5 hit the three-death limit at 1377, 1401 and 1390. Each last shot came from a
  `PatrolCop_Steyr` behind or beside the player during lines 17–20 (gun, turn, wait, gun). Cover the rear
  during the turn before lengthening the wait.
* **13, Server_room.** Seed 1 died at line 50 at frame 1758, restarted at 1854, took the forced death
  (`ME_ROUTE_DIE=2914`) on line 23, restarted at 3010 and died at line 50 again at 4740. On both runs
  towards (−8440, 5400, 72669) an assault guard hit six times for 17, taking health from 100 to −2.
  The last guard fired from (−9125, 4481, 72861). With seed 3 and `ME_ROUTE_DIE=1900` the restart at
  1996 reached `Scraper_Mill-Main_Slc` at 5424, entered E7 at 5441 and finished at 5471. Check exposure
  on the approach to the rack. These runs give no evidence of a permanently closed exit after reload.
* **15, End_game.** With `ME_ROUTE_DIE=1762` the restart came at 1819. Without menus the last instruction
  finished at 4913 with an unsupported `Engine.UIAction_OpenScene`. With real menus the end logo opened
  at 4570 and credits at 4913. The host normally steps those menus without drawing the scrolling credits.
  In a separate input probe Circle at 5000 produced the `tdmainmenu` order at 5001. Line 16
  (`event completed 150`) still timed out at 6816, exactly as with no button. Changing only that wait to
  `event complete 150` in the input probe finished at 5001. For a real-menu run, draw the credits to the end
  or dismiss them and wait for the menu order. See [the ending](engine/rule-end-of-the-game.md).

On the current automated route, the console and host both press Circle after 30 menu frames of credits.
A title order from the menu script satisfies `event complete`. A person playing can watch the whole sequence.

For a replay of the mill door, use the SP09 recipe and the real menus with seed 1. Compare the
`stream ahead ... asked ready=` rows for the group requested by `Scraper_p` action 1191. The last
connector of the roof stays visible through the request, even on a Rooftops restore. It can start
preparing the five Mill levels in volume 875 while the player is still on the roof. Leave the lights
and the connector to Main on their original triggers. Keep the helipad background on the music
trigger because the game asks for it again after it leaves. The hints prepare private objects only.
In the play table `stalled_ms` is the maximum over the route so far. For the door alone count consecutive
ticks without five units of progress on the run to (−7240, −2560, 10460), as in `route::Player`.

## Chapters 5 to 7

The individual chapter recipes read `games/mirrors-edge-sp05.json`, `games/mirrors-edge-sp06.json` and
`games/mirrors-edge-sp07.json`. Run the same play as the packager with a staged chapter. Use separate output folders
for the two stick settings. The command takes its seed, route and console reading times from the recipe.

~~~sh
python3 tools/chapter_play.py games/mirrors-edge-sp07.json sp07 build/me_auto_player "$DATA" "$STAGE/sp07" "$OUT/default"
python3 tools/chapter_play.py games/mirrors-edge-sp07.json sp07 build/me_auto_player "$DATA" "$STAGE/sp07" "$OUT/keep" --forward-hint keep_ours
~~~

`boat.route` runs from Start through the two car decks, ventilation shafts, both fights and the completion event.
On 3fa74e13f with seed 1 and the level pack, the default stick took 19,873 ticks and `keep_ours` took 19,496.
Both had three deaths with automatic retries, no level waits and no frames lacking a level. The host did not measure
individual missing draws. The chapter gate checks the final state and the display pools even when the player returns
1 after a death.

The chapter recipes play the full routes. The shorter `mall-start.route` and `factory-start.route` still
exercise the openings. The host runs below used the level pack, console read times and indexed collection.
Ticks include automatic retries. Both stick settings reached the completion event without level waits or display
pool faults.

| Chapter | Seed | Last checkpoint | Default ticks | Deaths | `keep_ours` ticks | Deaths |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| Mall | 1 | LastCP | 26,043 | 1 | 25,839 | 1 |
| Factory | 2 | Pursuit_chase_end | 19,351 | 0 | 19,099 | 0 |

In `mall.route`, approach the first disarm from the roof, keeping the weapon to clear the high walk.
Prepare the second half of the atrium while crossing the loading bay. Run straight through the corner before the shutter.
The [first background finishes its visit](engine/platform-level-preparation.md) in time for the second. After the fan, take the swing and stay on the suspended
platform to reach the last vent above the optional fight at CP_afterSWAT.

In `factory.route`, go north of the fans and drop to the outside shelf. The ladder on the far side of the
wire leads back to the duct. Jump from there onto the billboard roof. In `Factory_p`, touch event 1843 on
trigger 2634 at (16930, −5542, 3568) fires checkpoint action 1810. The `factory_sniper` restore point
(19201, −3695, 3370) lies on another part of the roof.

Run straight through the chute and the lift corridor. The [preparation list](engine/platform-level-preparation.md) starts the reads on the way.
In the arena, the vault onto the narrow platform and the landing on the upper beam leave different run-ups
with the two stick settings. Choose the next jump from the landing position. Two lighting levels from
the loading bay stay resident when the last lift reaches the pursuit roof. Include them in the display
pool layout for the roof to avoid a reload at the lift doors.

`factory-end.route` covers the last three stretches separately. Start it at Pursuit_chase with seed 2.
Barge the doors and keep running until the middle checkpoint fires on the roof. On the default stick she catches
the ledge, while with `keep_ours` she vaults it. The two host runs with the level pack reached the completion
event in 2,035 and 1,972 ticks respectively. Both had zero deaths, zero level waits and no frames lacking a level.

## The training

`tools/routes/tutorial.route` plays the whole training, from the opening to the question at its end. A checkpoint is the
number of a lesson: `C2` is lesson 2. The line `chapter SP00` at the top selects the chapter, on the host and on the console.

~~~sh
export ME_CHARACTER_DIR=COOK/characters   # without the bodies no blow lands
for seed in 1 2 3; do
  ME_ROUTE_SEED=$seed ME_ROUTE_JITTER=$seed "$P" "$ME_SP00_DATA" "$ME_SP00_COOK" tools/routes/tutorial.route tutorial-$seed.tsv
done
~~~

Every wait of the route asks the game, because the player at the console may load faster or slower:

| Signal of `until` | True when |
| --- | --- |
| `[L]`, `[R]`, `[SELECT]` | the prompt on the screen shows this button |
| `free` | walking, looking and the buttons are allowed, and no menu is open |
| `look` | looking and the buttons are allowed |
| `objectives` | the objectives are open |
| `disarm` | the weapon of the partner can be taken now |
| `charged` | the reaction time is full |
| `clear:X,Y,Z,R,S` | no train or car faster than 300 units per second is within R of the point, or will be in the next S seconds |

While the game holds the controls to show something, the clock of a step stands still, for 90 s at the most.

She cannot die in the training. The game puts her back to the start of the lesson, after a fall or a failed blow. The player
counts both as a death, so a clean run has 0. `tools/routes/tutorial-falls.route` falls three times on purpose, at two
places, and then has to finish the lesson each time.

On a ledge the game wants the stick let go once before "up" counts (`bLeftThumbStickPassedDeadZone` of the PC
scripts). A route that holds the stick from the wall climb on can leave her hanging there: wait for `free`, then 0.3 s without
the stick, then `ahead jump`.

To start in the middle, name the lesson last, after the table: `... tutorial.tsv C12`. The host plays the opening first, then asks the game for that lesson.

## Tick table

Set `ME_ROUTE_SEED=N` to seed the random numbers before the first tick. A route has to pass on several seeds:
the guards act otherwise on each. `ME_ROUTE_BOOT_SEED=N` seeds them before the level loads: that is when the takes
of the policemen's lines are drawn, once for the whole run.

A seed alone often leaves her path the same. `ME_ROUTE_JITTER=N` moves her too: the start is up to 20 units off and each key
comes 0 to 2 ticks late, all drawn from N, so two builds get the same disturbance. A death or a miss there is information to
compare between two builds. It is not a red by itself.

Set `ME_ROUTE_LATE_SOUNDS=N` to let the sounds be late, as on the console: the mix does not wait for their data, and no
read begins during every other N ticks (0: the card always answers). The run prints each late sound (`sound_late`, as in the
log of the console) and how many were late, and has to give
the same `ME_ROUTE_COST` table as without it. A run with `late=0` proves nothing.

Set `ME_ROUTE_PC_STICK=1` before any comparison with a recording of the PC. It cuts the stick as the PC does, and a wall can hold her in
a fall as on the PC (`ME_ORIGINAL_BUGS.md`, bug 4). Without it
the same route walks another line and the guards get another target, so times, hits and deaths cannot be compared.
She also has to start to run at the tick of the recording: change the first `wait`. `tools/pc_oracle/hit_share.py`
checks both, then compares the hits of the policemen.

Set `ME_ROUTE_TICKS=1` to write `TABLE.ticks.csv` beside the run table: place, velocity, view, field of view,
movement state and pad of every tick. The columns shared with the PC recorder have its names, so
`tools/pc_oracle/diff.py` compares the two. The run also writes `TABLE.cameras.tsv`, a path for `me_beam_cost`
(see [the image checks](../tools/image_check/README.md)).

Set `ME_ROUTE_VOICES=1` to print each line the policemen say: `voice FRAME id variation sub voice SPEAKER CUE
SECONDS`, the last being the time before the next line may come. The PC recorder prints the same without it, with
`ORACLE_VOICES=1`.

## Host memory snapshots

See [Flight heap growth](FLIGHT_HEAP.md) for the original baseline and object owners.
Use the [console allocation limit](FLIGHT_HEAP.md#host-allocation-limit-for-flight)
to record per-zone peaks and fail when a request would exceed the budget.

Set `ME_ROUTE_HEAP=1` for one run. The host writes `TABLE.heap.tsv` beside each
run table after startup and each committed zone change. Unset the variable to
disable the extra work. Rows group allocations by class and package for linker
objects, and by class and immediate outer class, enclosing actor and owning package for VM
objects. Bytes cover the object structure, property buffer and owned array
and string payloads. Deleted actors can still have storage. The separate live
and deleted actor columns distinguish those from active actors and templates.
The linker total includes package and table storage. It overlaps the other
rows, so adding every row would double count. The cache rows use the console
audio and clip counters and the host name table. Host pointer widths and the
absence of graphics allocations limit comparisons with Vita.

## Retail PC

Use a private copy of the recorder data layout in
[the recorder guide](../tools/pc_oracle/README.md). Only `launch.py` starts
the game. The example uses the dedicated directory containing copies of
`game` and `docs-template`. Never use the main recorder's mutable docs-run.

~~~powershell
$qa = 'E:\PSVita\Mirrors-Edge\MirrorsEdge-Data\pc-oracle\auto-player'
.\tools\pc_oracle\build.bat "$qa\bin"
python -X utf8 tools/flight_runs.py "$qa\legs" --retail "$qa"
~~~

Use a fresh destination each time. Add `--only Office` for one leg. The script
cuts at checkpoint boundaries and attempts a failed leg at most twice. It
keeps the normal 120 s process cap, private desktop, temporary Documents and
death stop. `reference.tsv` marks unrecorded legs. Each trace has its engine
ticks in CSV, the recorder log and a CSV-adjacent `.csv.tsv` table. For a
matched comparison, run the **same generated leg** from its first checkpoint
on the host, then use `python3 tools/flight_check.py LEG HOST.tsv --pc PC.csv.tsv`.
Never combine cold legs into evidence of a continuous playthrough.

## Console handoff

The option is `-DME_AUTO_PLAYER=ON` on a `-DME_VITA=ON` build. It defaults
off. A QA build without `ux0:data/MirrorsEdge/flight.route` follows normal startup.
The file takes precedence over direct boot flags and qa.pad. QA starts a
default profile, never touches the player's save (its own goes to `route-save`)
and keeps START + SELECT available to stop. Use the existing deployment gates. The following WSL
commands are for the console owner in an exclusive release window. Generate the
configuration once in a new directory, then reuse it. The generator leaves the
original recipe and build directories alone, enables the option on the QA
build and puts the tracked route in the signed-off package before the manifest
is generated.

~~~sh
R=/mnt/e/PSVita/Mirrors-Edge/MirrorsEdge-Data/release
Q="$HOME/flight-qa.json"
python3 tools/deploy/flight_config.py "$R/config-n2.json" "$HOME/flight-qa" "$Q"
python3 tools/deploy/release.py "$Q" "$(git rev-parse HEAD)" &&
python3 tools/deploy/install.py "$Q" plan &&
python3 tools/deploy/install.py "$Q" install &&
python3 tools/deploy/install.py "$Q" verify
~~~

Launch MEDGE0001. Look for `Flight route active` in boot.log, then
`Flight route passed` or `Flight route failed`. Read back
`ux0:data/MirrorsEdge/flight.tsv` and the normal frame-probe file. Retain the table
even on failure. Timed runs leave existing pictures untouched. For a separate
visual check, create `ux0:data/MirrorsEdge/flight-pictures.flag` before launch to
write one 960 by 544 RGB PPM per checkpoint, including `flight-Start.ppm`
and `flight-Office.ppm`. Remove the flag before measuring frame gaps.
To compare two settings, create `tick_pictures.flag` instead: every 150 ticks
it writes `flight-tick<tick>.ppm`, so two runs of one route show the same tick.
Leave the second after each picture out of a timing.
Reinstall the ordinary release for normal play.

## What an automatic run does not do like a real play

A cost in this list cannot show in a trial.

| | Real play | Automatic run on the Vita |
| --- | --- | --- |
| Title and menus | drawn before the chapter, and at the end | never opened |
| Pause, objectives, options | the world stands still, the menu is drawn, the sound pauses, options are saved | never: only START + SELECT is read |
| Controller | read and shaped on each frame, with the player's sensitivity | read for START + SELECT only, the route gives the input |
| Length of a tick | the real time since the last frame, at most 50 ms | always 1/30 s |
| Profile | loaded at the start, with its video mode | defaults, 30 FPS mode, never loaded |
| Profile save | at each checkpoint | since `save_inline.flag` exists: at each checkpoint, in `route-save`. Before: never |
| End of the chapter | goes on to the next one, or to the title | the program ends |
| Chapter | any | the one that the route names, Flight (`SP01b`) without a name |
| Fall step, push off an edge, a fall that a wall holds | the flags `fall_frame`, `edge_evade` and `fall_holds` can change them | always the console's values |
| Trophies | the game has none here | none |

It also does more: the route reads the state of the game on each tick, writes `flight.tsv`, and the marks of
`flight.watch` go to the log. The column `count_ms` holds what the counts for a row added to its frame. Rows appear at
checkpoints, changes of zone and every 1,800 ticks.

## Timed checkpoint runs

For a cold checkpoint run, prepend one line to the complete route and keep
the other lines unchanged. For example, on a host with the data above

~~~sh
{ echo 'window Office 60'; cat tools/routes/flight.route; } > build/flight/minute.route
play_flight build/flight/minute.route build/flight/minute.tsv
~~~

The same file works as `flight.route` in an `ME_AUTO_PLAYER` Vita build.
The checkpoint must be a named check on the route and a real story checkpoint.
Start uses the original boot. Other checkpoints use Continue with an in-memory
profile. The automatic player neither loads nor saves the player's profile. On
the Vita it saves at each checkpoint in `ux0:data/MirrorsEdge/route-save`.
The limit is 1 to 3600 simulated seconds at 30 Hz, excluding waits for
streaming. A timed stop produces a terminal `window` row, never a full-route
pass. A failure or the end of the route can stop play earlier. Compare only
runs with the same start, route and duration. An ordinary route without the
directive still starts at the chapter's default checkpoint on Vita.

## Interpreting a row

The table records checkpoint and zone transitions, deaths, respawns, every simulated
minute and the end. Script errors count world event failures, natives count distinct
missing names, actions count Kismet dispatch failures after crediting observed
session handlers in `handled_actions`, and streaming counts failed loads and tags. Kismet stops include failed actions and do not detect a silent
no-op. Enemies are live TdBotPawn instances with positive health. Door and lift
counts are inferred from actor and static mesh names among moving InterpActor
and TdDoor instances. Movers include unclassified ones. On the host and Vita,
the full census runs only when recording a transition, minute or terminal
row. Between rows the player follows indexed movers so a door that closes
again still counts. A new mover gets its starting pose on the first row
where it is present. Motion before that row can go unobserved. The PC uses the reflected level actor
inventory and cannot supply port-specific errors. Unknown fields use -1.

The checker compares counts at the first observation of each checkpoint and
uses a provisional 100-unit position limit. A movement target that gets no
closer by five units for five seconds fails the progress check. Memory is
resident bytes on macOS and Linux, working set on the PC and heap usage on Vita. Use
`--max-bytes` for a platform budget. Vita adds free CDRAM, used heap and the
longest interval between successful display callbacks in microseconds per
zone. Frame rate, storage stalls and memory limits require hardware.

## Missing pawn instances

Set `ME_ROUTE_DRAWS=1` on the host. The stage must include the same cooked
characters as the console. The runner captures and skins the live cast after
each simulation tick. It checks the same body slots that scene_app submits.
The expected set includes each live, positive-health pawn other than the local
player whose centre is inside the camera frustum, within the game's NPC draw range
(`kSp01NpcDrawSq`, currently 12,000 units) and
unobstructed by the collision world. Keep a row marked `hidden` when the
actor's own `bHidden` is set. Every other pawn in that set must have an
assigned visible row, a nonempty mesh and a skinned pose. A hidden component
or missing rig on a visible actor still fails the check. This tests the CPU
display list. A shader, texture or depth failure on the GPU still needs a
device capture.

The vertex rows of these tools are in `tools/me_skin_rows.h`. Without a level pack a change of the zone gives the weapons
rows of other sizes, so the rows are compared before each picture. A mesh larger than its row ends the run with a message.
Until 2026-12-25 the tools kept the rows of the start: in the lobby of chapter 9 a weapon of 10,748 vertices went into a
row for 6,425, and 4 of 24 runs crashed. The console does not do this when it streams (`keep_weapons`).

The sibling `.draws.tsv` has one row per expected pawn per frame, including
the skeletal mesh path and visibility flags. The cumulative `missing_draws`
column in the run table is -1 without this audit. One missing row fails the
run even when every checkpoint was reached. The route continues to collect
later faults.

On the continuous run through Avenue, the SWAT officer kept mesh 4
while the game script put him in stasis. At tick 14227 `OnTdAIStasis`
called `ActivateStasis`, which set `bHidden`. At tick 14307 `Stasis.EndState`
cleared it through the same function. The camera check saw the officer at
frames 14292 through 14300. All nine observations remain in the table.

The retail recording from Elev_R1-St1 on 22 December 2026 at 20:42:07
shows the same rule across two passes. All 259 samples of the three officers
in `Stasis` have `bHidden=1`. For each officer the samples immediately before
and after stasis have `bHidden=0`. The two games use different pawn numbers
and tick rates, so compare the transitions by state.

On the continuous route before the Assault template fix, the E6 officers
735, 743 and 751 each lacked a row for 222 frames. At E8 officers 1081, 1089
and 1098 lacked rows for 56, 36 and 34 frames. All six used
`CH_TKY_Crim_Fixer.SK_TKY_Crim_Fixer`. With ffb5384a they use
`CH_TKY_Cop_SWAT.CH_TKY_Cop_SWAT` and all 410 expected pawn-frames had
rows. Both runs drew all 60 E3 observations. These numbers cover only the
pawns the camera could see on each run. The separate E6 cold start died
three times with armed guards and reached the lift with the unfixed guards.
The latter failed the draw audit at f1137 with 663 missing observations.
