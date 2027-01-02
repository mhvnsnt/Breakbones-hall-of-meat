---
title: Recompile the original executable for the Vita
kind: rejected
scope: engine
status: rejected
commits: []
files: []
games: [Alice]
---
## Problem
Translating the console executable looks faster than writing a runtime for its scripts.

## Cause
A static recompilation of Alice for Xbox 360 already ran on a Mac.

## Change
Not done for the Vita. The runtime loads the packages, runs their scripts and has its own native code.

## Why it is safe
The recompiled program needs an address space of 4 GiB and the 512 MiB of the Xbox. A Vita program has 32-bit addresses and
365 MiB. A mix of both keeps the same memory model, so the same problem.

## Proof
Sizes measured on the Mac version: 57,301 functions, 51.2 MiB of ARM code, about 439 MB of memory used
([ARCHITECTURE_DECISION.md](../ARCHITECTURE_DECISION.md)).

## Gain
Not measured on the Vita. The document assumes 3 to 5 FPS.

## Limits and reuse
The recompiled or original program stays very useful as an **oracle**: put probes in it, record inputs and outputs, and
compare. Most rules of this register come from such recordings, from disassembly or from data.
