# Gates

`python tools/gate.py MODE --game games/<game>.json` is the one command for every gate. Exit code 0 is green, 1 is
red with a reason code for each kind of fault, 2 is an input error. Grey means not run, unknown or unproved: it is
printed and it is never green. The game file holds the names; the tool holds none.

| Mode | When | What it refuses |
| --- | --- | --- |
| `list` | before a build | nothing: it writes `expected.tsv`, what the build must prove |
| `commit` | after a build, called by `tools/deploy/release.py` | a planned case that is absent, skipped, partial or red; an old failure without an end date; a path that nobody declared |
| `needs` | every merge | a new `note_once(` or `stop(` text without a row, a state that falls, a row that disappears, one more `__vita__` conditional, a "not needed" that the PC contradicts, a new rule of our own under a PC address, a new native with neither address nor reason |
| `play`, `night` | each night | a fight that differs from the PC, a skip without its seek, a film that nobody watched to its end |
| `proofs` | each night and each merge | a check that stays green on the fault kept for it |
| `merge` | before every merge | `needs`, `proofs`, and a commit that changes a checker with what it expects |

The merge command, where REV is the commit that the branch goes on top of:

    python tools/gate.py merge --game games/mirrors-edge.json --data MirrorsEdge-Data --parent REV

## Table of needs

`MirrorsEdge-Data/needs/states.tsv` is the only table that a hand edits. It has one row for each thing that the game
asks of the engine. It holds names recovered from the executable, so it lives in a private git without a remote.
`joined.tsv` beside it is written by `needs`, worst first: what the PC calls most and we lack. Commit the table when
you change it, since the gate compares it with its last commit. `tools/gates/needs.py` lists the identities and states.

"Not needed" takes one of three reasons, and the program checks each: `empty-body`, `editor`, `stripped`. A function
that our recordings never call is grey, not exempt. `accepted` and `compared` need a proof: `compare:<scene>`,
`knock-out:<file>` or `owner:<date>`.

## Rules of our own

A function that names a PC address may only use the numbers and the game fields that the PC function uses. `needs`
refuses a new or changed function that uses others, until `MirrorsEdge-Data/needs/own-rules.tsv` has a row for its
present code: `harmless` with the reason, or `fault` when the function already differed before. A new native names its
PC address, or a row `native/<path>` says why it has none. What was there before is the stock: counted, not refused.

The check cannot see a PC test that we forgot. The column `read` says whether somebody read the PC function to its end;
a new function without `whole` stays grey. To see what differs, with the hash for the row:

    python MirrorsEdge-Data/needs/tools/own_rules.py TREE

`tools/gates/own_rules.py` gives the columns.

## Kept faults

`tests/fixtures/<name>/fixture.json` describes a sample and the switches that put a fault in it; the format is at the
top of `tools/gates/proofs.py`. Samples in the repository are made up. What a real broken build left names the game,
so it goes in `MirrorsEdge-Data/gates/fixtures/`. To add a check, add its fixture in the same format; the program
that judges can be any program.

A reader switch edits the output, so it proves the comparer only. A reason code is "unproved" until a saved failure
or a switch in the engine turns it red.

## Known failures

`tools/deploy/recipes/known-failures.tsv` has a first day, an end date and a reason for each case. Without an end date
an entry lasts seven days. A case that fails runs once more alone, and the gate prints both results: the second one
never turns it green. A case of the other game of this engine is named in the game file, with the data that it lacks
and the reason.

`tools/gates/accepted-commits.tsv` names the commits that changed a checker with what it expects and that a reviewer
read and accepted: the whole SHA and the reason. The gate prints them in grey. The rule stays the same for all others.
