# Tekken 7 moves census + Pantera throw gate (Dec 21, 2026)

Item 3 of the owner 7-item 100% list, game side. Owner Steam TEKKEN 7
ownership verified Dec 20-21 (app 389730). No pirated downloads, no
sign-in homework in this lane; held material + legit community routes only.
Nothing is claimed pulled that is not verified in a repo below.

Audited main: `e0034a1fd199b5ed8465845a8ee6f23ef3e70b42`
(task named 31375f7; main had moved by the PR #1934 merge).

## Denominator (proof-based)

- Overlay + reconciliation scope: **45 fighters / 6,909 moves**
  (36 overlay fighters / 5,392 moves + 9 reconciliation fighters /
  1,517 moves, `game/assets/movesets/t7/INDEX.json`).
- Frame-data character dirs in repo: **50**
  (`teardown/community/tekken7/framedata/rbnorway/csv/`).
- Missing/stub in overlay, named in repo: anna, armor-king, julia, lei,
  marduk, kuma (0-move stub).
- Held banks: 57 character rotsm banks + common.arc in
  mhvnsnt/game-reverse-engineering; kin/common/dnc banks in cape-jones;
  `tools/anim/` 109 entries (T7 decoder suite) in this repo.

## Wired-working evidence

- **42/45 fighters (93.3%, fighter-level)** play real T7 per-move clips
  (`game/assets/anim/t7/INDEX.json`, status 2026-12-14, t3anims.js
  T7_MOVES). Move-level working % is **not claimed**: no current
  per-move playtest census exists in the repo.
- Pantera throw parity **78/78 PASS** on the live build, Dec 4
  (`BOARD.md`).
- Clip-map pool (Nov 6): 547/781 clip-resolved, 234 unmapped.

## Pantera (King base) grapples

- Graph: 2,787 moves total, 1,196 reachable
  (`game/assets/anim/t7/king/graph.coverage.json`).
- Throws: 25 inputs, 106 situations (front/back/left/right 23 each,
  air 10, front-crouch 4), 80 escapes, 42 chain parents / 74 chain
  links, **86 unique motion/receiver pairs**, 267 clips in pairs.json.
- Contacts gate covers only **16/86** unique pairs; 70 pairs have no
  contacts.json entry. That is the next grapple job, exact list from
  `tools/anim/t7_pantera_throw_gate.py`.
- 8 skipped rows are item/downed variants, recorded in pairs.json.

## Fixed in this landing

`game/assets/anim/t7/king/throws/index.json` listed only **10 of 267**
throw clips. Regenerated from pairs.json: **267/267** listed, previous
10 entries preserved verbatim under `legacy_entries`, no owner material
deleted. New gate `tools/anim/t7_pantera_throw_gate.py` fails if the
index goes stale again or a motion/receiver pair is swapped/mislabeled
(_n attacker motion / _y receiver) or references a missing clip.

## Proof

`proof/tekken7-pantera-throws-dec21/`:

- `pantera-tekken7-throws-proof.mp4` — named paired throws on the held
  Pantera model (gold thrower, blue receiver = same held model tinted):
  front 1+3 Kg_FLnage00, front 2+4 Kg_FRnage00, left 1+3 Kg_Lnage,
  back 1+3 Kg_BLnage. Rendered from the repo throw clips
  (rotsm_574/575, 578/579, 588/589, 592/593) by world-delta transfer
  onto the held Pantera GLB; this is clip proof, not a live-game capture.
  In-game parity is the t7-fighter-parity CI job this PR triggers by
  touching `throws/`.
- `gate.json` — per move: thrower facing dot to receiver at frame 0
  (front 0.87/0.984, left 1.0, back 0.984; receiver front 0.886/1.0,
  left side-on 0.0, back -1.0 = back to thrower, correct), min
  hand-to-receiver contact gap 0.050-0.060 m, 21 bones, quat norm
  error <= 1e-6. No backwards/twisted/mislabeled pairing in these four.
- `census.json` — machine-readable census above.
- `pantera-tekken7-throws-contact-sheet.png` — stills sheet.

## Item 3 % and next action

**93.3% fighter-level** (42/45), move-level % unclaimed until a
per-move playtest census exists. Next exact: (1) t7-fighter-parity
pantera green on this PR, (2) extend contacts.json 16 -> 86 pairs,
(3) per-move census for the 3 unwired fighters + 5 missing/stub
overlays, in that order.
