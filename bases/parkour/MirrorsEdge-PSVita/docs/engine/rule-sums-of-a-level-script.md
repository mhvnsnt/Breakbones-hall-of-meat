---
title: A level script adds and subtracts numbers as on the PC
kind: rule
scope: engine
status: host-proven
commits: [795f8e02, 390c8f47, a573fac8]
files: [src/core/kismet.cpp, src/core/me_title.h, tools/pc_function_bench/cases_kismet.py]
games: [Mirror's Edge]
---
## Problem
In the city behind the menu the building of the chosen chapter should fade to red. The fade never ended: its sum stayed where it was.

## Cause
`SeqAct_AddFloat` did nothing. The title also runs without a `MeWorld`, so the rules of the levels of this game were off there, and `SeqAct_SubtractFloat`
was off with them. And a sum whose result goes back into one of its terms lost it: the links were written back in another order.

## Change
- Both actions compute `A + B` or `A - B`, and give the whole number too, rounded to the nearest, a half to the even one (0x00e17ea0, 0x00e18b50).
- The links are written in their order: a variable that a later link also fills keeps the value of the later one.
- `MeTitle` switches the rules of the levels on while it lives, and gives back what was there.

## Why it is safe
A variable that no later link fills is written as before. The rules of the title end with the title.

## Proof
The bench of PC functions runs the sums of the PC program beside ours: the same bits (`cases_kismet.py`). Run on 25 December, before g19 was merged into the branch.

## Gain
A correction.

## Limits and reuse
Any game of the engine with these two actions in its levels.
