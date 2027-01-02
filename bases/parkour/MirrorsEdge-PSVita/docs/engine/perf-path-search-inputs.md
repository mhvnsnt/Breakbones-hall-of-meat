---
title: Read the previous route and bot settings once per path search
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [ad9b561a]
files: [src/core/me_navigation.h, src/core/me_path.cpp, src/core/me_path_fields.h, src/vita/me_main.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
An Office guard can evaluate hundreds of links in one search. The climb
adds long routes when the target changes floors.

## Cause
The edge loop repeatedly decoded the same old route elements and read
the same controller settings. No script runs between edges.

## Change
In an ordinary search take a local copy of the previous reach specs,
enemy distance, populated-path switch, threshold and penalty. Preserve the
strict 800-unit branch and per-link UsageCost fallback. Safer paths and
one-edge reachability keep the original code.

## Why it is safe
The search changes navigation points only. It still visits links in the
same order, applies the same blocking tests before old-route preference,
and reads each point's current users and their distances. Discard the
copy on return so subsequent script writes affect the next query.

## Proof
The new patrol test changes OldPath, enemy, cost and distances between
searches. Using <= instead of < failed at exactly 800 units. The existing
1500 randomized patrol and door cases passed with 668 paired searches.
ME_CHECK_TRAVEL compares the returned node and every written navigation
point byte against the reference after restoring the initial values. It
checked 1763 searches on Office deaths and 1017 from Start to Plaza. Both
replays matched all gameplay rows and player observations from 6c9bc096.

## Gain
Host, three pairs with the [window comparison](perf-trace-window-leaves.md)
protocol. Mean whole-tick instructions in millions fell from 4.664 to 4.600
in the fight (1.37%) and 5.327 to 5.287 in the climb (0.75%). The slowest
22 climb frames averaged 9.535 versus 9.390. The climb mean regressed
0.57% in pair two. Across frame medians 161 of 433 climb ticks cost more,
up to 0.072 M extra. Vita time is unmeasured.

## Limits and reuse
ME_TRAVEL_SLOW or travel_slow.flag at the Vita data root restores the
per-link reads. Boot logs the selection. This is safe only while the
search cannot call back into script or change the controller inputs.
