# Physics Sources — what each contributes, held vs fetch job, license

M-Endorphin phase 4, lane D. Owner order Dec 15, 2026 17:06 CST: real
physics from Endorphin / WWE 2K26 / UFC 6 class / Gang Beasts / Human
Fall Flat / any closed/open source that helps. Every not-held item is a
named fetch job with route and acceptance — no limit is a stopping
point (17:08 correction). Grounding: `docs/HELD_MATERIAL_INVENTORY.md`,
`docs/FETCH_JOBS.md`, `vendor/LICENSE_AUDIT.md`, `docs/UFC_LAYER.md`,
`docs/phase2/toribash/TORIBASH_SYSTEM.md`, AGENT_COMMS.md (main 34813d8).

## Summary table

| Source | Contributes | Held? | License status |
|---|---|---|---|
| WWE 2K26 | Guide library, paired alignment, contact timing, rope/arena/ragdoll numbers | Held deep | Retail material, owner's held copies; mod-project use |
| Endorphin behaviours | Balance/brace/stagger/catch/writhe/get-up behaviour sets | LE 2.7.1 held local | Proprietary; LE local only, never in repo; export disabled |
| Euphoria | Bail/protect/stagger reaction grammar | Own layer held; retail not held | Retail proprietary; own code ours |
| Toribash joint states | Per-joint extend/contract/hold/relax, grips, damage thresholds | Open parts held (ToriLLE vendored) | Game closed (Nabi); ToriLLE GPL-3.0 |
| OpenDMS behaviours | Authoring/tuning, tackle/grab coupling, BVH/GLB export | Vendored | MIT |
| Gang Beasts | Floppy-middle body, grip strength, KO/wake ramps | Not held → fetch job GB-1 | Closed commercial |
| Human Fall Flat | Two-hand grip lock, sag/slip/peel, positioning | Not held → fetch job HFF-1 | Closed commercial |
| UFC systems | Position graph, denial windows, grapple advantage, stamina | Partial (XXXSL BJJ, 2K subs) → fetch UFC-1 | EA UFC closed; held parts ours/2K |
| Rapier / Jolt / MuJoCo / PhysX | Rigid-body/contact solvers | Via OpenDMS npm deps, not vendored | Verify from package LICENSE at install (job S-1) |
| PhySim / PhoriaSandbox | Godot runtime: grabbing, active ragdoll | Vendored | GPL-3.0 (PhySim or-later) |
| ReEndorphin | Runs real Endorphin LE on modern Windows | Vendored | MIT (patch only; Endorphin itself proprietary) |

## Per source: contribution → build → job

### WWE 2K26 — the guide and arena base (held deep)
Held: CAMMoveData 14,999 records (8,526 named, 5,596 TBD, 877 empty —
file-given names only), ~32k converted clips, exact J_Opponent paired
alignment (verified 0.0 cm/frame on sampled motions), contact timing,
decoded 174-joint rig (helpers kept), Havok rope/mat/prop numbers
(rope capsule r=0.099 m, heights 0.4531/0.9031/1.3531 m, mat 50 kg
slider ±0.08 m friction 1.75), 2K22 ragdoll bodies as stand-in.
Builds fed: every guide + variation block, rope support geometry,
arena colliders. Jobs: (a) bakedfile01 items (2K26 ragdoll bodies,
body-type skeletons, MirrorMoves) via Oracle runner route — acceptance:
files landed + manifest/hash + wired body definition replaces 2K22
stand-in on video; (b) rope stiffness constants are compiled-code, not
data: tune vs Bannon measured kit + owner verdict (FETCH_JOBS #9) —
acceptance: constants + tuning log in repo, springboard proof video.

### Endorphin behaviours — the alive layer (LE held local)
Held: Learning Edition 2.7.1 local tree, Resources/Behaviours 95 files
(.nmb modules + BehaviourPoses), mocap sets, scenes; same behaviour
sets as full 2.7 (tackle, grab, fall, get up); motion export disabled,
proprietary installer never enters repo. Contribution: behaviour
catalogue + tuning reference (balance, brace, stagger, catch fall,
writhe, protect, get-up) implemented in our runtime on vendored
solvers; ReEndorphin keeps LE runnable for side-by-side video reference.
Job E-1: catalogue every LE behaviour module (name from file, trigger,
parameters) into repo docs — acceptance: catalogue landed, each
behaviour mapped to our behaviour record or named build. No cracked
full version, ever (standing boundary); export route is OpenDMS bake.

### Euphoria — bail/reaction grammar (own layer held)
Held: BANNON_EUPHORIA.js (CatchFall/ArmsBrace, Writhe, Stagger,
HeadDodge live; Tackle/FreeFall/Protect/Shield/Reach catalogue-only),
XXXSL active_ragdoll.gd. Retail GTA/Euphoria files not held.
Contribution: run-jump-bail grammar, protective reactions, stagger
spectrum. Job EU-1: port held behaviour set into M-Endorphin core
records — acceptance: bail/brace/stagger/writhe on playable3d video
driven by core records, not per-game code. Job EU-2 (fetch): GTA/FiveM
open reference (natives, anim dicts, licensed FiveM resources per
docs/FIVEM_RESOURCES.md) + recover owner's FiveM match code from game
disk (preservation-critical since Dec 7) — acceptance: landed in repo
with manifest, combat/movement reference catalogued.

### Toribash — per-joint control face (open parts held)
Held: ToriLLE GPL-3.0 vendored in vendor/; system mapping landed
(docs/phase2/toribash/): 20 joints + 2 grips = 22 controllables, 4
states (extend/contract/hold/relax), fracture/dismember thresholds,
Lua/mod format shape, replay model. Game itself closed-source Nabi —
mechanics re-implemented, assets/scripts not copied. Contribution:
discrete control face of stiffness spectrum (identity floors, brace
holds, bail relax), grab channels, damage model options, AI action
space. Job TB-W: wire joint-state records under guide motors —
acceptance: hold-all/relax-all + per-chain presets demonstrable in
playable3d video; board row 0/22 → counted on proof.

### OpenDMS — authoring/export spine (vendored, MIT)
Vendored pin 6145917; runs, tackles with grab coupling, exports BVH +
GLB (phase-2 run report, parse-verified). Behaviours wiring at last
integration: 9/20 wired, 6/20 partial, 5/20 vendored-only. Known
defects are jobs: tackle preset proximity trigger cannot fire from own
staging (fix trigger/staging), seek throws after posing (fix), scene
GLB unskinned proxies (armature GLB skinned single-actor; extend to
both actors). Acceptance per fix: rerun report + video + export parse.
Contribution to variations: launch/variation recipe authoring, tuning,
bake-out of proven variations to BVH/GLB for Bannon/XXXSL clip slots.

### Gang Beasts — floppy-middle + KO ramps (fetch job GB-1)
Not in held records (checked inventory/docs Dec 15). Contribution
target: default-middle active ragdoll feel, grip strength vs load,
knockout timed-limp + wake stiffness ramp, prop interaction.
Job GB-1: held-check owner's library/accounts first; if owned, extract
own copy (AssetRipper-class route) and catalogue grip/KO parameters;
if not owned, build from observable behaviour + held OpenDMS grab
coupling and record parameters as ours. Acceptance either route:
grip-strength + KO/wake ramp demonstrable in playable3d video with
parameter record landed. No pirated dump route.

### Human Fall Flat — two-hand grabbing (fetch job HFF-1)
Nothing held (no repo/local/files, inventory-verified). Contribution
target: grip lock with arm/shoulder stiffening, body sag/swing around
grips, load-based slip/tear, differential-pull positioning — the catch
and carry quality layer. Job HFF-1: ownership check → own-copy extract
+ parameter catalogue; else interim grab layer from OpenDMS mutual
grab + J_Opponent anchors (already the plan in FETCH_JOBS #3/5).
Acceptance: two-hand grab lift/throw + caught-dive grip proof video,
grip parameters recorded. Workshop/mod material as secondary source.

### UFC — transitions and denial (partial held; fetch job UFC-1)
No EA UFC retail material held (Lane H verified: no UFC/MMA repo among
198, no EA files). Held feeding it now: XXXSL BJJ mode work, 2K
submission/grapple clips (armbar, guillotine, rear naked choke, kimura
family — file-given names). Contribution: clinch, takedown vs sprawl,
ground position graph, staged submissions, grapple advantage,
stamina/damage modulation — applied to caught airborne entries.
Job UFC-1: GrappleMap/BJJGraph open data + EA public controls/design
docs + licence-checked mocap, catalogued into transition graph records
(docs/UFC_LAYER.md design). Acceptance: caught-dive → clinch →
takedown chain + denial mid-chain on video. "UFC 6 class" is a quality
benchmark; internals not claimed, not held.

### Solvers — Rapier / Jolt / MuJoCo / PhysX (job S-1)
Declared in vendor/opendms/package.json (@dimforge/rapier3d-compat
^0.14.0, @mujoco/mujoco ^3.16.0, jolt-physics ^1.1.0, physx-js-webidl
^2.8.0); not vendored in tree, install from npm under own licenses
(LICENSE_AUDIT). Job S-1: at install, record each package's LICENSE
verbatim into vendor audit + pin exact versions — acceptance: audit
addendum landed before any solver ships in a build. Solver choice per
runtime (browser/Godot) is adapter decision; guide/launch data stays
solver-neutral. Contribution: contact solving under every build in
DYNAMIC_VARIATION_SYSTEM.md; MuJoCo additionally for muscle/torque-cap
fidelity checks offline.

### PhySim / PhoriaSandbox / ReEndorphin (vendored)
PhySim GPL-3.0-or-later, PhoriaSandbox GPL-3.0: Godot runtime half for
XXXSL (runtime grabbing, per-bone editing, active-ragdoll pose keys,
recorded playback re-simulation). GPL stays GPL in combined
distribution; OpenDMS browser path can ship MIT-clean alone.
ReEndorphin MIT: viewport/performance patch making real Endorphin LE
runnable; covers its own code only. Jobs: running + video proof per
project where board still counts it (BOARD_BENCHMARK.md); skinned-model
job — held OpenDMS xbot/sam_human FBX are unverified-license assets,
so job is license-cleared skinned wrestler GLB + joint-map adapter,
acceptance: skinned body on guide video with license record landed.

## License rules that bind every build
MIT notices stay; GPL code and anything integrating it ships GPL-3.0
with source; proprietary retail (Endorphin LE, GTA, HFF, Gang Beasts,
EA UFC) never redistributed in repo — owner's held copies, parameters
and behaviour records are what land. Closed-source mechanics are
re-implemented from held/observable material; no cracked binaries, no
pirated dumps, no licensing-check tampering.

## Exanima community packs — physics reference (appended Dec 25, 2026, Muse Fringe)

Owner Dec 25 23:35 CST verbatim: "Yes, copy out and land all three: Bannon residuals, Exanima + fnv_helper, and the 115 clean No Man's Sky files, wired and gated"
Third-party vendor packs landed labeled at `vendor/third-party/exanima/`
(registry: `vendor/third-party/exanima/registry.json`; consumer:
`tools/exanima_physics_refs.py`; manifest:
`docs/ENDORPHIN_EXANIMA_FNV_DEC25_MANIFEST.json`). Contribution is
reference only for physics-driven melee (weapon/body momentum, balance
loss, stagger-to-fall, torso/guard aiming, swing progress per physics
tick): cmfyanon12/Hearth_Loader MIT SDK/hook structure;
OL39m2/ExanimaLAN GPLv3 combat-sync approach (copyleft if code copied,
game assets NOT covered); gnalvesteffer/exanima-mods CC BY-NC-SA 4.0
NONCOMMERCIAL reference only. The Exanima game itself is proprietary
(Bare Mettle Entertainment, paid) — no game code/assets/animations/
physics values are held or wired here.
