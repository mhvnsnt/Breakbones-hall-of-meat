---
title: The body of a pawn ticks right after the pawn, and the step of a clip moves her one tick later
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [a0526e0c, e21c973c, 70fe30b9]
files: [src/core/animtree.cpp, src/core/animtree.h, src/core/me_parkour.cpp, src/core/me_parkour.h, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
- The third shot of a burst pointed 0.26 to 0.29 degrees away from the PC. The first two were exact.
- At 60 ticks a second a pull-up or a sideways jump from a ledge ran one tick early, 3.5 units off. She stopped dead at its end, 6.1
  units short.

## Cause
1. READ in the PC executable, actor loop 0x00B55D50: an actor ticks (0x00B56BC0), then its own components (0x00B54910), then comes the
   next actor. The weapon is a later actor, so its refire timer runs after the body of the pawn has moved. The clip of a shot moves from
   the next tick. Ours ticked the body of the player after all actors, so the clip of the second shot was one tick ahead.
2. READ, `CalcVelocity` 0x00EFC460: the physics of a pawn use the step that the mesh took one tick before, and turn it into a speed.
   Ours moved her in the tick of the mesh and left her speed at zero.

## Change
1. `animtree_ticks_with_actor` is true for the player as it was for a policeman. The exceptions for a roll and a stumble are gone: the
   common order now does the same.
2. `take_root_motion` keeps the step of a clip, `move_by_clip` moves her by it in her next tick and stores the speed she made.
3. Every clip tells the move that it has lost its weight (PC 0x012BAA50). In a sideways jump from a ledge that event ends the root
   motion one tick before the move ends. The PC then flies her on with the speed of the clip. `move_by_clip` says so, and `me_fly`
   moves her for that tick.

## Why it is safe
- The player's input still comes before all actors. The first two shots stay at 0.000 degrees.
- Eight recordings of the PC (climb, hang, vaults, slope, slide, run, two weapons) give the same places with the old order and the new.
- **It moves the game, as on the PC**: a move carried by a clip starts one tick later, and she slides on a little when it ends.
- The step is dropped when the move changes or the mesh no longer carries her.
- 325 cases of the player, same machine: none is newly red. 13 are red with the old order and the new. Four were red on 7b6857b6 and
  are green here: `me_flight_a_vault_ends_with_a_last_step` (the branch below this one) and three that were not looked into.

## Proof
| Against recordings of the PC | Before | Now |
|---|---|---|
| Third shot of a burst, Minimi, 5 angles | 0.264 to 0.286 degrees | 0.000 |
| First and second shot | 0.000 | 0.000 |
| Moves from a ledge, 60 ticks a second, `after_intro_flight` and `Chase_SoftLanding`, 40 parts | 3.5 and 6.1 units | 0.03 |

- The shots were measured with me/arms-follow-view merged in, because the aim needs the arms to follow the view. Without that branch
  the order is right but the shot is not.
- `me_flight_a_clip_carries_her_one_tick_later`: ten places of a sideways jump and the slide after it, all within 0.02 units.

## Limits and reuse
- Pistol, 8 shots compared: 5 exact, 3 are 1.2 to 8.4 degrees off. The same three with the old order, so not this fault.
- In `Office_AfterCS` three moves from another ledge are still 2 to 16 units off, 6 to 18 before.
- No component waits for a later tick group in our loop. On the PC such a component is put off (0x00B54910).
- Any UE3 game: tick the components of an actor inside the actor loop, not after it.
