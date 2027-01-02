---
title: A chapter package that is cut or of another build is not offered, and the player reads why
kind: platform
scope: engine
status: host-proven
commits: [ac06efb5]
files: [src/vita/me_chapter_build.h, src/vita/me_main.cpp, src/core/me_texts.cpp, src/core/level_collision.cpp, tests/unit/test_me_chapter_build.cpp]
games: [Mirror's Edge]
---
## Problem
The chapters are separate packages. When the program and the first chapter are new and a later chapter is still the one of
the build before, the game started that chapter. Nothing told the player that it does not belong to the program.

## Cause
Originally only the installer read `build.receipt` or `<chapter>.receipt`. The collision revision
used to cover most core changes. With another revision:
- `alc3.sources` of the chapter is refused as a whole, and `open_me_zones` writes one line that ends in `slow reads`;
- each `.amb` is refused, and the package itself is read;
- the `.alc` files are taken: their key is the algorithm, the configuration, the packages and the placed inputs;
- a list or a film that the old build did not cook is missing without an error.

The host player refuses such a stage (`tools/route_stage.h`) unless `ME_ROUTE_PART_STAGE=1` is set. The console had no such check.

## Change
`chapter_build_problem` looks at each chapter after the prologue when the program starts, before the menu:
1. `<chapter>.manifest` without `<chapter>.receipt`: the installer was cut. A card that the installer never wrote has neither file.
2. `alc3.sources` of every zone and every live set carries the revision of this program, and every row is whole.
3. `levels.vlp` opens (magic, size, checksum) and names the scenes that lie beside it.

Today's packages already carry all of this, so no chapter needs a new cook. A chapter with a problem is not offered. The log says once
`chapter refused, SP02 is not offered: ...`. Before the first menu the player reads "This chapter is incomplete or from another version
of the game. Install again: sp02", and reads it again at Continue or in the menu of the chapters. The save stays as it is. The chapter
before it ends as when no next chapter is installed.

`any_build.flag` on the card plays such a chapter all the same, for a trial. A trial build (`ME_TRIAL_REVISION`) keeps its one exception.

## Why it is safe
The check only reads. It refuses what was never tested with this program. The normal install brings both parts, and they pass.

## Proof
- `me_a_chapter_of_another_build_is_not_offered`: a small chapter made by the test. Right: offered. Each zone and the live set of another
  revision, the scenes of another cook, each index missing, the pack missing, an index cut at each of its 579 bytes, a pack cut at each
  byte, an install without its receipt: refused with the name of the file.
- MEASURED on the PC with the real packages: chapters 1 and 2 of g19 (17c8162191b8dab2, cc823c392f13cc1c) pass. Those of g18 are
  refused by the program of g19, and the text names the revision that cooked them.
- `me_language_missing_voices_are_named_and_the_menu_comes_back`: the new text fits its box in all ten languages.

Before the change:

Host, MEASURED on 25 December 2026: the player of dbd2f62f with the chapter 2 package of ed738631.
- Without the switch: `the stage is not complete: stale .../sp02/E0/alc3.sources`, no play.
- With `ME_ROUTE_PART_STAGE=1`: the chapter runs. 41 levels hash their packages while the game streams, 386.3 MB in all and
  78.0 MB for the largest one. With the
  route of that package she dies three times at `Exit_checkpoint2`: the route does not turn off the water, which is a wall in
  dbd2f62f. With the route of 092da0e9 the same program and the same old package reach the end: 30,153 frames, no death.

## Gain
No hidden slow chapter and no half chapter. Cost at the start: about three small files for each zone. 1.8 ms on the PC for the 20
folders of chapter 2 when the disk has them in memory. NOT MEASURED on the Vita: the log line `chapter build: SP02 ok us=` gives it.

## Limits and reuse
- An index that is cut exactly between two rows has no mark of its own. The receipt of the installer covers that case.
- The revision covers the listed format inputs and cookers. The release checks also cover the cook options and output inventory.
- The prologue is not looked at: it comes with the program, and its cook does not renew its index.
- The translations into eight languages wait for a native reader (`me_text_to_read`).

See [what every cooked file must say about its origin](format-cooked-file-identity.md).
