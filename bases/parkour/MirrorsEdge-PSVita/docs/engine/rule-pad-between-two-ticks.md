---
title: What the pad did between two ticks reaches the first of them that can use it
kind: rule
scope: game
status: host-proven
commits: [e8b53360, c1700ce5]
files: [src/core/player.h, src/core/me_parkour.h, src/core/me_parkour.cpp, src/vita/me_pad.h, tests/unit/test_me_controls_30fps.cpp]
games: [Mirror's Edge]
---
## Problem
A short tap in a long frame did nothing. A key let go and pressed again within one tick was pressed one tick late, 33 ms.

## Cause
The driver keeps 64 samples and ours asked for 8. At one sample per refresh that is 133 ms.

The input took one level per key and tick. It gave the release to one tick and the press to the next. The PC gets both as
commands, in order, before its next tick.

## Change
- `MeLivePad` asks for all 64 samples.
- `PadSample::again` names the keys that were let go and pressed again. `MeParkourInput::update` sends the release and then the
  press of such a key in the same tick.

This changes the game on the console and nobody has played it yet.

## Why it is safe
Samples that were read before are left out by their time stamp, as before. Routes and replays never fill `again`, so their
commands are the same. A key pressed again during a pause still waits one tick.

## Proof
`me_controls_30fps_tap_in_a_long_frame` and `me_controls_30fps_gameplay_edges`. Both are red with the old rule.

## Limits and reuse
Two full taps of one key inside one tick are still one press. The rate of the driver is the usual one per refresh; it was not
measured.
