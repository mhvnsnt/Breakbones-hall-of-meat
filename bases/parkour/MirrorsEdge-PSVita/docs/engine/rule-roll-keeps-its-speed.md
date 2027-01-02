---
title: A roll steps through her walk, and she keeps its speed when it ends
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [e4dd7550, 6d4a49f0, 7c8e9324]
files: [src/core/animtree.cpp, src/core/me_parkour.cpp, src/core/me_parkour.h, src/core/movement.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem

At the checkpoint "Cops" of the prologue, a player who does nothing dies 3.4 s after the start on the PC. With the
clock of the world repaired, ours died between 5.7 and 7.8 s. The hits of the PC took 21 points, ours 16 to 18.

A person who rolls feels two more faults. She stood dead still in the first tick after every roll, with the stick held or
not. And a kerb of eight units in the way stopped her for the rest of the roll, 240 to 350 units short.

## Cause

The clip of the roll moves her. On the PC that goes through her walk, so her speed is the way she made in the tick. She
still has it when the roll ends, and slides on until the friction stops her. Ours moved her with the clip but left her
speed at zero. She stopped dead at the end of the roll, 24 units short.

Ours also swept the step of the clip by itself. The walk goes up a low step, that sweep does not.

The order inside a tick was wrong too. The PC moves her before it ticks her body, with the step that the clip made one
tick before. Ours used the step of the same tick, so each place came one tick early.

At "Cops" those 24 units matter. A volume that starts 14 units past the end of the roll makes the four policemen
perfect shots. On the PC she slides into it before their first round. Each of the four first rounds then hits, and the
fifth one kills. They aim at her centre, so each bullet first goes through the trigger of the music around her. The
script measures the distance again from there, and gives the full damage of a shot from close by.

## Change

The roll (movement state 91) follows the rule that the stumbles had already (`steps_before_mesh` in animtree.cpp): she
moves in her own tick, before her body, with the step that the clip took one tick before, and through the walk. The walk
gives the speed and the step up. The separate path of the roll (`apply_skill_roll`, first repaired in e4dd7550) is gone.
The rule now holds for every move of the player: [the body of a pawn](rule-pawn-body-before-next-actor.md).

## Why it is safe

- Only the roll after a landing (movement state 91) changes its path. The two stumbles keep theirs.
- A wall that stops her also stops the speed, because the walk takes it from where she really went.
- The scripts and the pictures that read her speed during a roll now see what they see on the PC.

## Proof

- PC, 28 recorded rolls replayed tick by tick from 12 ticks before the landing to 30 ticks after the roll, compared by a
  program: with the stick held, into a run, into a slide, off an edge, over a kerb. Medians, and the worst of the 28:

  | | before | speed only (e4dd7550) | through the walk (6d4a49f0) |
  |---|---|---|---|
  | speed in the roll, off by | 258 | 18.5 | 0.0 (worst 0.0) |
  | speed in the first tick after it, off by | 233 | 0.0, but 7 rolls stand still | 0.0 (worst 0.0) |
  | place 1, 5 and 30 ticks after it, off by | 8.8, 24, 55 | 8.8, 16.6, 8.0 | 0.0, 0.1, 3.8 (worst 10.1) |

  Two more tapes press crouch 0.200 s before the landing. That is the limit of the script (`CanSkillRoll`), so the
  rounding of the clock decides: the PC rolls there, ours slides.
- `me_flight_a_roll_goes_over_a_kerb` is red before 6d4a49f0 (she stands at y -3509 with no speed) and green with it: at
  the PC's place y -3280.5 after 78 ticks, as on the PC.
- PC, 87 recorded rolls that end with a speed: in all 5,244 ticks of rolls that move her the speed is the way she made,
  and the first tick after the roll still has it (230 of 240 units a second in most of them). Compared by a program.
- PC, recorded start of "Cops": -7930.4 -4527.4 with a speed of -180.9 -31.9 in the slide, and -7948.1 -4530.5 at rest.
  Ours has the same numbers. Before, it stood at -7924.4 -4526.3.
- "Cops", eight seeds: 84 points lost at 2.57 s (81 in one seed), the fifth hit of 21 at 3.33 to 3.57 s. PC: 84 points
  lost at 3.37 s, when its record starts, and the fifth hit of 21 at 3.40 s.
- `me_sp01_a_roll_keeps_its_speed_when_it_ends` is red without the change (speed off by 795, wrong place, no perfect
  shot) and green with it.
- Of e4dd7550 alone: the 377 cases gave the same results as before, five prologue tapes and the Flight route with
  deaths, three seeds each, are the same tick by tick. None of these six routes shows the change; only "Cops" does.
- With the round of the scheduler, the states and the clock (me/gameplay-1), against the release before it: the whole
  Flight and the route with deaths pass on three seeds each. Mean cost of a tick 1.96 to 1.99 million instructions, the
  highest tick the same.
- Same round, the Office with the stick of the PC, 17 seeds: 13.2 % of 1,019 rounds hit (PC 13.8 % of 384), first hit
  432 ticks after the first round (PC 441), death after 532 (PC 508, 7 plays: p 0.03). She stays
  within 54 units of the line of the PC up to the first hit, 1,031 before; at the lift 97, before 268. Lift: 39.1 % of 184 rounds (PC 29.9 % of 127, p 0.12).

## Limits and reuse

- The PC starts 52.09 units higher at "Cops" (7067.09, the checkpoint is at 7015), so she lands one tick later than ours.
  Nothing in our world blocks the lower place. Not explained yet.
- "Cops" is recorded on the PC from the first tick since 24 December, six plays: 84 points lost at 2.60 and 2.63 s, the
  last hit between 3.40 and 3.57 s. Ours: 2.57 and 2.60 s, 3.33 to 3.57 s.
- In rolls recorded at 60 pictures a second ours stays one tick longer in the state of the roll, at the same place. That
  is the 3.8 units above.
- On the PC the speed is also the way she made in the moves 3, 10, 21, 22 and 24 (8,960 ticks). Ours was not compared
  there.
