---
title: A checkpoint that is resumed starts the clock of the world at zero
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [cd86e573, 38b8a22c]
files: [src/core/me_sp01.cpp, src/core/world.h, src/core/audio_data.cpp, tests/unit/test_me_sp01_vita.cpp, tests/unit/test_me_ladder.cpp]
games: [Mirror's Edge]
---
## Problem
Prologue, checkpoint "Cops": she falls 7.8 m. The PC rolls her 325 units forward without a button. Ours stood still and
lost 15 health, and the four policemen fired their first round at 8.2 s in place of 2.5 s.

## Cause
A chapter with an intro plays about one second of it before it goes to the checkpoint. The clock kept that second, so the
world of the checkpoint began at 1.07 s or later. Scripts compare the time with zero: `TdPawn.CanSkillRoll` allows the
roll for 1.2 s after `RollTriggerTime`, which is zero in a new world.

What the PC does. Three functions of the program write the time of the world: the tick, `UWorld::BeginPlay` (0x00b885d0),
which clears the three clocks, and the travel without a new map (0x00b8cfd0), which copies them.

| Way in | PC | Known by |
|---|---|---|
| Checkpoint or "continue" in the menu | `start MAP?LoadCheckpoint=...` opens the map: zero | read, and measured on the recorded starts |
| Next chapter | the same command (`OnLoadNextLevel`, `SeqAct_TdChangeMap`): zero | read |
| Reload after a death, or from the pause menu | `ResetLevel` in the same world: the time goes on | read |

## Change
- `World::restart_clock` puts the time at zero. `resume_checkpoint` calls it before it loads the levels, and
  `advance_to_playable_start` before its reload.
- A sound mode that fades keeps the time it had left: its two ends are times of the world.
- A reload after a death is not touched. The next chapter already has a new world, thus a new clock.

## Why it is safe
A time kept from before would lie in the future. Looked for in two ways, on the live objects after a resume:
- two resumes, with 1.07 and 1.68 s before them: of 2 million numbers only eight differ, the age of eight smokes;
- no number of the live objects is one of the times of the ticks before the resume (three checkpoints), except four ages
  of clips.

In our own code, read place by place: timers count up from zero, latent sleeps count down, the flash of a hit and the
texts with an end cannot exist before the resume, navigation and helicopters belong to levels that load after it. The
fade of the sound modes was the only one, see above.

## Proof
`me_sp01_a_resumed_checkpoint_starts_the_clock_at_zero`: red before (1.07 s, 0 units forward, 85 health), green after
(0 s, 306 units, 100 health; PC 325 units, its health at
the landing is not recorded). It also checks that a reload keeps the time. The fade is in
`me_ladder_flight_12037_contact_mix`.

| | before | after | PC |
|---|---|---|---|
| Cops, 8 seeds: first round | 8.2 s | 2.5 s | not recorded |
| Cops: first hit by a policeman | none in 8 s | 3.4 to 4.8 s | before 3.4 s |
| Cops: dead | 0 of 8 in 8 s | 8 of 8, 5.7 to 7.8 s | 3.4 s, one play |
| Five prologue tapes, 3 seeds: end | | same place in 15 of 15 | |
| Flight with two deaths and reloads | | same events, time never goes back | |

## Limits and reuse
- At Cops the PC still kills her 2.3 s earlier than ours. That is open. One PC play, recorded from 3.4 s only.
- The numbers of a run move by 1.07 s in the prologue. Older tables of ours have the old clock.
- A new way in must say what the PC does with the clock, and call `restart_clock` only if the PC opens the map.
