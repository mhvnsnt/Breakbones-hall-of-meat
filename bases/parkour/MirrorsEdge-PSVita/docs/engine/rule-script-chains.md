---
title: A chain of script actions runs to its end in the tick it starts
kind: rule
scope: game
status: host-proven
commits: [4cd47ad4, 4fb56800]
files: [src/core/kismet.cpp, src/core/kismet.h, src/core/matinee.cpp, src/core/matinee.h, tests/unit/test_kismet.cpp, tools/me_auto_player.cpp]
games: [Mirror's Edge]
---
## Problem
Doors, lifts, films and arrivals started one to three ticks later than on the PC, one tick for each link of the script.
A script that gives several impulses to one action in the same tick lost some of them: in the prologue the four policemen
of the patrol never started their arrival.

## Cause
The engine passed once over all the outputs in a tick, so a chain advanced by one link per tick. The PC keeps a list of
actions (0x00e12300, 0x00e11ae0) and empties it before the tick ends.

## Change
- The list of the PC: the last action queued is taken first, so a branch runs whole before the next one. A pass takes at
  most 999 steps. An action that waits is kept aside and comes back in the next tick.
- An event counts its trigger and its time when it is asked, not when it is played (0x00e123d0).
- `SeqAct_Delay` does not count down in the tick that starts it. A film gives its outputs one update after it stops.
- The events of the first level are taken when its sequences start: the world has begun by then (0x00b8896b, then
  0x00e378f0). The script of the story asks them again and is refused by `MaxTriggerCount`. The tutorial has no such
  script: without this second commit it never starts.

`docs/KISMET.md` has the full order.

## Why it is safe
- Only a game for which `Kismet::chained()` is true takes this order. Alice keeps the older one.
- On a host `ME_OLD_KISMET=1` gives the older order with the same program, so both can be compared at any time.
- The limit of steps ends an action that starts itself again without a delay.

## Proof
One program, both orders, against the PC recordings of the starts at a checkpoint, ticks at 30 Hz.

| | Older order | This order |
|---|---|---|
| Objects moved by a script, chapter 1, 13 starts | 1 to 3 late | 0 |
| Policemen and helicopters that appear, chapter 1 | up to 3 later | inside the 6 ticks between two PC samples |
| Prologue, 8 starts after the intro | | nearly every event that changes is one tick earlier |
| Patrol of the prologue, distance of the four men from their places on the PC | 117 to 548 units | 0 |
| Office, fifth guard ends his order (PC 12.63 to 12.83 s), 8 seeds | 13.00 to 13.17 s | 12.83 to 13.00 s |
| Office, she dies (PC 15.3 to 16.5 s), 8 seeds | 15.6 to 16.6 s | 15.5 to 16.6 s |
| Office, share of rounds that hit, 10 seeds | 18.6 % | 18.7 % |
| Lift, first round (PC tick 598), 10 seeds | 608 | 603 |
| Lift, share of rounds that hit (PC 29.9 %), 10 seeds | 38.7 % | 39.2 % |

- The 67 movement cases pass. The roof run had a number two ticks (60 Hz) too late, corrected on its own.
- `kismet_chain_runs_depth_first_in_one_tick` checks the order of a branch, the wait of a delay and the limit of steps.
- Four cases of the training level fail without the second commit and pass with it.
- The deaths route of the Office ends without an error in both orders, 3 seeds.
- Work of a whole fight: no difference outside the noise. The heaviest tick moves: a start at a checkpoint can hold the
  whole chain. Tick 1 of the Plaza 9.2 to 10.5 M instructions, of the Avenue 1.4 to 4.7 M, of the prologue rooftop 28.7
  to 11.6 M. Not measured on the console.

## Limits and reuse
- The start `01bPlaza_Tunnels` is 4 ticks early, 3 before. Its touch events come about 4 ticks later on the PC, whatever
  the order. The cause is not known: no PC recording shows the first 30 ticks of a start.
- The helicopter of the Chase was not on the test disc: not compared.
- The tutorial starts and runs here, but there is no PC recording of its script to compare with.
- In the prologue the clock of the tool is 32 ticks ahead, for it plays the intro first. Without them the cars appear
  within 6 ticks of the PC in both orders. The PC was read every 6 ticks, so one tick more or less is not decided there.
- Policemen can now arrive where they did not. A case that lets her stand still at the patrol sees her die, as on the PC.
- The places of the patrol were compared with the clock of the world set to zero at the start, as on the PC. The game does
  not do that yet when it resumes a checkpoint.
- Do not count a late script by adding a constant: the delay grew with the number of links.
