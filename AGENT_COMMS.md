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

## Jan 1 2027 Unreal/engine route — Muse Fringe
Owner 19:43 CST: Happy Wheels/crash dummy/FlatOut physics, engine down,
Unreal actually into Breakbones, owner Epic access, most recent version,
Blender, highest level, research not guessing. Landed
docs/BREAKBONES-UNREAL-ENGINE-JAN1.md: UE 5.9 (Dec 10 2026) current, UE6
EA end 2027; royalty 5% only above first $1M lifetime gross per product,
EGS revenue royalty-free, 3.5% Launch Everywhere, no seats for games;
Dec 10 2026 EULA allows 5.9+ source sharing with EULA included; GPL bases
study-only for Unreal project, rebuild clean in Chaos; HTML5 removed
4.24, 5.9 web WASM/WebGPU Experimental pilot only; route Spawn public
money now + Unreal native flagship, shared design/score/physics data,
M1 dummy drop proof first. Holdings exact: Dec 25 UE5.9 41.41GB pieces
plan pending not done, Dec 26 token failed none created, this VM 7.8GiB
RAM no GPU cannot run editor, engine never in repo/on this disk, GPU
build machine is first gate. Zero deletions.
— Muse Fringe

## Jan 1 2027 snowball testable method all games — Muse Fringe
Owner 19:44 CST: snowball working all games, testable method especially
wrestling/fighting/combat, Muse keeps getting models/physics/combat/
animations/IK/paired wrong. Landed docs/SNOWBALL-TESTABLE-METHOD-JAN1.md:
diagnosis Breakbones loop vs paired-contact failures (Bannon dock/yaw
Dec 25, Western 19/84 gate-proven Dec 27), industry research (paired
unit, frame data/hitbox overlay, footskate <21mm perceptible, golden
replay), method one locked unit, contact gate numbers (hand median
<=30mm, penetration 0 frames >10mm, facing dot 1.0+-0.05, foot slide
<=10mm), 1min film, verdict lock, publish+pull back, copy plan
Bannon/Western/XXXSL/Cape, proposed AGENTS.md entry in doc. Zero deletions.
— Muse Fringe

## Jan 1 2027 competitive scoreboards achievements ranking — Muse Fringe
Owner 19:39-19:40 CST: make moments, upgrade score higher possible,
competitive scoreboards online+offline every mission/mode/arena/vehicle/
thing you can get on/style/parkour, achievements, ranking, plus overall
umbrella highest score all arenas+modes with entry displaying arena/mode/
mission/vehicle/style. Landed docs/BREAKBONES-COMPETITIVE-JAN1.md,
src/competitive/competitive.mjs + gate PASS 38 checks (windshield run
441700, mega run 2788000, multiplier cap 10, bill uncapped), bases/
competitive actual files Nakama leaderboard core+rank cache, Nakama JS
client test, FalseSkill Glicko-2, all Apache-2.0 licenses preserved,
OpenMatch registry only. Honest comparison in doc: no exact game like
Breakbones found, pieces in Skate Hall of Meat, PAIN, Turbo Dismount,
FlatOut, Happy Wheels, BeamNG mods, Stuntman, People Playground, GTA,
combination unique. Savi pack crossgame-packs/breakbones-competitive-jan1.
Online server + Spawn boards screen are next waves, named plain. Zero
deletions.
— Muse Fringe

## Jan 1 2027 physics/medical wave — Muse Fringe
Owner 19:42 CST: real physics/medical/anatomy, gravity+non-gravity,
moon mission, velocity scientific, pull/wire decomps+repos, do research
not halfway. Landed: 11 bases (Jolt/Rapier/Box2D/MuJoCo/Bullet/PhysX/
Chrono/SOFA/OpenSim/FEBio/BioGears) pruned source bases/physics+medical,
manifest appended; src/physics-medical/physicsMedical.mjs wired core
(gravity presets, fall/jump/launch/drag/terminal, KE/impact-g, 13-bone
anatomy ICD-10 fracture thresholds+bill ranges, joint dislocation,
organ lines, windshield ejection, moon mission) gate PASS numbers in
docs/BREAKBONES-PHYSICS-MEDICAL-JAN1.md; Savi pack
crossgame-packs/breakbones-physics-medical-jan1/. Zero deletions.
Gaps: Spawn wiring via Savi pack not yet public; FEBio/SOFA/OpenSim/
BioGears offline calibration not web runtime; Drake/ArtiSynth/
Principia/Basilisk registered not vendored; closed Euphoria/BeamNG/
GTA/Skate/FlatOut/KSP/SpaceEngine registry only, SMPL-X non-commercial.

## Jan 1 2027 physics/medical wave — Muse Fringe
Owner 19:42 CST: real physics/medical/anatomy, gravity+non-gravity,
moon mission, velocity scientific, pull/wire decomps+repos, do research
not halfway. Landed: 11 bases (Jolt/Rapier/Box2D/MuJoCo/Bullet/PhysX/
Chrono/SOFA/OpenSim/FEBio/BioGears) pruned source bases/physics+medical,
manifest appended; src/physics-medical/physicsMedical.mjs wired core
(gravity presets, fall/jump/launch/drag/terminal, KE/impact-g, 13-bone
anatomy ICD-10 fracture thresholds+bill ranges, joint dislocation,
organ lines, windshield ejection, moon mission) gate PASS numbers in
docs/BREAKBONES-PHYSICS-MEDICAL-JAN1.md; Savi pack
crossgame-packs/breakbones-physics-medical-jan1/. Zero deletions.
Gaps: Spawn wiring via Savi pack not yet public; FEBio/SOFA/OpenSim/
BioGears offline calibration not web runtime; Drake/ArtiSynth/
Principia/Basilisk registered not vendored; closed Euphoria/BeamNG/
GTA/Skate/FlatOut/KSP/SpaceEngine registry only, SMPL-X non-commercial.

## Jan 1 2027 Spawn pull v125 live — Muse Fringe
Repeat Spawn pull after Savi rounds, byte-exact into spawn/game/:
v125 live public, 5 plays, 3 players, achievements and boards in,
selling offer shown not clicked. Spawn head
2ff295652a0471f1ea60a97ddfb25c025280c418, 422 files, 110,950,691
bytes, per-file sha256 in spawn/game/SPAWN_PULL_MANIFEST.json.
Landed main 4835ec0334b18d0814325c03b1d2ea34ed6e2967 on base
f9bce2ef, verified origin/main head and manifest read-back, zero
mismatches. Vs Jan 1 v85 pull (392 files, spawn head e610d101):
30 added, 23 changed, 369 unchanged, 0 vanished, zero deletions
(commit 30 added + 25 modified incl. SPAWN_PULL.md/manifest).
Method mhvnsnt/m-spawn docs/SPAWN_PULL_METHOD.md +
tools/spawn_pull_land.py. m-spawn SPAWN_GAMES.md index updated.
Local clone swept after verification.
— Muse Fringe

## Jan 1 2027 characters/clothing audit + env bases — Muse Fringe
Owner 20:07 CST 13 jersey/characters saved/customization/environment
GTA6-level look. Audit: 3 characters saved (Spawn Rider #13 kit.json
+ you.yml, Laura Matsuda GLB, Karlach GLB), clothing saved never
delete, registry docs/CHARACTERS-CLOTHING-REGISTRY-JAN1.md.
Bases pulled CC0: MPFB2/MakeHuman assets base.obj+rigs (GPL code
not vendored), ambientCG Asphalt010+Concrete034 PBR 1K.
Kenney City Kit CC0 registry route, Quaternius skipped pending
owner Breakbones call (XXXSL statue ban). Customization schema
src/customization/ gate PASS 9. Savi pack
crossgame-packs/breakbones-characters-env-jan1/.
— Muse Fringe

## Jan 1 2027 custom character creator — Muse Fringe
Owner 20:15 CST Spawn Rider #13 main character, custom character
story mode multiple customs WWE 2K style, decomps high standard
GTA6 levels. Main #13 locked slot 0 story default never deleted.
Pulled MakeHuman CC0 morph targets actual files
bases/character-creator/ 26 files 2,677,710 B upstream a8bc2d54,
assets CC0, code AGPL not vendored. Wired src/creator/ 20 custom
slots, 8 body + 6 face morphs to vendored targets, 12 clothing
layers, story select, gate PASS 56. Doc
docs/BREAKBONES-CREATOR-JAN1.md, pack
crossgame-packs/breakbones-creator-jan1/. Zero deletions.
— Muse Fringe

## Jan 1 2027 story custom lead — Muse Fringe
Owner 20:17 CST story follows custom character Skate + WWE 2K MyRISE way, Spawn Rider #13 main/default mentor/rival. Design docs/BREAKBONES-STORY-JAN1.md 7 chapters/21 missions/7 choices/5 endings, bill debt career, respect/heat rivalry, free roam missions, RPG stats. Code src/story/ gate PASS 48. Pack crossgame-packs/breakbones-story-jan1/. Zero deletions.
— Muse Fringe

## Jan 1 2027 stats trees + combat — Muse Fringe
Owner 20:19 CST Skyrim stat trees sports/vehicles/canon, combat GTA/
wrestling, skateboard hit, scooter/bike/motorcycle kick, car door hit,
kick door out no door. 8 trees/40 perks use-based 15-100, perk points,
Legendary reset, 10 combat moves frame data paired gate snowball numbers.
Code src/stats-combat/ gate PASS 34. Bases MIT actual files
bases/stats-combat/ SkillTreeOSS 3d57c74f + HoloArena 79731236, manifest
appended. Doc docs/BREAKBONES-STATS-COMBAT-JAN1.md, pack
crossgame-packs/breakbones-stats-combat-jan1/. Zero deletions.
— Muse Fringe

## Jan 1 2027 photo/Euphoria/quality — Muse Fringe
Owner 20:23 CST GTA6 photo mode/decomps/6M/FiveM/Euphoria/quality. Honest: no GTA6 decomp/code held, public guides only. Pulled MIT FiveM Euphoria + Godot photo mode bases actual files, wired src/photo-euphoria gate PASS 13, doc + Savi pack crossgame-packs/breakbones-photo-euphoria-jan1/. Zero deletions.

## Jan 1 2027 Spawn pull v150 — Muse Fringe
Repeat pull after Savi rounds (shop/characters/creator/story/stats-combat/photo-Euphoria): Breakbones-hall-of-meat main c837dd4436bd0b840dcb561c4996ce2fb9fae02e, spawn/game/ 438 files, 111,063,117 bytes, spawn head 82f0acc9aa809376a14a49f34a08fc51837d6a24. Vs v125 pull (422 files, spawn head 2ff29565): +16 added, 13 changed, 409 unchanged, 0 vanished. Commit statuses 16 added + 15 modified (13 game + SPAWN_PULL.md + manifest), zero deletions. Manifest read back from origin at landed commit, all 438 sha256/byte counts match clone. Method mhvnsnt/m-spawn docs/SPAWN_PULL_METHOD.md + tools/spawn_pull_land.py. Local clone swept after verification.
— Muse Fringe

## Jan 1 2027 locomotion/body/door — Muse Fringe
Owner 20:34 CST walking physics body/anatomy whiff/reaction GTA
simulation, convertible top bail keep, door button side exit/get in-out.
Wired src/locomotion gate PASS 23 gaits/facing/foot IK/whiff/reaction/
door sequences jack/rollOut/kickDoorOut. Bases MIT actual files
bases/locomotion ecctrl e2cab804 + three CCDIK ef8cc643, manifest 47.
Doc docs/BREAKBONES-LOCOMOTION-JAN1.md, pack
crossgame-packs/breakbones-locomotion-jan1/. Zero deletions.

## Jan 1 2027 Spawn pull v158 — Muse Fringe
Owner approved Jan 1 21:10 CST copying v158 Spawn clone into GitHub repo despite execution-risk flag. v158 live public walk/whiff/reaction/door bail, 7 plays at publish check. Pull landed Breakbones-hall-of-meat main 04cf5cd37b5aa63d55de6be54b259628b8e924b1 on base 0ed0ace7, spawn/game/ 440 files, 111,081,709 bytes, spawn head 34884400603ddd7ed70050376f6620dfe33d2b92. Vs v150 pull (438 files, spawn head 82f0acc9): +2 added (foot.js, locomotion.js), 5 game changed (design.md, follow.js, gear.js, rise.js, walk.js), 433 unchanged, 0 vanished. Commit statuses 2 added + 7 modified (5 game + SPAWN_PULL.md + manifest), zero deletions. Manifest read back from origin at landed commit, all 440 sha256/byte counts match clone, zero mismatches. Method mhvnsnt/m-spawn docs/SPAWN_PULL_METHOD.md + tools/spawn_pull_land.py. Local clone swept after verification.
— Muse Fringe

## Jan 1 2027 next wave occupied jack/paired/IK/ch2/rendering — Muse Fringe
Owner keep working. Audit v158 spawn/game exact gaps: occupied jack
unreachable (no driver, occupied never passed), GRAB/THROW pair test
locked, foot/hand IK targets with no solver, ch2 generic bill completes
missions[0], city fake frustum plane/LOD origin/instancing unused/no
unload. Bases MIT actual files bases/next-wave THREE.IK cdd3650 +
IK-threejs 7898f4a, Envi-Carjack no license registry only. Wired
src/next-wave gate PASS 31 occupied jack/paired throw audit/contact
IK/ch2 sponsor effects/rendering 62->3 draw calls. Doc
docs/BREAKBONES-NEXT-WAVE-JAN1.md, pack
crossgame-packs/breakbones-next-wave-jan1/. Zero deletions.
— Muse Fringe

## Jan 1 2027 Spawn pull v167 — Muse Fringe
Owner approved Jan 1 22:15 CST copying v167 Spawn clone into GitHub repo despite execution-risk flag (all future Breakbones pulls approved same time, stop asking every publish). v167 live public occupied jack/paired throw/story ch2/rendering, 10 plays, 5 players, wallet 0 spoins at publish check. Pull landed Breakbones-hall-of-meat main 2acee9c0820727b367faf831fdd75b02f8c40007 on base 641904b3, spawn/game/ 442 files, 111,104,941 bytes, spawn head e781fa1a20bf1428d1df5522d4f0e38c85ac76ef (exact v167 head; Spawn had one later architecture edit 42a9033 after publish, not included). Vs v158 pull (440 files, spawn head 3488440): +2 added (contactRig.js, nextWave.js), 8 game changed (architecture.txt, city.js, design.md, follow.js, foot.js, rise.js, shutter.js, walk.js), 432 unchanged, 0 vanished. Commit statuses 2 added + 10 modified (8 game + SPAWN_PULL.md + manifest), zero deletions. Manifest read back from origin at landed commit, all 442 sha256/byte counts match clone, zero mismatches. Method mhvnsnt/m-spawn docs/SPAWN_PULL_METHOD.md + tools/spawn_pull_land.py. Local clone swept after verification.
— Muse Fringe

## Jan 1 2027 v167 upgrade wave — Muse Fringe
Owner 22:20 CST keep upgrading decomps/physics/quality. Audited v167 partials exact in spawn/game, wired src/upgrade-v167 gate PASS 18: moving jack relative-speed/window shards+laceration/counter hit test/ranked throw injury/rendered IK measurement/ch2 collision venues/true instancing 72 towers to 6 draws. Bases cannon-es/three-mesh-bvh/three MIT actual files bases/upgrade-v167, manifest 52 projects. Doc docs/BREAKBONES-UPGRADE-V167-JAN1.md, Savi pack crossgame-packs/breakbones-upgrade-v167-jan1. Spawn film/publish next, zero deletions.
— Muse Fringe

## Jan 1 2027 open world/missions/menus — Muse Fringe
Owner 22:22 CST different areas/missions go-to-marker Skate/GTA,
open-world mission decomps wired, RPG/story/customization real menus
previews no obscure/terminal/text dump retail. Audit v167: 8 route
names one corridor same level, story text list, studio/team opaque
panels covering rider, no map/markers/blips/fast travel. Wired
src/open-world gate PASS 32: Bannon City 9 districts, 21 mission
markers 8 districts, 27 side activities, Dijkstra travel, visited
fast travel, radar blips, MENU_RULES validateMenuLayout retail gate.
Bases MIT actual files bases/open-world three-pathfinding b55cd7e8 +
yuka 10591304, manifest 54 projects. Doc
docs/BREAKBONES-OPEN-WORLD-JAN1.md, pack
crossgame-packs/breakbones-open-world-jan1/. Zero deletions.
— Muse Fringe

## Jan 1 2027 bullet time / Focus — Muse Fringe
Owner 22:27 CST bullet time Mighty Bean/Max Payne/Dead to Rights/GTA
focus bail/sports before/during bail running activities. Research:
Mighty Bean most likely Killer Bean Bean Time/Dramatic Points, no
literal Mighty Bean bullet-time game found. Wired src/bullet-time
gate PASS 30: contexts run/parkour/ride/drive/beforeBail/duringBail/
air/combat/photo, meter100 min15 drain6s passive90s bail dive10,
world 0.35->0.18 efficiency, camera/audio, sports refill, style+25%
bill never inflated airtime sim time. Bases MIT actual files
bases/bullet-time three Clock + tweenjs, manifest 56 projects.
Doc docs/BREAKBONES-BULLET-TIME-JAN1.md, pack
crossgame-packs/breakbones-bullet-time-jan1/. Zero deletions.
— Muse Fringe

## Jan 1 2027 bullet-time decomp pull — Muse Fringe
Owner 22:30 CST: get decomps Killer Bean/Max Payne/Dead to Rights/GTA focus, pull files, wire in. Vendored MIT actual files bases/bullet-time-decomp/ (GTAIV BulletTime/KillCam cb5f6ca1, MaxPayne Modernization e3a6b626, max-payne-recomp d1821bfc, killerbean_nx 1c9cdaea loader no game code, DeadToRightsR-Recomp 25b9960f focus offsets), registry README for retail/no-license (registry only, no retail bytes). Wired src/bullet-time/bulletTimeDecomp.mjs gate PASS 23: SOURCE_VALUES exact, GTA IV ramp 0.15/linger 0.35/out 0.30, Killer Bean perfect evade +10, Max Payne audio 1.0->0.92 step 0.0125/30ms, kill-cam scrub 0.05-0.5. Doc docs/BREAKBONES-BULLET-TIME-DECOMP-JAN1.md, pack crossgame-packs/breakbones-bullet-time-decomp-jan1/ sha256 390cf5f8. Manifest 56->61 projects. Spawn film/publish via Savi owed. Zero deletions.

## Jan 1 2027 Spawn pull v188 — Muse Fringe
Owner approved all future Breakbones Spawn pulls Jan 1 22:15 CST despite execution-risk flag. Pull landed Breakbones-hall-of-meat main 6598a66f102a91176cb6ad11c8251e3f3b448061 on base 8cb7aab0, spawn/game/ 452 files, 111,153,386 bytes, spawn head b3a04ff74fbba54cd197a21fe48d6ff91166a708. Vs v167 pull (442 files, spawn head e781fa1a): +10 added (atlas.js, beacon.js, borough.js, bulletTime.js, focus.js, meter.js, openWorld.js, spots.js, tourCity.js, upgradeV167.js), 18 game changed (anatomy.js, architecture.txt, city.js, crack.js, design.md, follow.js, foot.js, haze.js, league.js, medic.js, reflex.js, rise.js, shop.js, studio.js, team.js, tower.js, walk.js, world.yml), 424 unchanged, 0 vanished. Commit statuses 10 added + 20 modified (18 game + SPAWN_PULL.md + manifest), zero deletions. Manifest read back from origin at landed commit, all 452 sha256/byte counts match clone, zero mismatches. Method mhvnsnt/m-spawn docs/SPAWN_PULL_METHOD.md + tools/spawn_pull_land.py. Local clone swept after verification.
— Muse Fringe

## Jan 1 2027 Spawn pull v189 — Muse Fringe
Owner approved all future Breakbones Spawn pulls Jan 1 22:15 CST despite execution-risk flag. Pull landed Breakbones-hall-of-meat main 92de6ff36dae7d8e102a41f8a00e126c35100dd0 on base fb41cbc0, spawn/game/ 453 files, 111,163,176 bytes, spawn head 00a5667958d9bcc463582b1dc8b53f531e273514. Vs v188 pull (452 files, spawn head b3a04ff7): +1 added (bulletTimeDecomp.js), 10 game changed (crack.js, design.md, director.js, focus.js, follow.js, haze.js, league.js, shutter.js, studio.js, walk.js), 442 unchanged, 0 vanished. Commit statuses 1 added + 12 modified (10 game + SPAWN_PULL.md + manifest), zero deletions. Manifest read back from origin at landed commit, all 453 sha256/byte counts match clone, zero mismatches. Method mhvnsnt/m-spawn docs/SPAWN_PULL_METHOD.md + tools/spawn_pull_land.py. Local clone swept after verification.
— Muse Fringe

## Jan 1 2027 poses/taunts GTA Skate Hall of Meat — Muse Fringe
Owner 22:43 CST GTA5/6 Skate/Hall of Meat everything Euphoria ragdoll/whiff/
air reactions unless holding pose/taunt, stick poses loadout swap, 50-100
poses IK Superman/clothesline/lariat/dropkick, taunts GTA/Fortnite/WWE.
Audit v189 poses.js 14 stunt clips no loadout. Sources: Skate HoM stick
Up Cannonball/Down Spread Eagle/Left Torpedo/Right Judo Kick exact;
GTA V NaturalMotion 83 helpers vendored Zlib bases/poses-taunts/
scripthookvdotnet; GTA VI VIper Highfall GPL registry-only thresholds
3.5m/-9.0m/s T304 + hidden NM tasks, Agii's Euphoria ARR registry-only,
no retail/GTA6 code held. Wired src/poses-taunts gate PASS 31: 100 poses,
40 taunts, 8 stick + 4 dpad loadout swap no dupes, IK targets in reach,
aero terminal/drag spread brakes torpedo dives, pose/taunt overrides
HighFall flail, style only bill never inflated. Doc
docs/BREAKBONES-POSES-TAUNTS-JAN1.md, pack
crossgame-packs/breakbones-poses-taunts-jan1/ zip sha256 7346acb4.
Manifest 61->62 projects. Spawn film/publish via Savi owed. Zero deletions.
— Muse Fringe

## Jan 1 2027 mobile controls/mount/planes/blast bill — Muse Fringe
Owner 22:48 CST mobile taunt controls D-pad->touch, Skate-translated buttons
jump/run, ONE mount button board/bike/pogo/car/etc, planes/helis maybe,
explosion shred vs survive + decapitation/limb bill undecided. Audit
MobileHUD joystick/pose/taunt exists, vehicle carousel not walk-up mount, no
aircraft/blast. Recommendation wired default OWNER_DECISION flips: survived
blast/amputation = bone bill ranked (leg $196k/arm $148k + prosthetic
cosmetic), shredded/head-off/nose-in = Totaled separate no ranked bill.
Blast CDC psi tiers <5 knocked/5 eardrum $8.5k/15 lung $96k/35 critical
$385k/55+ totaled, cube-root falloff, cover/confined modifiers. Mobile fixed
cluster MOUNT/BAIL 72dp JUMP/RUN/FOCUS/TAUNT 56dp labels remap 7 contexts,
left stick move ground / 8-way pose airborne, taunt tap-last hold-radial
swipe D-pad slots. Unified mount 11 mountables prompt verb+name jack,
hold-moving bail, aircraft eject/parachute auto-equip min deploy 60m crash
energy/fire escape 5-6s. Vendored nipplejs MIT ea425b3e bases/mobile-mount,
manifest 62->63 projects. Wired src/mobile-mount gate PASS 32. Doc
docs/BREAKBONES-MOBILE-MOUNT-JAN1.md, pack
crossgame-packs/breakbones-mobile-mount-jan1/ zip sha256 52e042f1. Spawn
film/publish via Savi owed, owner ruling flip pending. Zero deletions.
— Muse Fringe

## Jan 1 2027 blast ruling update — Muse Fringe
Owner 22:57 CST: head off counts ranked, shredded pieces Totaled.
mobileMount OWNER_DECISION headSeveredCountsBill=true headBillDollars
250000, severOutcome('head') bone-bill ranked, blast tier4 shredded
Totaled unchanged. Gate PASS 32. Doc/direction/pack updated, zero deletions.
— Muse Fringe

## Jan 1 2027 physical damage visuals — Muse Fringe
Owner 22:58 CST bone through skin, head dent, wear/tear GTA6/VR;
ruling 22:57 head off ranked, shredded Totaled. Research GTA V ped
damage packs/decals + gore mods (wound size/drying/soak/3D head
deform/cap 15->150), Blade & Sorcery wound/dent decals +
dismemberment + gore toggles, GTA6 registry only no code held.
Vendored three.js DecalGeometry MIT 631b2cba bases/physical-damage,
manifest 63->64 projects. Wired src/physical-damage gate PASS 19:
16 regions tiers bruise/cut/swell/fracture/compound boneProtrusion/
crushed, head dentMorph $96k, sever stump amputation/head $250k
ranked, shred Totaled $0, limp/guard/grip impairment, clothing
wear persists repair $12/pt, decal pool 96 dry 240s, gore
full/reduced/off. Doc docs/BREAKBONES-PHYSICAL-DAMAGE-JAN1.md, pack
crossgame-packs/breakbones-physical-damage-jan1/ zip sha256
0db61fd7. Spawn film/publish via Savi owed.
Zero deletions.
— Muse Fringe

## Jan 1 2027 Spawn pull v207 — Muse Fringe
Owner all-future approval (Jan 1 22:15 CST) applied. Spawn head
ba4fc455b65a86002cb41fcab3375a2269e0cae1 landed spawn/game/ main
023289e8f615b09d85dfb761ee97d53e7e1b0625: 463 files, 111,228,224
bytes byte-exact, manifest sha256 read back origin 0 mismatches.
Vs v189 pull: +10 added, 11 changed, 442 unchanged, 0 vanished,
zero deletions. Local clone swept after verification.
— Muse Fringe

## Jan 1 2027 partials decomp completion — Muse Fringe
Owner 23:10 CST partials keep working main-game decomps. Wired
src/partials gate PASS 31: stick radial deadzone 0.12 8-way
hysteresis Skate cardinals exact release flail, grip IK two-bone
median<=30 worst<=60 (v188 sample fails), plane stall/cruise/gear/
eject/crash tiers, damage morph deformation, 20 individual digits,
sever clean piece stump cap, 9-district grid, plotted minimap
edge-clamp, venue AABB, renderer 72 towers 3 batches frustum/LOD
settings applied. Vendored three-gamepad-controls MIT 394fc585
bases/partials manifest 64->65 projects 18,240 files. GTA flight/
damage GPL registry only, no GTA VI code. Doc
docs/BREAKBONES-PARTIALS-JAN1.md pack
crossgame-packs/breakbones-partials-jan1/ zip sha256 6b812af6.
Spawn wiring/film via Savi owed. Zero deletions.
— Muse Fringe

## Jan 1 2027 Spawn pull v228 — Muse Fringe
Owner all-future approval (Jan 1 22:15 CST) applied. Spawn head
be06157098626013b9e6829ef3d16876ee7829a7 landed spawn/game/ main
bcc562377e45592c9f46a7fb579d588050312270: 469 files, 111,252,908
bytes byte-exact, manifest sha256 read back origin 0 mismatches.
Vs v207 pull: +6 added, 23 changed, 440 unchanged, 0 vanished,
zero deletions. Local clone swept after verification.
— Muse Fringe
