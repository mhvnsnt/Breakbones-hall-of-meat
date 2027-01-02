# Mirror's Edge: bugs of the original game

Bugs the PC game has too. The engine reproduces them; the owner may choose to correct one on the Vita,
always with a switch that brings the PC behaviour back. Each entry says how to trigger the bug, what
proves the PC does it, and what the fix is or would be. A difference between us and the PC does not
belong here: it is our bug.

| # | Bug | Kept or fixed | Decided |
|---|---|---|---|
| 1 | Slide stops on the spot after a springboard | Kept, as on the PC | Owner, 2026-12-22 |
| 2 | No grab for 0.2 s after the feet clip a ledge (big jump of Flight) | Partly fixed on the Vita, PC behaviour behind a switch | Owner, 2026-12-22 |
| 3 | A vault over a rail with a drop behind it loses all its speed, by chance of the frame | Fixed on the Vita, PC behaviour behind a switch | Pilot, 2026-12-24 |
| 4 | She hangs in the air in a corner, for ever | Fixed on the Vita, PC behaviour behind a switch. PC by reading, its recording is asked for | Owner's choice against the original, 25 Dec 2026 |

## 1. Slide stops on the spot after a springboard

**What the player sees.** Faith jumps from a springboard, lands and slides: the slide animation starts,
but she stops at once and ends up crouched.

**When.** The slide starts less than about 0.15 s after landing from a springboard (move state 7).
Pressing crouch in the air counts. A later press slides normally, and so does any press after a
plain jump (state 11).

**Proof on the PC** (GOG build 41238, SP01 `Escape_p`, checkpoint `after_intro_flight`, stick input):

| Case | Slide (state 16) at 30 fps | At 60 fps |
|---|---|---|
| Springboard, 1 to 4 ticks (30 fps) or 1 to 7 ticks (60 fps) of walking first | 1 tick, then crouch | 1 tick, then crouch |
| Springboard, 5 ticks (30 fps) or 9 ticks (60 fps) of walking or more | 40 ticks | 80 ticks |
| Plain jump, slide right after landing | 27 to 40 ticks | 55 to 80 ticks |

The first case was also run at 120 fps, with the same result. Our engine gives the same states and
speeds as the PC for it at 30 fps. Keyboard input was not tested. Tapes and traces:
`pc-oracle/slide1222/rates` in the data folder.

**Cause.** `TdPlayerController.PlayerWalking.PlayerMove`, a script of the game: it brakes Faith when
the stick is released after a very short run on the ground. The slide makes the game ignore the stick,
which the script takes for a release. The speed drops from 720 to 13, below `SlideAbortSpeed`, and
the slide is aborted on the next tick.

**Possible fix.** Do not apply that brake while the active move is `TdMove_Slide`. It must have a
switch that restores the PC behaviour, and be off in every comparison with the PC. Not written.

## 2. No grab for 0.2 s after the feet clip a ledge

**What the player sees.** At the big jump of Flight, a take-off slightly before the end of the roof makes
Faith touch the parapet with her feet, slide off it and fall to her death without trying to hold on.

**When.** After the last vault, take-offs between about x 9978 and 9928. Earlier (10060 to 10005) she grabs
the parapet; later (from 9918) she lands on the roof.

**Proof on the PC** (same build and checkpoint, stick input): the same take-offs die at 30, 60 and 120 fps.
Tapes and traces: `pc-oracle/slide1222/nat*.txt` in the data folder.

**Cause.** When a falling pawn touches an edge that is not a valid floor, the game moves it off the edge and
sets `EvadeTimer` to 0.2 s. `TdMove_IntoGrab` refuses every ledge while that timer runs, and at that
speed 0.2 s is 300 units of fall.

**Fix.** On the Vita, the push off an edge during a fall no longer starts `EvadeTimer`, so she takes the parapet
from the take-offs between x 9978 and 9962. **The jump is not fully rescued.** No script of the game reads the
timer, and the grab check is its only native reader: nothing else changes. The timer that a step on foot starts
is kept. Letting go of a ledge uses another timer and still drops her.

**What is left.** The take-offs between 9958 and 9923 still die, by other rules of the PC game. She stops against
the parapet, and the reach of the grab depends on the speed towards the ledge: 200 units at 200 units per second
or more, 80 below 80. When she is within 80 units of the hold, the ledge scan no longer sees the ledge or she
is already below the hold. A trial with the full reach after a push saved no other take-off. Not changed.

**Switch.** `me_edge_push_stops_grab` (`src/core/me_parkour.h`) is true, the PC behaviour, in the engine and in
every comparison with the PC. The console application clears it, unless `ux0:data/MirrorsEdge/edge_evade.flag` exists.

**Tests.** `me_flight_big_jump_grabs_after_the_feet_clip_the_edge` for the fix,
`me_flight_big_jump_grabs_like_a_60hz_pc` for the PC behaviour. Register: `docs/engine/rule-edge-push-grab.md`.

## 3. A vault loses all its speed

**What the player sees.** Faith vaults a rail at the edge of a roof and drops straight down behind it instead of
flying on.

**When.** The vault begins on flat ground, the top of the rail is about 47 units or more above the middle of her
body, and there is no floor behind. Then it depends on the length of the frames: always at an even 30 Hz, never at
an even 60, by chance with frames of uneven length.

**Proof on the PC** (tape `sp00_rail_flat`, the rail at the planks of the tutorial, 10 runs): at an even 30 Hz the
speed goes from 463 forward and 480 down to 0.09 forward and 517 down in one tick. With frames up to 1 ms longer or
shorter, one of eight vaults after a jump ends with 24 forward. The others end with 166 to 527, and the one from flat ground with 332.

**Cause.** The last leg lasts 0.3 s. `TdMove_SpeedVault` sets a timer of that length and a speed that brings her to
the end in the same time. If a frame leaves a little of the time, one more tick has almost no way to go, so her
speed points down. The timer then ends the move, and the script gives her the whole old speed in that direction.
At 1/30 s, 2.2e-8 s is left after nine ticks. When she is already below the end of the leg, the move gives up one tick
earlier and nothing is lost.

**Fix.** On the Vita the step of her fall is cut where the timer ends. See
`docs/engine/rule-a-vault-keeps-its-speed.md`.

**Switch.** `me_vault_keeps_speed` (`src/core/me_parkour.h`). It works only with the 60 Hz step of the console
(`me_fall_step`), so every comparison with a recording at 30 Hz has the PC behaviour, and so has the console with
`ux0:data/MirrorsEdge/fall_frame.flag`.

**Tests.** `me_walking_sp00_a_vault_keeps_its_speed_at_any_frame` for the fix, `me_pc_oracle_sp00_rail_flat` for the
PC behaviour.

## 4. She hangs in the air in a corner

**What the player sees.** Faith jumps off a wall into the inside corner of two buildings and reaches for the edge. She stops
in the air and stays there. The stick, jump and crouch do nothing. The attack button lets her fall.

**When.** The view is turned from the wall in front of her, so that the edge she reaches for is beside her, behind the other
wall. First seen after ChaseJK in chapter 2, at (1895, 8854, 3108), on 25 December 2026. 3 of 2,700 starts beside that corner.

**Proof on the PC.** Recorded on 25 December 2026 at 30 Hz. From (1895.4734, 8854.1826, 3107.9568) with the speed (397.27, -0.73, -8.34) and the view
at -5000 she stands at (1895.4734, 8854.1826, 3107.9568) with speed 0 in all 60 ticks. Turn, use, take, jump and crouch free nothing, attack does. A jump
from (1765.607, 8854.838, 3044.861) with (550, -5, 480) hangs with each view tried from -5000 to -12000, once for 331 ticks. It grabs from 0 to 8000 and falls
from -1000 to -4000. Three units nearer to the wall it never hangs. With our program she hangs at each rate from 30 to 144 Hz.

**Fix.** When a fall has not moved her for half a second, the slide down the wall is made without the push. She falls,
as after letting go. Shorter stops stay as on the PC.

**Switch.** `fall_holds` (`src/core/movement.h`) is true, the PC behaviour, in the engine and in every comparison with the PC.
The console application clears it, unless `ux0:data/MirrorsEdge/fall_holds.flag` exists. This is the owner's choice against the original, 25 Dec 2026.
The two route players clear it too. A route that is compared with the PC (`ME_ROUTE_PC_STICK=1`) keeps the rule of the PC.

**Tests.** `me_grab_in_a_corner_ends`, `me_grab_a_fall_that_moves_is_the_one_of_the_pc`. Register:
`docs/engine/rule-fall-that-never-ends.md`.
