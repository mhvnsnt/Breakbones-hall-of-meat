# GTA VI (Xbox save/code) + UFC material inventory for M-Endorphin physics layer

Date: 2026-12-17 (evening). Scope: owner repos/workspace + memory topic files only.
No repos modified. No cracked/pirated material. No invented GTA6/UFC6 internals:
every parameter below is read from a file named beside it, or labelled absent/ours.

## Plain headline

- **GTA VI: real, legitimately held, and parameter-rich — but it is save data +
  save-editor code + wardrobe rigs, NOT physics/animation internals.** There are
  0 GTA VI animation clips, 0 Euphoria/RAGE solver parameters (stiffness, damping,
  mass, collision), and no readable Xbox game install in hand. What wires into
  M-Endorphin today is a **source-exact parameter schema**: health / stamina /
  melee-stamina / focus capacities, strength/cardio/focus levels, body value
  (strength×4+weight), 35 body sliders, armour parts, special meter, skills,
  62 cheat effect toggles, combat stat names, and a 639-joint rig bone taxonomy
  (incl. 52 PH physics/attach + 4 IK + 22 roll/twist bones). Extraction tools are
  staged and ready the day readable PC/PS5 game files are legitimately in hand.
- **UFC: no EA UFC retail material held at all** (re-verified Dec 17: no
  `*ufc*`/`*mma*`/`*bjj*` dir in `~/workspace`). The UFC contribution remains the
  systems layer already designed in `~/workspace/m-endorphin/docs/UFC_LAYER.md`
  (Dec 15) on top of held WWE 2K submission/grapple guides + XXXSL BJJ mode
  (repo-held, not present in the local `xxxsl-git` checkout checked today).
  UFC6 is a benchmark, not a source in hand — same as GTA6 physics internals.

## 1. GTA VI sources held (counts, exact paths)

| Source | Path | Count / size | What it is |
|---|---|---|---|
| Owner Xbox saves + edit work (staging, not a git repo) | `~/workspace/chimera-save-garage/` | 5,322 files, 780 MB | Downloaded cloud saves, 23 edit packages, Save Garage source, Forge clone, model renders |
| Owner repo clone `mhvnsnt/chimera-save-garage` | `~/workspace/chimera-save-garage-repo/` | 3,335 files, 194 MB, HEAD `c14813a` | Docs/catalogues/upload route; saves/tokens excluded from repo by design |
| Xbox cloud backups | `~/workspace/chimera-save-garage/xbox-save-backup/` | 26 backup dirs (incl. 2 sealed UNTOUCHED, Dec 16) | SARC0000–0015 + Player blobs; manual slot SARC0014 "The End of the Road" is the working save |
| Edit packages | `~/workspace/chimera-save-garage/edit-package-*/` | 23 packages (v1–v21 + variants), each `Save_Game_Data`+`Save_Game_Header`+`EDIT_REPORT*.md` | Decode-verified before/after values for every field in §2 |
| Save Garage editor source (GPLv3, third-party tool held locally) | `~/workspace/chimera-save-garage/save-garage-src/engine/` | 174 `.py` modules | The field definitions/evidence in §2 come from here |
| GTA6 Save Forge clone (MIT) | `~/workspace/chimera-save-garage/forge/` | v0.9.1, dry-run validated Dec 16 (68 tests OK) | Preset/outfit routing over Save Garage; no physics data |
| Extraction tools (open-source, no game files) | `~/workspace/gta6-extraction-hunt/` | 2,334 files, 144 MB; 4 clones: `rage-tools-vi`, `openRAGE`, `gta6-explorer`, `awesome-gta6-reverse-engineering` | RPF9 archive/model/skeleton/animation readers — **ready, but nothing to read**: no PC/PS5 install held, Xbox install not readable (memory: `~/memory/topics/xbox-chimera-save-garage.md`) |
| Female model catalogue + rig physics | `~/workspace/chimera-female-models-local/` (git) + `~/workspace/chimera-physics-expand/` | 288 files/93 MB; 20 GLBs in rig inventory | §3 rig taxonomy; catalogue per memory: 263 entries, 6,047 clothing labels, 443 outfits |
| Leonida world recreation (ours, So Real) | `~/workspace/so-real-leonida{,-v2,-v3,-v4}/` | 23/31/33/53 files | Own world/traffic/pedestrian sim on held layout data — **not GTA code/physics**, do not cite as source |
| Empty placeholder | `~/workspace/gta6-save/` | 0 files | Nothing held here |
| Windows upload probe | `~/workspace/chimera-windows-probe/` | 77 files (75 PNG + 2 yml) | Sign-in/broker experiments only, no physics material |
| Memory record | `~/memory/topics/xbox-chimera-save-garage.md` | — | Upload route proven Dec 17 (V2–V19), sealed backups, "save editing cannot inject models/scripts; exact animation/physics extraction needs readable PC/PS5 files" |

## 2. Wireable GTA VI parameters (source-exact, from save/editor files)

These are real game-written fields with real ranges. Wire them as M-Endorphin's
fighter attribute schema (values per character, Lucia/Jason as two reference
builds); do **not** claim they are GTA's internal physics constants — the save
holds capacities/levels, not solver values.

### 2.1 Capacities — the stamina/health core
`save-garage-src/engine/growth.py`: four capacities, each 0–100 (100 = highest
game-written), stored in PlayerCharacter `attributeSet` slots 0–3 repeated
30–33, plus stats points/rank rows:
- `healthmax` (slot 0), `staminamax` (1), `meleestaminamax` (2),
  `specialabilitymax`/focus (3).
- Owner save before edit (Dec 16): Lucia health 70 / stamina 90 / melee 75 /
  focus 70; Jason 75 / 78 / 75 / 95 — all raised to 100 in edit package v1
  (`edit-package-2026-12-16/EDIT_REPORT_2026-12-16.md`).
- **M-Endorphin wire:** separate general stamina vs **melee stamina** pool is a
  real GTA VI design distinction worth copying exactly: strikes/grapples drain
  melee stamina, locomotion drains stamina, focus gates special/reversal
  windows. Capacity = pool size; drain/regen rates are NOT in the save (ours
  to tune, labelled as such).

### 2.2 Levels + body value — mass/strength identity
`save-garage-src/engine/levels.py` (ScriptCharacterPhysique):
- Strength level 0–4 (Lucia story-written to 4; Jason game-written top 3),
  cardio 0–3, focus 0–3, each with points + sessions counters; level-downs
  exist (cardio/focus can fall).
- Body value = `4 × strength + weight` (weight 0–3); max strength + max weight
  is not a game-written combination (editor writes weight 0 beside top
  strength). Attribute slot 29 follows strength (40/60/80/90/100 Lucia,
  100 at Jason's top); slot 14 = BodyWeight/fat derived from body value.
- **Wire:** strength level → grapple/strike force + lift capacity scaling;
  cardio → stamina regen; weight/body value → body mass in the physics layer
  (heavier = harder to throw, more impact momentum); focus level → reversal/
  denial window width (pairs with UFC grapple-advantage design, §4).

### 2.3 Health, armour, special, skills
- `engine/world.py`: PlayerPed `fHealth` 1–250 (game writes up to 250 while
  `fMaxHealth` stays 100), armour per part `fArmour`/`fMaxArmour` (6 parts;
  vest part = 150/150, `engine/player.py`).
- `engine/player.py`: special meter slot 24 (50 or 100 game-written);
  7 skill slots (9,10,13,15,19,20,35), 50 baseline, 60 highest game-written,
  editor ceiling 99; criminal profile −100…+4 (temperament — aggression AI
  input candidate); relationship level/caps.
- **Wire:** health pool + per-body-part armour (torso vest 150) maps directly
  to localized damage; special meter = comeback/reversal resource.

### 2.4 Body sliders — per-fighter body identity
`engine/bodysliders.json`: **35 sliders** (Butt shape; Chest height/lift/volume;
Hip height; Muscle ×14: back/belly/biceps/butt/calf/chest/forearm/hip/neck/
obliques/shoulder/thigh/triceps/upper arm; Thigh upper width; Weight ×12;
3 unnamed controls), each with stepped values −1.0…1.0.
- **Wire:** muscle/weight slider vectors → per-limb mass distribution + visual
  morph targets on procedural bodies; keep flush/default recoverable per
  standing clothing/body law. Presets held in repo docs
  (`chimera-save-garage-repo/docs/LUCIA_PRESET_*.md`).

### 2.5 Cheat effect toggles — physics-mode switches (names/effects real, magnitudes not in save)
`engine/cheatdata.py` + `edit-package-v16-weapons-cheats-2026-12-17/EDIT_REPORT_V16.md`:
**62 cheats**, unlock bits in save, activation session-only (no active-cheat
field exists; any activation disables saving/achievements that session).
Physics/movement/combat-relevant subset:
- **Super Jump**, **No Fall Damage**, **Parachute**, **Drunk** (stagger state),
  **Unlimited Focus**, **Body Armor**, **Attack Force**, **Vehicle Force**,
  **Exploding Balls/Bottles**, **Incendiary Ammo / Explosive Shotgun**,
  **Infinite Ammo / No Reload**, **Unlimited Nitrous**, time/weather controls.
- No invincibility/infinite-health cheat exists in the catalogue.
- **Wire:** implement as named M-Endorphin sandbox/physics toggles (super jump
  impulse, fall-damage off, drunk stagger behaviour, attack-force knockback
  multiplier) — effect names are source-exact, magnitudes are ours until
  measured in game. Do not present magnitudes as Rockstar values.

### 2.6 Combat/movement stat vocabulary
`engine/statnames.py` (joaat-recovered, confirmed/likely only): `knockouts`,
`killsorknockouts`, `meleecounters`, `stealthmeleeortakedown`, `damagedealt/
received`, `highestjump`, `longestsurvivedfreefall`, `sprinting`, `running`,
`swimming`, `punchingbag`, `group_melee`, melee weapon specs (bat, baton,
hammer, knife, knuckle, machete, pipewrench, poolcue, switchblade, golfclub).
Vehicle side (`engine/vehstats.py`): performance is parts-only in save
(engine/transmission/induction/boost stages); handling lives in game data
(handling PSO) — **not held**; damage = deformation points, parts knocked off
by bone, per-part health (bodyshell/engine/bonnet/boot/windscreen/headlights),
wheel state, fuel 0–1, dirt.
- **Wire:** stat names as M-Endorphin match-stat schema; vehicle per-part
  health/deformation model as the template for arena prop damage (tables,
  chairs, ladders) — part-health + knock-off-by-bone is a real held design.

### 2.7 Gyms/training loop
`engine/gyms.py`: 8 gyms, membership rows, `gymused.<gym>`, personal-best
tracking — the progression loop that moves strength/cardio levels.
- **Wire:** career/training mode structure (train → level → capacity), not physics.

## 3. Rig/physics-bone taxonomy held (models, not solver)

`chimera-physics-expand/physics/PHYSICS_ANIMATION_EXPANSION.md` +
`rig_inventory.json` (20 GLBs; standard female 645 nodes / 639 joints,
Mandy/Zaria 680/672):
- SKEL 78 core, BM 131 body-morph, MH 151 muscle/helper, FB 90 facial,
  **PH 52 physics/attach** (breast, hat/glasses, backpack/straps, footwear,
  rifle support, ground-reference), **SEC 4 secondary-motion breast**,
  RB 22 roll/twist, **IK 4 (hands/feet)**, OH 41 orientation/aim helpers.
- **Absent, proven:** 0 animation clips in all 20 GLBs; 0 blendshapes; no
  stiffness/damping/mass/collision solver values anywhere in held material;
  hair static (0 joints). `spring_bone_recreation.json` parameters are
  **ours** (trailer-tuned recreation), clearly labelled not Rockstar values.
- **Wire:** PH/SEC/RB/IK bone roles as the secondary-motion + attach-point
  taxonomy for M-Endorphin procedural bodies (grab anchors, strap/prop attach,
  roll bones for limb twist); spring params as starting values only.

## 4. UFC material held

- **EA UFC retail: none.** No game files, animation banks, Frostbite data,
  octagon, or licensed material in workspace (Dec 17 check) or in the Dec 15
  198-repo sweep (`m-endorphin/docs/UFC_LAYER.md` §1). No UFC6 internals exist
  to pull; UFC6 = class benchmark only.
- **Held and wireable instead:**
  1. `~/workspace/m-endorphin/docs/UFC_LAYER.md` — full systems design already
     written: position-transition graph (standing→clinch→takedown→ground→
     submission), clinch sub-graph, early/late denial + drive, grapple
     advantage, submission entry→struggle→finish stages, stamina/damage
     modulation. Public-source structure, no retail internals claimed.
  2. WWE 2K submission/grapple guides already in the bank (Armbar family,
     Guillotine, Rear Naked Choke, Kimura, etc. by file-given name) — the
     real mocap IK-guide source for UFC-style grappling; exact pairing law
     applies.
  3. XXXSL BJJ mode in `mhvnsnt/XXXSL` (`builds/siren_league_game/league/modes/bjj/`,
     `docs/HANDOFF-BJJ-MODE.md` per Dec 15 record) — **not in local
     `~/workspace/xxxsl-git` checkout today** (checked: no BJJ paths present);
     fetch job U1 in UFC_LAYER.md still open. `mhvnsnt/physics-playground-pwa`
     clinch/takedown sketches also repo-held, unverified.
  4. FiveM/GTA-side plumbing design: `~/workspace/m-endorphin/docs/FIVEM_RESOURCES.md`
     (15 ranked open resources: paired anims, tackle→ragdoll timing attacker
     150 ms / victim 1–6 s, `SetIkTarget`, crouch/prone clipsets) — research
     only, nothing cloned; FiveM match code itself is game-disk-only, not held.

## 5. What this means for the M-Endorphin physics layer (ranked wire-in)

1. **Fighter attribute schema (do first, all source-exact):** capacities
   health/stamina/melee-stamina/focus 0–100 + strength/cardio/focus levels +
   body value (4·strength+weight) → mass/force/regen/reversal-window scaling.
   Two reference builds ready-made: Lucia vs Jason Dec 16 values (§2.1–2.2).
2. **Localized damage:** 6 armour parts + fHealth/fMaxHealth model → per-limb
   damage/armour; vehicle part-health/deformation template for props.
3. **Body identity:** 35 muscle/weight sliders → per-limb mass + morphs.
4. **Sandbox toggles:** Super Jump / No Fall Damage / Drunk stagger / Attack
   Force / Unlimited Focus as named modes (magnitudes ours, labelled).
5. **Rig taxonomy:** PH/SEC/RB/IK roles for attach points + secondary motion.
6. **UFC systems on 2K guides:** position graph + denial timing + grapple
   advantage deciding when a guide starts/is denied/reversed; physics decides
   how it goes. Close fetch job U1 (XXXSL BJJ read) before authoring nodes.
7. **Extraction-ready, not extraction-done:** rage-tools-vi/openRAGE staged;
   real GTA VI animations/physics archetypes require readable PC/PS5 files
   legitimately in hand. Until then, no GTA6/UFC6 internal values may be
   claimed — benchmark language only.
