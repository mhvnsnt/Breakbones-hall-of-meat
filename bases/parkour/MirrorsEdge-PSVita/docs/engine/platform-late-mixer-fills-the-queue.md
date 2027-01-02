---
title: A late mixer counts the ticks that wait, and a surplus of sound leaves the queue
kind: platform
scope: engine
status: host-proven
commits: [5ba2ff7b]
files: [src/core/audio_ring.h, src/core/audio_runtime.cpp, src/vita/me_audio_bridge.cpp, src/vita/scene_app.cpp]
games: [Mirror's Edge]
---
## Problem
Vita, build 9f229c7f, Flight, frames 512 to 1776, two plays: the output queue became full and 14,881 and 11,545 frames
were refused (0.31 and 0.24 s of sound lost). It then stayed at about 13,600 frames instead of 7,000, so everything was
heard 0.14 s late, past frame 2259 and until some point before frame 6909. MEASURED. Older builds with 7,559 to 13,831 frames refused near frame 900
show the same.

## Cause
READ: the clock of the game is not the cause. The ticks and the time of the console agree within 2,000 frames there, and
the mixer still gets one tick at a time. The code that decides is the same in the good build 90bd84ac.

- The mixer looks at the queue before each tick and mixes more when it is short (`audio_reserve_frames`). It did not count
  the ticks that it had received and not yet mixed. When it is late, the queue is short and up to 64 ticks wait. So each
  late tick got more frames, which made the mixer later still. Once it caught up, all the added sound was in the queue.
- Nothing took sound out of the queue. It got shorter only when a frame of the game lasted longer than a tick.

The mixer has little margin: its thread used 28.5 s of the 42.1 s of that part, 26.8 s in 90bd84ac (MEASURED). About 50 ticks
in a row at 35 ms give the fault with the frame times of the console (COMPUTED). That this happened there is a
deduction: the console does not record the cost of each block.

## Change
- The mixer tells the reserve how many frames wait behind the tick, and they count as queued.
- `MeLiveAudioSink` already added one frame in 192 when the queue was short. It now also takes one in 192 out, once the
  queue holds more than a start can leave (11,616 frames: the 8,192 of the start, a tick of 50 ms and one block of the
  port), until 8,192 are left, the tick that comes in included. The speed of the sound changes by 0.5 %, and the change comes in over several ticks.
- The line `audio reserve frame=... dropped=... queued=...` is also written when the number of refused frames changes, at
  most every five seconds.

## Why it is safe
A late mixer produces the same number of frames per second as before; it no longer adds any that nobody needs. The
wake-up without a tick (a long file read) is not changed. The start, and a queue in its usual range, are never shortened.
Cues, fades and the end of a sound stay on the clock of the game.

## Proof
- `me_vita_glue_audio_late_mixer_does_not_fill_the_queue`: the 1,747 tick times of the console, the real rule, sink and
  queue. Without the waiting ticks: 8,393 frames refused, no underrun, 3,083 frames at the lowest (console: 3,083 and
  3,082). With them: none refused, no underrun.
- `me_vita_glue_audio_surplus_leaves_the_queue_slowly`: from 13,568 frames back under 8,192 within the 58 s of the test;
  a shortened block keeps its two ends, its order and both channels.
- `audio_runtime_reserve_is_told_of_the_ticks_that_wait`: the mixer thread gives the right number.

## Gain
No frame refused in the test. Vita: not measured.

## Limits and reuse
Generic. A mixer that is too slow for longer than the queue lasts still leaves a gap: then the mix itself has to cost less.
