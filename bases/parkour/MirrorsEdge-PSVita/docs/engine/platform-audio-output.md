---
title: Feed the audio output from a fixed queue, on the clock of the device
kind: platform
scope: engine
status: host-proven
commits: [36322a8c, 371c65f3]
files: [src/core/audio_ring.h, src/vita/audio_out.cpp, src/vita/me_audio_bridge.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
Sound cracked when a frame was late, and a full queue could damage samples being played.

## Cause
The game produced sound per game tick, but the device consumes it at 48,000 Hz whatever the frame rate. The first queue
let both threads move the read position.

## Change
- A queue with one writer and one reader, 16,384 stereo frames in static memory. Each side owns one index. When it is
  full, new frames are refused; when it is empty, silence is added and counted.
- The device thread takes blocks of 1,024 frames. 8,192 frames are ready before it starts.
- The mixer looks at the number of queued frames and mixes a little more when the queue gets low
  (`audio_reserve_frames`), at most 50 ms more per call.

## Why it is safe
No lock and no allocation on the audio path. Counters show lost and silent frames in the log, so a problem is visible.

## Proof
Unit tests `audio_ring_*`, one of them with 100,000 frames and two threads, also under thread and address checkers.

## Gain
Mirror's Edge rooftop tape: 789 underruns in Q11, 0 in Q12 (hardware reports; the sound bank changed too).

## Limits and reuse
Generic. The delay is up to 8,192 frames (171 ms); this was a choice for stability.
