# Agent workflow

## Orientation

1. Read `README.md`, `PROJECT_STATE.md`, `ROADMAP.md`, and the relevant focused
   document.
2. Run `git status --short` and preserve unrelated work.
3. Run `skate3-anim --json doctor`.
4. Use explicit paths or an ignored local config.
5. Keep every generated game-derived artifact outside Git.

## Animation change loop

1. List the exact source clips with `clips`.
2. Export every graph leaf needed by the trick.
3. Duplicate actions before editing; retain source action names for reference.
4. Use an identity round trip as the first control.
5. For board edits, compare:
   - untouched export;
   - body-only edit;
   - board unchanged through the restricted path;
   - intended board edit with foot-target compensation.
6. Encode to a minimal native-VBR bank.
7. Inspect the receipt and verify output clips with `clips`.
8. Use `install --dry-run`, then stage a loose bank and fixture.
9. Build and launch through the harness with the exact fixture.
10. Verify load, bind, stream-evaluation, and action telemetry.
11. Ask the user for the fast final in-game visual check.
12. Record the accepted hash and result without committing the asset.

## Evidence standard

Boot success is not animation correctness. Bank loading is not skeletal
correctness. A harness observation is not HUD correctness. State the narrow
claim supported by each detector and keep disproven experiments documented.

## Safe publication

Run the unit tests and public-tree audit. Inspect `git diff --cached` and
`git status`. Check submodule URLs. Confirm no generated asset is staged. Do
not rewrite or discard local history to make the tree look clean.
