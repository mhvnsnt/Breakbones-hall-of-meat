---
title: Skip the Kismet scan with simple write counters
kind: rejected
scope: engine
status: reverted
commits: []
files: [src/core/kismet.cpp]
games: [Mirror's Edge]
---
## Problem
The scan of Kismet outputs runs on each tick, mostly for nothing.

## Cause
Outputs are written in few places, so counting the writes looks enough.

## Change
The scan of all sequences was skipped when no write or activation was counted since the last tick.

## Why it is safe
It was not. An output can be set in a sequence that is not active, and must be seen later, when the sequence becomes
active. The counters did not move at that moment.

## Proof
The replay of the tutorial stopped: "SP00 intro did not reach the jump prompt" (`docs/ME_SIM_PERF.md`, pass 1).

## Gain
Not kept, so not measured. The phase was 1.56 ms of 18.6 ms on the console at that time.

## Limits and reuse
Solved later: counters per sequence, and a sleeping sequence never marks them as seen. See
[the entry in use](perf-kismet-output-scan.md). ME_SIM_PERF.md was written before that and still says "rejected".
