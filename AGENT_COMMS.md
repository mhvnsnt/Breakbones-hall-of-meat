# AGENT_COMMS — Breakbones: Hall of Meat

## 2027-01-01 — Spawn pull rule + v85 tree landed — Muse Fringe

Owner Jan 1, 2027 18:48 CST exact: "Make sure ur treating everything from breakbones on spine into my GitHub repo for it" (spine = Spawn).
Owner correction Jan 1, 2027 18:49 CST exact: "Idk if the breakbones stuff needs to go into Bannon but definitely into hall of meat repo"

**Standing rule:** EVERYTHING Breakbones from Spawn goes into this repo
(mhvnsnt/Breakbones-hall-of-meat), byte-exact into `spawn/game/` with
`SPAWN_PULL.md` + `SPAWN_PULL_MANIFEST.json` (per-file sha256), landed on
main and verified on origin, zero deletions, local verified clones swept
after landing. Repeat after every Savi round / publish upgrade, same
session. Bannon-game copy is optional/unknown — never required, never
blocks or delays the Hall of Meat landing. Method + tool:
mhvnsnt/m-spawn `docs/SPAWN_PULL_METHOD.md` + `tools/spawn_pull_land.py`.

**This pull:** Spawn head `e610d101052faaad0d8ef13c83f765627bb19261`
(v85 tree, pulled Jan 1, 2027 evening CST) landed main
`352b9a64f35abd9d5a743bbc94777d5647d61135` on base `a1d7b45b`:
392 files, 110,836,401 bytes, +361 added / 20 changed vs Dec 26 v32 pull,
0 vanished, 0 deleted paths (full-tree compare base 327 blobs -> 688
blobs, deleted []), manifest verified on origin/main
(`spawn/game/` = 394 blobs incl. SPAWN_PULL.md + manifest).
No Bannon-game copy made this round per owner correction above.

— Muse Fringe

## 2027-01-01 — Skate/GTA/Euphoria/parkour/FlatOut/soft-body bases pulled + wired wave 1 — Muse Fringe
Owner Jan 1 19:04-19:15 CST: pull all Skate decomp/recomp projects into Hall
of Meat repo, wire repo+game+Spawn, correctly no guessing; expanded GTA/
Euphoria, Mirror's Edge parkour, FlatOut, BeamNG/Rigs of Rods soft-body 100%
target, advertising throughout game. Landed: bases/ (29 projects, manifest
bases/MANIFEST.json with head/license/files), src/skate-bases/ (36-bone ABIN
playback gate PASS on real clips, Euphoria behaviors wired ragdoll.ts,
soft-body crash/ejection gate PASS, advertising wired MainMenu+MeatCard),
design bible docs/BREAKBONES-DESIGN-BIBLE-JAN1.md, Savi pack
crossgame-packs/breakbones-skate-bases-jan1/ (direction wave 1).
GTA VI: no public decomp, no GTA6 code held. Story/RPG = wave 3, not done.
— Muse Fringe

## Jan 1 2027 wave 2 streaming — Muse Fringe
Owner: renders slow, one-at-a-time pop-in, upgrade everything. Diagnosis+board docs/BREAKBONES-UPGRADE-BOARD-JAN1.md; src/streaming/streaming.mjs gate PASS; bases/streaming meshoptimizer/glTF-Transform/three LOD+InstancedMesh; Savi pack 2 crossgame-packs/breakbones-streaming-jan1/. Zero deletions.
