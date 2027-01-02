# The memory of Flight with the real menus

    bash tools/menu_memory/menu_memory.sh WORK

`WORK` is the work folder of a release, after its pack step. It is mounted read-only. The program of the package
(`host/me_auto_player`) plays the whole route once with the real menus; nothing is built. About 40 s. Exit 0 when at least
8 MB are left in every part of the chapter (COMPUTED), exit 1 and `RED:` with the reason in every other case.

    left = heap - console(part) - 0.844 x (host most(part) + dearest page(part) - host(part)) - static growth

- `host most`: the highest heap of all ticks of the part, loading included (`ME_ROUTE_HEAP=1`, `TABLE.live.tsv`).
- `dearest page`: what the pause, its options or one of four pages took at a stop, in the same tick. 28 stops.
- `console(part)` and `host(part)`: `reference.tsv`, one release played on the Vita and on the host, both without the real
  menus. The host value is the lowest peak of three plays, which leaves less room.
- `static growth`: code, data and bss of the eboot against the release of the reference, never under 0.

Before 25 December 2026 the gate played twice, without and with the menus, and subtracted one play from the other at each
stop. At a stop where rooms were loading the two were not at the same point, and the menus seemed to take 2.5 to 6.9 MB.
Now nothing is subtracted between two plays of the package.

## A chapter that no console has played
`tools/deploy/recipes/chapter-memory.sh` uses the same formula. The reference has no part of such a chapter, so each part gets the
most that a part of Flight holds on the console beyond 0.844 x its host bytes.

A pause changes the fights that follow it. In chapter 2 the player then died at a place that the route passes without one, and
the play ended at frame 4,805. So one play without a pause gives the heap of every tick, and three more give the pages, each
with a pause every 1000 frames of its third. These three may stop early. A part where no pause opened gets the dearest page.

## Proof
MEASURED, whole Flight, bytes per part:

- Three plays of 85c041f7: the peaks of a part differ by 0.03 MB or less, but 0.85 MB in the Avenue and 9.6 MB in the
  lift before it, where the loading may finish before or after the change of part.
- The computation against two other releases that were played on the Vita, console figure against prediction:

  | Release | Avenue | 01bPlaza_Tunnels | Office | Chase_SoftLanding |
  |---|---|---|---|---|
  | cb21ba35 | 259.66, 260.33 | 259.77, 260.55 | 244.25, 245.10 | 201.91, 199.42 |
  | 90bd84ac | 261.72, 261.46 | 261.81, 261.72 | 242.03, 242.66 | 203.82, 200.65 |

  The other parts are within 0.9 MB, but the lift before the Avenue: 24 MB too much, on the safe side. The largest
  prediction that is too low is 3.2 MB, in a part that has 77 MB free.

- 85c041f7: green, lowest 29.5 MB (COMPUTED). The same program with 30 MB more on purpose: red, lowest 4.2 MB.
- `tests/tool/test_menu_memory.py`: made plays, red for one tick between the stops that holds too much and for each number
  that is missing.

## Limits
- 85c041f7 holds 12 MB less than the reference on the host. The check on a second release covers a change of 4 MB. A play of
  85c041f7 on the console with `heap_log.flag` has the last word.
- Holes in the heap are not in it: the largest free block is smaller than the free memory.
- A peak inside one tick is not seen, on the host or on the console.
- The table of the console has 37 rows for the whole play.
- A new reference: play a release on the console with `heap_log.flag`, take the largest `heap_used` of each checkpoint, play
  the same release on the host three times, and set `REFERENCE` in `static_growth.py` to its static memory.
