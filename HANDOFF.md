# HANDOFF — Breakbones: Hall of Meat

**Last updated: 2026-12-12.** Repo `mhvnsnt/Breakbones-hall-of-meat` (PUBLIC), main head `a1acad8` (upgraded build + BASE_MAP landed). Read `BASE_MAP.md` and `BUILD_REPORT.md` next.

## NO NERD QUESTIONS — HANDLE IT (boss's order, 2026-12-12)
Never talk to the boss about PRs/merges/branches/main or hosting/build plumbing. Decide it ourselves the best industry-standard way, do it, report only the plain-words result (playable phone link, what changed in the game). Technical either/ors that top commercial practice answers are ours, not his. Only real game decisions go to him: what leads, look/feel, characters, spots, modes, money.

## What the game is
Free-flow physics stunt sandbox: skate host layer + Hall of Meat crash layer (13 bail poses, flips, grabs, X-ray injury scoring, hospital bill), parkour on foot, vehicle bail/windshield ejection. Real GLB characters with full per-bone ragdoll driving: Laura Matsuda, Karlach. Modes: Skateboard / On Foot / Vehicle; Bikes to build (below).

## Boss's locked calls (2026-12-12)
1. **All realism routes mixed: Lyra first, then FiveM and the rest added on top.** Lyra build lives on the boss's PC (Unreal is tens of GB; this VM cannot host it); this machine preps engine-free packages (FBX, pose/scoring data, spot specs).
2. **Spot order: 1) parkour rooftops, 2) skate plaza, 3) vehicle highway** — each top-level industry standard.
3. **Characters: Laura + Karlach to start + creation-suite/customization slot**; more added as we go. (Day of the Dead Baker banned/removed by boss order 2026-12-14 — never re-add.)
4. **Bikes: build now on our own physics, industry-standard way — do not wait for RustRepublic.**
5. **Playable on his phone in the web browser** via an internet link (GitHub Pages). No app store / APK unless he asks.

## State
- DONE: workshop docs, upgraded web build (proven on screen 2026-12-04), BASE_MAP, law pack — all in repo. Nothing held hostage on disk.
- IN FLIGHT: phone-playable hosting (Pages), Lyra prep packages, bike mode on own physics, parkour-rooftops-first spot work.
- Housekeeping we handle ourselves (never ask the boss): old docs PRs #1/#2 (merge #1 sourcing rule if clean; close #2 as superseded by merged pull-in-first law), CI + no-deletion guard, README, checksum manifest, peer-conflict fix.

## Standing rules
Pull-in-first; right-first-time; no footnote confessions; add-only; browser-route repo writes; run real gates before claiming; proof on screen (video for motion); originals read-only, work on copies; $0 checkouts fine, real spend needs his OK.
