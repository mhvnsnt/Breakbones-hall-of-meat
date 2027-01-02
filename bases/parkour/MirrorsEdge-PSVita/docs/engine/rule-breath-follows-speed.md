---
title: The breath of the player follows the speed
kind: rule
scope: game
status: host-proven
commits: [4475a546, 8f2fe5fb, e3f9cbfe]
files: [src/core/me_body.cpp, src/core/animtree.cpp, src/core/audio_runtime.cpp, src/core/audio_prefetch.cpp, src/vita/me_sp01_vita.cpp, tools/me_cook_audio.cpp, tests/unit/test_me_body.cpp, tests/unit/test_me_audio.cpp]
games: [Mirror's Edge]
---
## Problem
Faith did not breathe, at rest or in a run. Only a few moves, as a roll after a fall, had a breath of their own.

## Cause
The breath comes from five silent clips of 2 seconds under a `TdAnimNodeBlendBySpeed`, one for each range of speed. Each
clip starts a breath when it begins. That node hangs below the child `No` of a `TdAnimNodeCinematicSwitch`. Nobody had
written the two nodes, so the switch stayed on its first child, `Yes`, and the clips never ran.

## Change
- `TdAnimNodeCinematicSwitch` takes the child `Yes` while `bCinematicMode` of the player's controller is set, else `No`
  (0x01213210, 0x01214100, 0x0120e270). The body seen from outside, `AT_C3P`, has the same switch.
- `body::speed_child` picks the child from `AverageSpeed` of the pawn, or from its velocity without `bUseAverageSpeed`
  (0x00ceea50, 0x01213ce0): the first child whose limit is not below the speed. Just above a limit, by less than
  `BlendDownPerc` of the step to the next one, the child below stays.
- The breaths, soft and medium, short and long, are read before play with the other sounds of the player: 56 waves, 718 KB,
  of which 105 KB were already there. The read-ahead of a zone is capped at 16 MB, and every zone of Flight has 42 to 65 MB
  of candidates as whole waves. It comes after her steps and the main music in the order of the cook. As part of the older
  plan by hand it had pushed out the music of the level, the largest wave, which was then read during play.

## Why it is safe
- The clips move no bone. In the tree of the first person the switch gives the root bone only.
- Both nodes are in the trees of the player only.
- Flight from the start to Plaza, seeds 1 to 3: the same place, speed, view and move on every one of the 51,928 ticks.

## Proof
- `me_body_speed_child_blends_down_early`: the choice at each side of each limit.
- `me_body_sp01_breath_follows_speed`: the first roof of Flight, soft breaths at rest and medium ones after two seconds of
  running. RED without the change, no breath at all.
- `me_audio_sp01_rooftop_uses_resident_waves_after_intro`: RED with the breath alone, which read a wave during play; green
  with the waves read before.
- `me_sp01_vita_pt2_probe_and_pause_reload`: RED with the breath in the plan (`ambience_011` read late after Continue).
- A PC recording of the same trees plays the same clips: `notifierdummyidle` at rest, `notifierdummywalk` and
  `notifierdummyrun` in a run.

## Limits and reuse
- Not checked yet: a chapter cooked again with the new order of the sounds, the console, and two thirds of the cases of the
  game.
- The tutorial and the Edge read the breaths before play since [the plan of the tutorial](perf-tutorial-sound-plan.md) and
  [the plan of the Edge](perf-edge-sound-plan.md).
- The time of each breath is not compared with a recording of the PC.
- `speed_child` is `UAnimNodeBlendBySpeed` of the engine and works for the trees of another UE3 game.
