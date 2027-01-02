---
title: Hold the encoded animations of a level across its reload
kind: perf
scope: engine
status: host-proven
commits: [9e31d82f, 309ae2c0]
files: [src/core/linker.h, src/core/linker.cpp, src/core/package.h, src/core/package.cpp, src/core/me_sp01.cpp, src/vita/me_main.cpp, tests/unit/test_me_respawn_reload.cpp]
games: [Mirror's Edge]
---
## Problem
A respawn [loads the script levels again](rule-script-level-reload.md) behind a white screen. On the
Vita the load takes about 4.8 s, and the card gives about 3 MB per second.

## Cause
When a level arrives, the animations that it may need later are read, compressed and kept in memory.
A level that left threw them away, and the same level read and compressed them again a moment later.
Over the three script levels of the Office that is 1.70 MB of card reads.

## Change
- While a `Linker::HoldNatives` lives, a level that is detached keeps these compressed bytes.
  `Session::reload_script_levels` holds one around the drop and the load.
- When the level is linked again, the held bytes join the candidates that a read ahead would offer.
  The usual selection takes what it needs, and the rest leaves with the other candidates.
- `natives_reread.flag` on the console, or `ME_NATIVES_REREAD=1`, gives the former reads. The log line
  of the reload has the reads, their bytes, and the count and bytes of what was held.

An earlier try, the branch `me/respawn-read`, read the whole levels ahead from the death on. It is
replaced: it kept up to 24 MB of decoded packages in memory, where this keeps nothing new.

## Why it is safe
Only file bytes are held, no object and no decoded animation. The held bytes are offered only after
the linker has shown that the file of the level is the same as before. The memory is the one that the
level already used, so the peak does not grow. All of it is dropped when the reload ends, also when it
fails. A level without classes does not take this way and reads as before.

## Proof
`tests/unit/test_me_respawn_reload.cpp` plays the same life twice, with the former reload and with
this one, and compares the two worlds: every object of the linker and of the script with every value,
its references, its flags and its script state, and the size of each kept asset. It compares again
30 ticks later, and all that the actors reach in each tick between. The cases are the Office, the Chase and the
Avenue with two deaths in a row each, a fall to the street, a fall on a roof, and a death while the
next levels arrive. The two worlds are equal, about 160,000 objects and 9 million values each time.

At the end each kept animation is decoded and compared with the bytes of the file of its level.

The hash of every actor after each tick is the same with and without both changes on Flight from Start
to the Plaza (seeds 1, 2 and 3), and on the Office route with two deaths
(`tools/routes/flight-office-deaths.route`, 36 animations held at each).

The test goes red on code broken on purpose: with nothing held, the reads do not drop; with one byte
changed in each held animation, exactly the 19 held ones of the Chase differ from the file.

## Gain
### Host
One reload on the host, mean of two deaths, with the change of
[the copy plan](perf-relink-copy-plan.md) off in both columns.

| Office | Before | After |
|---|---|---|
| Card bytes, first death | 54,050,981 | 52,615,709 |
| Instructions of the reload, millions | 846.6 | 799.3 |
| of which compression | 47.6 | 5.2 |

The host reads whole packages where the Vita reads parts of them, so only the difference counts: 1.44
to 1.57 MB less in the Office, 1.63 MB in the Chase, 5.17 MB in the Avenue. At 3 MB per second that
would be 0.5 s in the Office and the Chase and 1.7 s in the Avenue (computed, not measured).

### Vita
Not measured. Compare `read_us` of the reload line with and without the flag file.

## Limits and reuse
An animation that the player has already seen was decoded, and its compressed copy is gone. It is read
again as before. Any game that takes a level away and brings it back at once can use the class.
