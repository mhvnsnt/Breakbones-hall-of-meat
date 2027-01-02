# Finding differences from the PC game

How we find where a Mirror's Edge chapter differs from the PC game, without a person who plays it. A fault that a player
finds first is also a fault of this process: repair both.

## Layers

| Layer | Question | Tools |
| --- | --- | --- |
| 1. Inventory | What does the chapter use, and what is our state? | `tools/difference_finder/` |
| 2. No silent replacement | What does our engine replace or skip? | host logs of `me_auto_player` and `me_campaign_play` |
| 3. Movement and events | Is each actor there, does it move like the PC? | `tools/pc_oracle` (`census`, `calls`) |
| 4. Pictures | Is everything drawn that the PC draws? | `tools/pc_oracle` (`views.py`), `me_path_view` |
| 5. Actions | Does each ledge, pipe, door and button end like the PC? | not written yet |
| 6. Console | Does the whole chapter run in one go? | `docs/ME_RUN.md` |

A chapter is not ready while it has an unchecked cell in layers 1 to 3. Never show unchecked as equal.

## Rules learnt the hard way

1. **No name found is no proof of absence.** A game script (`On<Action>` handlers), a parent class or a general path can
   do the work. Such a topic gets the basis `name` and is printed as `verify` until a game was played on the host.
2. **Placed in a level is no proof that the PC shows it.** All 26 breakable window actors of the story are hidden and
   have no mesh. Ask the PC: `drawn`, `visible`, or a picture with and without the effect.
3. **Named in a script is no proof of use.** A cast to a class counted shield guards in every chapter; two place them.
4. **"Present" is not "works".** A helicopter that hangs in the air is present. Compare the path.
5. **Virtual functions have no script that names them.** The engine calls them by itself, so nothing fails when we lack
   one. The list comes from the virtual tables of the executable, the need for it from counters in the running game.
6. **Look for the work before giving it out.** `elsewhere.py` finds the branch where it may wait already.
7. **Prove the measure first.** `drawn` counted only after a view from close by gave 1, the counters only after a run
   with them had the same positions as one without.

## Layer 1: inventory

Host tools that need the packages take the expanded levels and the chapter table (`me_chapter_table.py`).

    pc_classes.py          functions that the executable runs by itself, class by class     hidden.tsv
    chapter_classes.py     objects of each class per chapter                                classes.tsv
    me_gaps                classes a chapter can create, natives without a handler          gaps.tsv
    pc_states.py           state of each hidden function from the fields and events it uses states.tsv
    places.py              level, position and nearest checkpoint of chosen objects         places.tsv
    rank.py                topics.tsv joined with all of these                              ranked.tsv, ranked.md
    cases.py               places of the topics that stop the player or change the play     cases.md
    elsewhere.py           branches that have a name the base lacks

`topics.tsv` is the register: one line per difference that a player could notice, in the words of a player, with its
group (A stops the player or changes the play, B seen or heard all the time, C detail), state and basis (`run`, `both`,
`source`, `name`). Everything reachable that no topic claims goes to `unjudged.tsv`. `native_gaps.py` lists the missing
ticks and moves and compares them with the table in `src/core/me_native_gaps.cpp`.

## Layer 3: what the PC runs

`pc_call_list.py` writes the table entries to count and the recorder counts them (`ORACLE_CALLS`). `pc_calls.py` joins
the counts with our state: `red` called and lacking, `compare` called and named, `unread` called and never read, `grey`
not reached in these runs, which is not "useless". `pc_when.py` tells at which starts chosen functions run.

`census.py` records every actor near a player who stands still at a checkpoint: place, rotation, speed, animation,
state, target, hidden, drawn. The game has a fixed time step, so two runs of one start give the same table.

The first states come from `pc_states.py`. From then on the table of needs holds them (docs/GATES.md).

A recording counts only with its manifest (`<name>.manifest.json`): program, films played, sound on, PhysX on and
proved by a view that the switch changes, rate, hash of the table. Without it a scene that equals the recording is
grey, `pc-refused`. `tools/pc_oracle/record_needed.py` makes every recording that the gates need in one command.

## Layer 4: what the PC shows

`views.py` takes the views of a recorded session. At each view it lists the components that the renderer drew and the
volumes around the player, holds the time, and takes a picture with everything and one without each effect. Two pictures
with everything give the noise. The draw calls that disappear with an effect are its cost.

## When a player finds something anyway

1. Which layer should have caught it, and why did it not?
2. Repair that layer. It must be red on the old build.
3. Run it on all chapters and list the brothers of the fault.
4. Add the fault to the tests of `tests/test_difference_finder.py`, and the output of the old build to the kept faults
   (docs/GATES.md).
