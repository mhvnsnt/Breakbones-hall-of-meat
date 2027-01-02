---
title: Play a sound without reading it on the game thread
kind: perf
scope: engine
status: host-proven
commits: [11cefd6f, 0ee77bd7, 798fbb9f, 12d9697b, 2636e746, e0ea643c]
files: [src/core/audio_stream.cpp, src/core/audio_stream.h, src/core/native_thread.h, src/core/audio_data.cpp, src/core/audio_data.h, src/core/audio_prefetch.cpp, src/core/audio_runtime.cpp, src/core/audio_runtime.h, src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, src/vita/scene_app.cpp, src/vita/me_main.cpp, tools/me_auto_player.cpp]
games: [Mirror's Edge]
---
## Problem
Frame 1702 of the Office window on the Vita read a music wave of 1,612,520 bytes on the game thread. Frame 1699 read
seven voices of policemen in one tick. The host counts 638 such reads on the whole Flight route, seed 1.

## Cause
A wave had to be whole in memory before its voice could start. The warm list of a zone was read only at boot and at a
resume, so a zone that the player walked into had none. Whole waves also filled the 16 MiB early: 661 of the 2,544 waves
in the list of zone 3 fitted.

The bank stores a payload once, but each package that embeds a sound has a key of its own for it, and memory held it once
per key. The list of zone 4 has 3,026 keys and 29.1 MB of first parts for 1,534 payloads and 15.0 MB. The cook puts the
weapons and the steps of level packages near its end, so they never fitted.

## Change
- One thread, `AudioFeed`, does every read of a bank wave during play. The game asks and goes on.
- A wave longer than two chunks is kept as its first chunk, 64 blocks per channel, 0.7 s at 48 kHz. When it plays, the
  thread brings the rest. A long wave goes through a ring of four chunks per voice. A wave of up to six chunks, or one
  with a short loop, is read whole, in pieces of 64 KB, because a ring would read the same chunks again and again.
  A turn of a loop that draws again is the exception: [the room of played sounds](perf-room-of-played-sounds.md).
- Order of the reads: a voice without data, a new wave, the rest of the waves that play, the read-ahead of the streams,
  then the warm list.
- The warm list changes when the story asks for a level that the drawn zone does not have (`arriving_zone`). The waves
  of the old list stay until their room is needed.
- Memory holds a payload once, for the list and for the game. Place and size in the bank tell payloads apart, never a
  name: the cook gives equal bytes one place, and other bytes another. A wave leaves with the last key that has it.
- Order of the list: the waves that stream, since only their first chunk is read, then the sounds of up to two chunks
  (shots, steps, hits), the longer ones, and the ambience last. Within each, the order of the cook. A wave that the game
  let go is read ahead again.
- The preload of a checkpoint follows the same rule when the thread runs: it counts, reserves and reads a payload once for
  all its names, and leaves out a payload that the game already holds. A wave stays while one of its names is wanted.
- The mixer thread holds a voice whose data is missing and plays it from its first sample when the data comes.

## Why it is safe
The game side of the mixer has its own clock and never looked at wave data. The end of a sound, the output of a Kismet
action, a subtitle and the choice of a voice come at the same tick as before. The thread sees the bank and its own
buffers, not the world. What the game holds, the warm list and the rings share 16 MiB. The list gives way first.

## Proof
- `audio_stream_plays_the_samples_of_a_wave_in_memory`: the same samples as from memory, with loops, pitch, one and two
  channels, for each way to read.
- `audio_stream_late_voice_keeps_the_game_clock_and_its_end`: a card that does not answer for three ticks. The events
  keep their ticks and the sound comes 4,800 samples late, whole.
- `audio_stream_game_thread_reads_no_wave` fails with `ME_SOUND_INLINE=1`: two reads on the game thread.
- `audio_stream_holds_a_payload_once_whatever_its_names`: three keys share one wave, a sound with the same name and size
  but other bytes stays apart, and the wave leaves with its last key.
- `audio_stream_reads_a_zone_ahead_inside_its_budget`, and the cases of `arriving_zone` in `test_me_sp01_vita.cpp`.
- The whole Flight route, seeds 1 to 3, with and without the switch: the same state hash on 18,074, 18,011 and 17,962
  ticks (`route_cost.py same`), all three pass.
- The same route with sounds that come late, as on the Vita (`ME_ROUTE_LATE_SOUNDS=N`: the mix does not wait, and no read
  begins during every other N ticks). Seeds 1 to 3 give the state hash of the run that waits on 16,658, 16,566 and 16,575
  ticks, and every run ends:

  | Card silent | Sounds late, seeds 1 / 2 / 3 | Longest wait |
  | --- | --- | --- |
  | never | 3 / 1 / 1 | 0.17 s |
  | 10 ticks of 20 | 37 / 28 / 40 | 1.6 s |
  | 90 ticks of 180 | 311 / 338 / 330 | 10.3 s |

- The thread and the lock moved to `native_thread.h` without a change of the Vita program: the 34 objects that reach these
  headers have the same code, data and relocations before and after, names apart (2,213,370 bytes of code, GCC 15.2.0,
  binutils 2.46.1 on the Mac).

## Gain
| Flight route, seed 1 (`ME_ROUTE_SOUNDS=1`) | Host | Vita |
| --- | --- | --- |
| Waves not in memory when asked for | 638 to 164 | not measured |
| Of these, machines and ambience | 156 | not measured |
| Of these, shots, steps, hits, doors and music | 0 | not measured |
| Of these, read on the game thread | 638 to 0 | not measured |
| Most encoded sound held, rings not counted | 26.1 to 16.8 MB | not measured |

## Limits and reuse
`sound_inline.flag` on the Vita, `ME_SOUND_INLINE` in the route player and in the sound tests, bring back the old path.
A sound that is not ready starts late, which the PC does not do. The log says how late: `sound_late frame= ms= ticks= start= wave=`, in ticks of 1/30 s.
`start=0` is a gap in a sound that already played. The host waits for its data instead, unless `ME_ROUTE_LATE_SOUNDS` is
set, and a delay on the host says nothing about the card of the Vita.

The first chunk of a wave has no check of its own, the checksum of the bank covers the whole wave. The warm list of an
arriving zone is up to 16 MiB of reads while its levels are read too. Watch `stream_wait` on the Vita.
The level trace needs whole waves and turns the thread off.
