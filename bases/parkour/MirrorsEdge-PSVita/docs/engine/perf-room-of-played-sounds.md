---
title: A played sound keeps no more memory than its wave, and a turn of a loop only the first part
kind: perf
scope: engine
status: host-proven
commits: [f1a0b86c, 2e0f99a3]
files: [src/core/audio_stream.cpp, src/core/audio_stream.h, src/core/audio_data.cpp, src/core/audio_data.h, src/core/audio_runtime.cpp, src/core/audio_runtime.h, tests/unit/test_audio_stream.cpp, tests/unit/test_me_sound_loops.cpp]
games: [Mirror's Edge]
---
## Problem
After the checkpoint `After_Balance_Walk` a cistern picked a wave that was not in memory, so it started late
(`me_sp01_vita_continue_story`, red since the loops draw again).

## Cause
All encoded sounds share 16 MiB. What the game holds pushes the waves read ahead out, the machines first. At this checkpoint 34
of 1,568 waves had no room. A machine picks one wave when it starts, so any of the 34 could be late. The new draws of the loops
only moved the random numbers onto one of them. Three things took the room:
- A played wave of three to six chunks held its first chunk twice, once alone and once in the whole wave.
- Each turn of a loop that draws again left its whole wave in memory until its level left.
- A finished voice kept its ring until the next turn, seconds later.

A wave that was dropped was never read ahead again when room came back.

## Change
- The rest of a wave is read without its first chunk. The check over the whole wave stays.
- A turn of a loop that draws again plays the rest of its wave through the ring of the long waves. Only the first chunk stays.
  A wave that also plays outside such a loop keeps its rest in memory, and then the turns use that.
- A ring for a wave that plays once has no more chunks than the wave needs. A finished voice gives its ring back at once.
- When the room for the largest ring is free again, the reader goes through its list again.
- A wave drawn for the next turn is counted as late when it is missing at its turn, not when the reader still has to read it.

## Why it is safe
- `audio_stream_plays_the_samples_of_a_wave_in_memory` plays eight cases three ways, in memory, with the rest read whole and
  through a ring: the same samples and the same events.
- The budget and the reader thread are the same. No name of a sound is in the code.

## Proof
- `me_sp01_vita_continue_story`: red before, green now.
- `audio_stream_reads_a_zone_ahead_inside_its_budget`: what had to go comes back with the room. The test
  took two waves and then looked again while the reader filled their room: 32 of 400 runs red under load. The reader now stands
  still between the steps, with the same numbers, and the refill has its own check: 0 of 400, and 0 of 5 with 20 ms between
  the checks, where the test before was red 5 of 5.
- `me_sound_loop_asks_for_the_next_wave_a_turn_ahead`: after six different waves no rest is held. One wave is late when the card
  does not answer.
- On the core of `me/gameplay-g15` 4f02e2af these pass: 98 cases `audio_`, 29 `me_audio`, 3 `me_sound_loop`, 6 `me_caption`, and the
  reload of the second part. `me_ladder_flight_12037_contact_mix` passes in the whole suite. It was red in a small program that
  did not switch the crowds on.
  No whole suite and no whole level has run.

## Gain
| Case | Host | Vita |
| --- | --- | --- |
| Waves without room after `After_Balance_Walk` (MEASURED, before the core of g15) | 34 to 20 of 1,568 | not measured |
| Held by the loops that draw again once all their waves were heard (COMPUTED from the bank): Edge, Flight, tutorial | 2.3, 3.0 and 4.0 MB to 0 | not measured |
| Reads of a loop | its rest again in each turn, 23 KB per second and channel while it plays | not measured |

## Limits and reuse
- 20 waves still have no room at that checkpoint, all of them machines. A machine that picks one starts when its first chunk
  has been read. The game thread does not wait. The voice does, so it starts late and is not lost.
- `AudioFeed::take` says `warm` for a wave that is still being read. It means that the wave was asked for before, not that it is
  here. A voice that comes before its data stands still, and `late_voices` counts it with the length of the gap
  (`audio_stream_late_voice_keeps_the_game_clock_and_its_end`). `bank_fallback_reads` counts only waves that no list had.
- MEASURED on the console, 66 trials of Flight that log `sound_late`, 23 to 25 December: 392 late sounds, 8 to 12 in each of
  three whole flights. All are machines and the ambience of the town but two: one line of radio chatter (33 ms) and one gap in
  the music. 373 of the 392 come at most 43 ms late, a tick of the game or a little more, and 11 come more than 100 ms late.
  Nine of these are one stall of the card, up to 0.9 s, which cut the music for 330 ms. No shot, no step and no line of a story
  was late. So the order of the reader is right, and nothing is changed.
- A wave that has played stays in memory until its level leaves. At the end of the Edge these hold 11 of the 16 MB (host), and the
  waves read ahead lose that room. If a line or a shot is ever late on the console, let the waves that have played go first.
