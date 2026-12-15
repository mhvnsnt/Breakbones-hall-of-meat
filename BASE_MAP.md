# BASE MAP — what Breakbones is built on, piece by piece

**Repo:** `mhvnsnt/Breakbones-hall-of-meat` (PUBLIC) · **Written:** 2026-12-12, boss's order (base map into the work queue). Every piece is marked **PULL-AND-BUILD** (free/open/owned — code and files actually used), **STUDY** (commercial/closed — design and mechanics reimplemented in our own code, no files taken), or **TODO** (named, not yet landed).

## The shape of the build

Breakbones is a **layer on top of a skate host**: a skate base (riding, spots, session flow) with the Hall of Meat crash layer on top (bail poses, flips, X-ray injury scoring, hospital bill), plus parkour on foot and vehicle bails. Realism direction (boss, 2026-12-12): the web build is the playable proof; the realism/simulation rebuild routes are **Lyra/Unreal** and **FiveM** (§4) — boss's decision.

## 1. PULL-AND-BUILD — in the game today

| Piece | License | What it supplies |
|---|---|---|
| Waxline (skate game, boss's shelf) | MIT | Skate host patterns: push-stroke acceleration, carve model, ollie apex, spot/session flow — reimplemented, credited in BUILD_REPORT.md |
| godot-active-ragdoll (boss's shelf) | MIT | Active-ragdoll pattern: muscle tension (limp/stiff), knock-downs, get-ups |
| Boss's own model-wave GLBs | Boss's own exports | Characters: Laura Matsuda (200 joints), Karlach (180) + creation slot — full per-bone skeletal driving. Baker removed by boss order 2026-12-14, never re-add |
| Three.js + React 19 + Vite + Tailwind 4 | MIT | Web chassis |
| NOSHOT Parkour Controller (pulled 2026-12-04) | MIT, assets CC0 | Parkour movement brain: wallrun, slide, air control |
| Godot Advanced FPS Parkour Controller (pulled 2026-12-04) | MIT | State-machine parkour pattern for controlled → ragdoll → get-up |
| Jolt / Bullet / Box2D (boss's shelf) | MIT / zlib | Physics engines held for the realism rebuild |
| MakeHuman / MPFB | Exports CC0 | Body factory for future characters |
| CMU mocap + Mixamo + wh-mocap | Free | Human motion for falls/tumbles/get-ups |

## 2. STUDY — design reimplemented, no files taken

Skate 2/3 (Hall of Meat: bail poses Spread Eagle/Cannonball/Judo Kick/Torpedo, injury scoring), PAIN (launch-ragdoll injury scoring), Turbo Dismount (crash scoring, slow-mo), FlatOut/GTA (vehicle bail, windshield ejection), BeamNG/Rigs of Rods (soft-body crash feel), Gang Beasts/Human Fall Flat (loose-body feel), Mirror's Edge/Dying Light (parkour flow), WWE 2K creation suite (front-door layout only), OpenRacer GPL (vehicle-bail blueprint, reimplemented clean), X-Moto GPL (bike rules), Skate Dog (web-stack skate reference).

## 3. TODO — named, not landed

- Bike mode: RustRepublic (Apache-2.0) is the real open base; its GitHub repo 404'd at hunt time (2026-12-04). Locked menu slot until it resurfaces.
- Rapier physics: skipped as baseline risk; revisit for realism pass.
- Wall-run, replay camera, slope flip-energy clamp (BUILD_REPORT.md).
- Cascadeur (paid): SKIPPED-PAID; free route is mocap + pose presets.

## 4. Realism rebuild routes (boss's call, 2026-12-12)

1. **Lyra / Unreal** — Epic's free Lyra starter game as the legitimate base (Epic license): production animation, GAS, chaos physics. Maximum realism.
2. **FiveM / GTA V** — Breakbones layer on the boss's existing FiveM league world: real city/cars, bail at speed, windshield ejections. Fastest realism in his stack.

Systems/mechanics from the study shelf are reimplemented in our own code either way; commercial game files/code are not extracted.

## 5. Work queue additions

1. Land the upgraded build in this repo — in progress 2026-12-12.
2. Boss decides realism route: Lyra/Unreal vs FiveM.
3. Bike mode when RustRepublic resurfaces.
4. Parkour pass 2 from NOSHOT/Jeh3no patterns.
5. Host the built game where the boss's phone can open it.
