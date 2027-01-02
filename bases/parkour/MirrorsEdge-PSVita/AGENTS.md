# Working on this repository

Mirror's Edge (2008) on the PS Vita: our own implementation of the UE3 runtime, plus the offline
cookers. `docs/` holds one page per subsystem; start with `ME_SP01.md`, `MATINEE.md`,
`PERFORMANCE.md` and `DEPLOYMENT.md`.

## Rules

- No game data, capture or key in the repository, in CI, or sent to an outside service.
- The project is not clean-room. UE3 reference sources may be read to understand a behaviour.
  Never copy code from them.
- Correct means "same numbers as the PC game", compared by a program. A picture that looks right
  proves nothing. Record a sample on the PC, write the test, see it fail, then fix.
- Every bug that the owner finds becomes a check that would have caught it.
- Nothing merges into `main` before the owner has played the build and agreed. Merge commits, no squash.
- VitaUE3 holds the same engine. `python tools/repo_sync.py ../VitaUE3` must be green after a merge.
- Do not add map names or per-level cases to the runtime. Chapter data comes from the packages
  (`tools/me_chapter_table.py`).

## Building and testing

    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
    ninja -C build
    build/amr_unit_tests                 # public tests; cases that need game data say SKIP
    build/amr_unit_tests NAME            # one case

- Core edits change the normal AMB1, ACC and collision source revision. ALC images use their own keys.
  For private ME trials only, follow [the recook check](docs/engine/format-cooked-file-identity.md).
- Tests with game data are named in the environment (`ME_SP01_DATA`, `ME_FLIGHT_STAGE`...). A skipped
  parity test is not a green one.
- Console builds go through `tools/deploy` only (docs/DEPLOYMENT.md). Never copy files by hand:
  files without a receipt have already hidden a failed build once.
- One thread owns the console and the integration branch. The others hand over commits.
- Every console run records its frame times (`tools/frame_probe.py`). Compare them with the
  previous build on the same route, and give the number of passes.

## Checks to run before asking for a merge

| Check | Command |
| --- | --- |
| Needs, kept faults, checker and expectation apart | `tools/gate.py merge` (docs/GATES.md); merge only on exit code 0 |
| Tests of the gates | `tests/tool/test_gate_*.py`, `tests/tool/test_deploy.py` (on Linux) |
| Unit and retail tests | gates of `tools/deploy/release.py` |
| Simplified materials | `tools/cook_check/cook_check.py` |
| Native stores of an object reference are reported | `tools/reference_stores.py build` (also a unit case) |
| Everything the PC draws exists | `tools/presence_check/presence_check.py` |
| What the next chapters lack | `tools/me_campaign_gaps.py` |
