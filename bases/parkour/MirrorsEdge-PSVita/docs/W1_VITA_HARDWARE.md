# W1 on a physical PS Vita, 12 December 2026

Three runs used the BLES01265 French data at 720 × 408 with the HUD at
960 × 544. The bench launched the PS3 executable through the existing
AMRV00001 slot with isolated PS3 data. The separate AMRP30001 VPK was
tested in Vita3K. Reproduction starts with the [staging and controls
guide](W1_VITA_GRAPHICS.md). No game data or console logs are required
to read this report.

## Equivalent scripted runs

One run per revision used the same 3,950 fixed steps, paced input, two
skinning slots, 16-bit merged LOD indices, GPU presentation sync, three
display buffers, threaded audio and root profiling. Each run verified
153,323,469 package bytes from scratch with zero receipt hits. The later
revision includes the intro, shared sound cues, contact shadows, lighting
and geometry fixes, camera changes and CPU optimizations. This comparison
measures their combined effect. The two camera paths and rendered views
differ.

| Observation | 60f6597 | 9321c5a |
| --- | ---: | ---: |
| Wall cycle, median | 34.19 ms | 29.41 ms |
| Wall cycle, p95 | 46.13 ms | 44.43 ms |
| Wall cycle, p99 | 66.77 ms | 64.82 ms |
| Longest cycle in the measured window | 1,384.68 ms | 1,032.64 ms |
| Simulation tick, median | 28.072 ms | 24.967 ms |
| Collision work, median | 11.382 ms | 7.967 ms |
| Script VM work, median | 17.567 ms | 14.284 ms |
| Startup tick 2 | 14.700 s | 11.015 s |
| Audio work within tick 2 | 2,856 ms | 117 ms |
| Unload at tick 1,080 | 1,185 ms | 821 ms |
| Unload at tick 1,936 | 1,206 ms | 858 ms |
| Camera distances below 60 world units | 45 of 132 | 0 of 132 |
| Free main memory after actor setup | 14 MiB | 13 MiB |
| Free CDRAM after actor setup | 30 MiB | 28 MiB |
| Output frames dropped by the audio queue | 196,864 | 609,024 |
| Silent output frames | 1,019,264 | 621,440 |

Wall cycles measure the time between frame starts after subtracting
intentional pacing sleep, frames 301 through 3,949. The tick statistics
begin at tick 31. Nested CPU categories overlap. Time above 33.3 ms
still occurs frequently, and the long stalls are visible. The frame
summary printed by the pipeline uses CPU work and excludes part of the
wait. Its reciprocal cannot establish a sustained display rate. The
10 Hz USB recordings were only used for visual checks.

The original and revised runs produced pawn digest `1325c0ef1c661beb`
and identical 29-event level traces. The revised run preloaded all 24
planned IMA files (9,211,280 bytes), with no misses. Both runs submitted
6,320,000 stereo frames at 48 kHz. Queue drops increased even as silence
fell. Audio continuity remains an open problem.

## Controller recording

The last run used the 6,240-sample controller recording, normal gameplay
camera, fixed step, saving disabled and a verified local receipt. There
were 126 source hash reuses. This route uses a different input sequence
and logging configuration and cannot serve as a repeat of either timing
run above.

- All 208 recorded camera origins matched the host at the precision logged.
  The pawn digest was `40a9025557301128`. No script error groups appeared.
- Twenty-one attacks landed. Deaths occurred at 3,298, 5,445 and 5,912.
  The combat gate emitted its destroy action at 6,219. The console test
  ended at 6,240. Only the longer host and emulator route covers traversal.
- Frames 3,001 through 6,239 had wall cycles of 36.10 ms at the median,
  45.33 ms at p95 and 50.61 ms at p99. The largest was 164.37 ms.
- The audio queue dropped zero of 9,984,000 submitted frames. It still
  reported 3,321 underrun grains. Input recording and replay do not test
  live player reactions, save compatibility or continuous sound.

Occasional occlusion during the initial approach, uneven animation,
missing lip movement and pauses on level transitions remain visible.
Testing more of the game requires additional scenery, sound and actor
coverage, plus a memory budget for each streaming transition.
