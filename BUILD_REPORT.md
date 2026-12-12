# Breakbones: Hall of Meat — Upgraded Build Report

**State: PLAYABLE.** The upgraded game builds clean (`npm run build`, exit 0, TypeScript zero errors) and the full loop is proven on screen: mode/character select → drop in → ride/run/drive → bail → poses/flips mid-fall → crash → X-Ray trauma results with hospital bill → respawn. Screenshots are in `shots/` (see list at the bottom — each one was actually captured from the running build and visually checked).

## How to play it

```bash
cd ~/workspace/breakbones-build
npm install --legacy-peer-deps   # once (already done in this copy)
npm run build                    # already built; dist/ is current
npx vite preview --port 4173     # or any static server over dist/
# open http://127.0.0.1:4173/
```

(A static server is currently running over `dist/` at http://127.0.0.1:4173/ from this session.)

Pick a **mode** (Skateboard / On Foot / Vehicle), a **character**, an outfit tint, a stunt spot, then **DROP IN**. Drive/run with WASD or the on-screen joystick, build speed, and hit **BAIL** (button or `B`) — bailing on purpose is the game. In the air: poses `1–0`, steering `WASD` + `Q/E`, flips `F/V/C/X`, `G` gainer/dive-roll, `H` ledge grab, `-`/`=` muscle tension, player slow-mo toggle in the HUD. When the crash settles, the X-Ray trauma viewer opens with the fracture ledger and hospital bill; **Celebrate** fires confetti + a taunt, **Respawn** goes again.

## Structure: skate host + Breakbones layer

Per the boss's framing, Breakbones is a **layer on top of a skate host**, not a from-scratch game:

- **Host base (skate game): Waxline** — MIT, © 2026 NotesMosaic, from the boss's own shelf (`from_repos/waxline`). Pulled from it (patterns + feel numbers, reimplemented in this codebase, credited here): push-stroke acceleration curve (Δv = 1.75·(1 − v/7.5)^0.6, push top speed 7.5 m/s, pump 8.5 m/s), carve curvature model (≤ min(1.0, 7.0/v²)), ollie apex (~0.85 m), spot/session flow (pick spot → session → bail → results). The existing Breakbones shell (React 19 + TypeScript + Vite + Three.js, the boss's own repo) is the chassis these were wired into.
- **Breakbones layer (added on top):** Hall of Meat crash scoring (per-bone fracture costs, hospital bill, pose-held multiplier), X-Ray trauma viewer as the results screen, the bail-pose set, flips, parkour moves, active-ragdoll muscles/get-up, vehicle bail + windshield ejection, and the real-character replacement below.

## The character (job #1)

The primitive capsule/box dummy is **gone as the visible character**. The game now loads a real rigged GLB from the boss's own model-wave exports (`~/workspace/gta6-sports-league-mod/builds/siren_league_game/models/`, provenance in that folder's MODEL_NOTES.md):

- **Laura Matsuda** — `laura_matsuda.glb` (5.8 MB, 200 joints, UE-style bone names) — default character.
- **Karlach** — `karlach.glb` (22 MB, 180 joints).
- **Day of the Dead Baker** — `baker.glb` (0.3 MB, 25 joints, Mixamo names).

**Binding level — full per-bone skeletal driving (honest):** a new driver (`src/character/characterModel.ts`) maps 17 roles (pelvis, spine ×3, neck, head, clavicles, upper/lower arms, hands, thighs, calves, feet) onto each rig (UE and Mixamo naming both handled), and every frame positions each bone from the ragdoll's 11 physics nodes + pose targets, parent-first, using bind-pose aim math. The primitive dummy still runs as the invisible physics reference and is hidden the moment a model loads. Verified live two ways: screenshots (standing, tumbling, ejected) and a runtime bone-position dump (pelvis/spine/head world positions sane and proportional standing and mid-bail — no NaNs, no stretching). If a GLB fails to load, the game falls back to the dummy rather than breaking.

**MPFB / MakeHuman:** checked (boss's pull at `from_repos/makehuman`). Headless body generation/export was not practical in this pass (no scripted export path available in the time), and it wasn't needed — the boss's own GLBs are better (textured, game-proven). SKIPPED as unnecessary, not as impossible.

**Environment pass:** procedural canvas textures (asphalt with speckle, concrete slabs) on ground/slopes, a grind ledge + cones at the plaza, existing day-cycle lighting/shadows kept. All textures are generated in code — no external assets.

## Moves & poses (all implemented, all on the real character)

**Poses (13)** — bone-pose presets blended with easing; switch mid-fall and the body eases between them; holding a pose through impact feeds the score multiplier: Spread Eagle, Cannonball, Judo Kick, Torpedo, Coffin, Superman, Starfish, Tuck, Scarecrow, Back Scratcher, Daffy, Praying Mantis (fetal), Layout. HUD pose bar + keys `1–0` (first ten).

**Skate grabs (6)** — arm-pose presets: Indy, Melon, Method, Stalefish, Tail Grab, Nose Grab (HUD row).

**Parkour/flips** — frontflip `F`, backflip `V`, sideflip `C`, barrel roll `X`, cork (off-axis, in the flips set), gainer `G` (ground) / dive roll `G` (airborne), breakfall roll on hard landings, vaults (kong/dash/lazy auto-trigger running into bench-height obstacles ~0.7–0.9 m).

**Freedom controls** — mid-air body steering (pitch/roll `WASD`, yaw `Q/E`), ragdoll stiffness slider + `-`/`=` keys (limp ↔ stiff, godot-active-ragdoll muscle pattern), player slow-mo toggle, ledge grab `H` (cheap constraint hold on the nearest ledge point), get-up after survivable crashes (≤2 broken bones) and full run/jump/vault movement between attempts.

**Taunts** — Taunt button/`T` on the ground (bone-posed gesture — the GLBs ship no animation clips) and **Celebrate** on the results screen (confetti + taunt).

**Modes (start menu, in order):**
1. **Skateboard** — Waxline-style ride, grabs/tricks, deliberate BAIL into poses/flips.
2. **On Foot** — parkour: vaults, flips, dive rolls, launch/bail off features.
3. **Vehicle** — drive the cart FlatOut/GTA-style; BAIL OUT at speed (driver becomes the ragdoll with full pose/steering control); hard head-on above ~threshold speed = **windshield ejection** (instant Hall of Meat run).
4. **Bikes (BMX/motorbike)** — named locked slot in the menu, TODO below. Not invented this pass, per orders.

## Mechanics reimplemented from the reference design

From the Skate Hall of Meat design reference (systems/mechanics only, reimplemented in our own code; animations are our own bone-pose presets): injury-point scoring per bone with fracture thresholds, pose multipliers and pose-held-through-impact bonus, bail control while falling (body steering), spot/session flow, the four named bail poses. From PAIN/Turbo Dismount (design only): crash results/bill presentation flow. From godot-active-ragdoll (MIT, © Danil Khmyrov): physical-bone muscle pattern — per-bone muscle strength fading with damage, head-protection spring, arm reach, get-up key behavior — adapted to this game's own Verlet ragdoll (no GDScript pasted). Settle detection ends a run: ≤2 broken bones → get up and keep moving; worse → down for the count → results.

Also fixed while wiring: several HUD controls were dead buttons (stale-closure props for slow-mo/vehicle/pose/joystick in GameCanvas) — now routed through refs and verified working; the follow camera now clamps above the terrain height so it stops diving under slopes (found via screenshot diagnostics); a debug hook (`window.__bb`) exposes the driver + ragdoll for future testing.

## Pulled / used (source + license)

| Piece | Source | License |
|---|---|---|
| Breakbones game shell | boss's repo `mhvnsnt/Breakbones-hall-of-meat` | boss's own |
| Skate host patterns (push/carve/ollie/session) | Waxline, boss's shelf | MIT, © 2026 NotesMosaic |
| Active-ragdoll muscle/get-up pattern | godot-active-ragdoll, boss's shelf | MIT, © Danil Khmyrov |
| Characters (Laura, Karlach, Baker GLBs) | boss's own model-wave exports | boss's own |
| Pose/flip/scoring mechanics | Skate Hall of Meat / PAIN / Turbo Dismount — **design reference only** | reimplemented, no assets/code taken |
| Parkour pattern reference | OpenClimber (study shelf) | study only |
| Textures | procedural, generated in code | original |

## Skipped (one line each)

- **Rapier** (@dimforge/rapier3d-compat) — SKIPPED this pass: the custom Verlet ragdoll is load-bearing everywhere (scoring, poses, vehicle ejection); swapping physics engines risks the proven baseline. Revisit as a parallel path later.
- **Kenney CC0 props** — SKIPPED: not needed; procedural environment pass covered the visual gap.
- **Cascadeur** — SKIPPED-PAID: no free version; poses are our own bone presets instead.
- **MPFB/MakeHuman body** — SKIPPED: not needed (boss's GLBs used); see character section.
- **Commercial games (Skate, PAIN, BeamNG, Gang Beasts, etc.)** — SKIPPED as sources: design/feel reference only, nothing extracted.

## FiveM / GTA note (boss asked — assessment only, no FiveM work done)

Could Breakbones also live on top of FiveM/GTA later, the way the league does? **The scoring/pose layer, yes; this web build, no — it would be a re-implementation, not a port.** The portable parts are the design and data: per-bone fracture costs, pose multiplier rules, the pose set itself (as target joint angles), spot/session flow, and the bill/results presentation — all engine-agnostic and already separated in this codebase (`src/types/game.ts`, ragdoll bone table). A FiveM version would be a Lua/JS resource driving GTA's own ragdoll (the native ragdoll task + ped bone control), with the Hall of Meat scoring reimplemented against GTA impact events — GTA gives you a real city, vehicles with actual windshield ejection, and multiplayer bails for free, but its ragdoll control is far less precise than this build's per-bone driving (poses would be approximations via applied forces/limb targets, and per-bone fracture detection would need impact sampling per bone). The standalone web build stays the better single-player pose/scoring sandbox; a FiveM resource is a realistic later spin-off of the *systems*, sharing the design and numbers, not the code. Effort guess: the scoring/results resource is small; the pose layer is the hard part and would land at lower fidelity.

## Known issues / honest TODOs

- **Bike mode (BMX/motorbike)** — locked slot in the menu; waiting on the parallel open/free bike-base hunt.
- **Flip energy bug:** triggering flips on steep slopes can pump energy in the Verlet solver (one diagnostic frame showed a nonsense 9502 KM/H speed reading). Flips in open air behave; slope flips need an angular-velocity clamp.
- **Camera** still occasionally clips structure geometry at the spillway/crane (terrain clamp fixed the under-ground dives; full camera collision is future work). A few diagnostic screenshots show this.
- **Wall-run / wall moves** — not implemented; vaults + ledge grab are the parkour coverage this pass.
- **Replay camera** — results screen is static X-Ray view; no crash replay yet.
- **Rapier** parallel physics path — not attempted (see Skipped).
- Character is small in some wide shots — the follow camera distances are the baseline game's; a closer bail camera would show poses bigger.

## Screenshots (all captured from the running upgraded build, all in `shots/`)

- `upgraded-1-mode-select.png` — start screen: Skateboard / On Foot / Vehicle (+ locked Bikes), 3 real characters, outfit tints, 5 spots, DROP IN.
- `upgraded-2-character-standing.png` — Laura (real GLB) standing at the plaza on the ragdoll, textured ground/benches/bowl, grabs HUD.
- `upgraded-4-torpedo.png` — **the pose proof:** Laura mid-tumble at 66 KM/H on the spillway, Torpedo pose active in the HUD, confetti particles — real model, no primitives.
- `upgraded-6-crash-results.png` — X-Ray Trauma Diagnostic results: skeletal view with both tibias fractured, fracture ledger, **$36,000 hospital bill, 55,721 pts**, Respawn/Celebrate.
- `upgraded-8-vehicle-bail.png` — Vehicle mode bail: driver ejected and down on the plaza bench, poses/flips HUD live.
- `upgraded-10-backflip.png` — El Toro crash moment: two hospital-bill banners stacked (Pelvic Ring $38,000 + Right Tibia $18,000), Superman pose active.
- `upgraded-3-spread-eagle.png` — Spread Eagle active at the spillway (pose applied + highlighted; camera under the channel in this frame — see camera TODO).
- `upgraded-9-superman.png` — Superman fall at El Toro (character small in frame, mid-sky).
- `upgraded-7-vehicle-driving.png` — Vehicle mode at the plaza before bail.
- `upgraded-5-frontflip.png` — frontflip on the spillway slope; shows the flip energy bug (see TODOs) — kept as honest evidence.
- `diag-2-standing-spreadeagle.png` — mid-game hospital-bill banner ("PELVIC RING & SACRUM +$38,000") with Spread Eagle active.

Baseline proof: the pre-upgrade build compiled clean and its live run is on record in the 2026-12-04 processing sweep (`~/workspace/gta6-sports-league-mod/builds/processing_sweep/shots/breakbones.png`); baseline work in this session was repeatedly interrupted by the VM's home-disk quota and /tmp wipes, so the baseline's own new screenshots were lost with /tmp — the upgraded build above is the fully proven one.
