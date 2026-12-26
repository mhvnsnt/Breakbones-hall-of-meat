# Toribash Joint-Control System → M-Endorphin Mapping (Lane N, 2026-12-15)

Toribash (Nabi Studios, 2006– , free-to-play, closed source) is the deepest
shipped per-joint-control fighting game: no canned moves, the player sets
muscle/joint states and physics makes the move. Owner order Dec 15 12:11 CST:
pull/wire 100% of the joint-control system, mods and Lua layer into
M-Endorphin — as mechanics in our real-time playable game (see
VISION_ADDITION.md), not as the proprietary binary (LICENSE_AUDIT_ADDITION.md).

Grounding from actual files in hand: ToriLLE `torille/constants.py` —
21 limbs/bodyparts, 20 joints, 22 controllables (20 joints + 2 hand grips),
4 joint states; state vector = bodypart pos/vel ×2 players + groin rotation
+ joint states + grips + injuries + frame info. blahnumbers/Toribash README —
Lua 5.1 scripting, `script/system/system_defines.lua` = full global API
defines, `.tbm` mods, atmospheres/shaders. Replay spec (community): joint
state IDs 1=extend/right-rotate/right-bend, 2=contract/left-rotate/left-bend,
3=hold, 4=relax; GRIP left/right 1=grabbing 2=ungrabbing; CRUSH=dismember,
FRACT=fracture; NEWGAME carries matchframes, turnframes, flags (DQ,
dismemberment, disable-grab, fracture), dismember/fracture thresholds,
gravity, dojo size, engagement distance/height/rotation.

## 1. Per-joint states → per-joint control layer on the stiffness spectrum

Toribash joints (20): neck, chest, lumbar, abs, pecs L/R, shoulders L/R,
elbows L/R, wrists L/R, glutes, hips L/R, knees L/R, ankles L/R (exact
file-given IDs to be confirmed from system_defines/replay spec at wiring —
never invent names). Each joint, 4 states:
- **Extend / Contract** (rotate/bend variants on torso joints): active
  torque toward one end of the joint's range — a muscle firing.
- **Hold**: joint locks at current angle, high stiffness, resists force.
- **Relax**: no torque, joint goes limp, momentum/physics only.

M-Endorphin mapping: this is the discrete, player/AI-addressable face of
the standing stiffness spectrum (stiff-dynamic ↔ ragdoll-dynamic).
- Every joint in our rig gets a control record: `state ∈ {extend, contract,
  hold, relax}` + continuous `stiffness`, `damping`, `target_angle`,
  `max_torque` underneath. Extend/contract = target at range end + torque
  cap; hold = target = current angle, stiffness high; relax = stiffness→0.
- Animation/IK (2K26 move bank, spear arm-IK etc.) drives target angles;
  joint states modulate how hard the body fights for them. A clothesline
  victim relaxes neck/shoulders and folds; a bracing wrestler holds
  lumbar/glutes/knees and stays up. Whiff/stumble/brace/grab/recover
  behaviours = scripted state patterns over this layer, not canned clips.
- Player-facing: advanced/posing mode exposes per-joint states directly
  (Toribash depth); normal play drives them through moves, grapples and
  reactions in real time. AI (combat AI, ToriLLE-style agents) acts on the
  same 22-controllable action space.
- Hold-all / relax-all (Toribash `C`) = global stiffness presets; per-limb
  and per-chain presets (arm chain, leg chain, spine) for gameplay verbs.

## 2. Grab hands → grab system

Toribash: each hand independently grab/ungrab; grabbing hand sticks to
whatever bodypart/object it contacts (grabballs, maxcontacts rule), enabling
pulls, throws, throttles, self-grabs, severed-limb grabs. Grab can be
disabled per mod (flags); fractured/dismembered wrist cannot grab.
M-Endorphin mapping: two independent grip channels in the grab system —
grip state per hand, contact target (bodypart, rope, ladder, chair, table,
weapon), grip strength/break force, two-hand and chain grips. Feeds
grapple IK, rope climbing, ladder/chair/table interaction, weapon holds.
Grip break = force threshold + damage to wrist, same threshold family as §3.

## 3. Fracture / dismemberment → damage model options

Toribash: per-joint damage accumulates (hit joint reddens, weakest right
after a hit, recovers over time); crossing fracturethreshold → fractured
(joint unusable, limb flops past normal limits, drawn blue, cannot then be
dismembered); crossing dismemberthreshold → dismembered (part separates,
bleeds, joint dead; detached part still controllable/grabbing in Toribash).
Both toggleable per mod, thresholds are match rules.
M-Endorphin mapping — damage model options, owner picks per mode:
- **Default wrestling**: fracture = limb injury state (joint control lost /
  stiffness floor, selling, targeted-limb psychology, submission pressure);
  dismemberment OFF. Damage per joint, decay/recovery, thresholds tuned so
  limb work matters across a match.
- **Hardcore/extreme modes**: fracture + dismemberment ON as Toribash does,
  thresholds as match rules, detached-part physics, DQ-by-ground-touch
  option (Toribash dojo/DQ rules → ring-out / floor-touch variants).
- Injury state feeds reactions and AI (protect injured limb, target it),
  HUD limb-health display, and ToriLLE-style injury scoring for training.

## 4. Turn/frame structure — reference only, we are real-time

Toribash: matchframes total, turnframes per turn (often 10–70; variable
turn lengths allowed), reaction time to set joints while time is frozen,
ghost preview, then physics runs the turn. That structure is exactly the
posing-not-playing loop the owner rejects as the main game.
M-Endorphin mapping: keep as (a) reference for determinism/replay design —
fixed-timestep physics frames, input recorded per frame, replay = joint
states + grips + rules (Toribash .rpl model) for our replay system;
(b) an optional turn-based/posing mode and training sandbox (set joints,
ghost, step frames) for move creation, video making and AI training;
(c) ToriLLE turn structure (matchframes 1000 / turnframes 5 in its Gym
tasks) for agent training. Main game: same joint layer driven continuously
in real time, no freeze, no turn timer.

## 5. Mods + Lua layer → our mod scripting

Toribash: `.tbm` mods define rules (frames, thresholds, gravity, dojo,
engagement, flags), custom objects/environments, weapons, parkour/sport/
vehicle variants (clone `mod/` categories: Combat, Sparring, Parkour,
Sport, Vehicles, Fun, BossBattle); Lua 5.1 scripts hook game events, read
bodyparts/joints, set joint states/grips, build UI (UIElement/UIElement3D),
atmospheres/shaders. `system_defines.lua` documents the whole API.
M-Endorphin mapping: mod format = declarative match-rules file (same rule
vocabulary: frames, thresholds, gravity, arena/dojo, engagement, toggles)
+ Lua scripting layer with our API mirroring Toribash's shape (joint/bodypart
queries, set_joint_state, set_grip, event hooks, UI, replay hacking) so
Toribash mod/script knowledge transfers; create-an-arena parts and weapons
are mod objects. API definitions file published like system_defines.lua.
Mechanics/format re-implemented; Nabi's scripts/assets not copied (no license).

## 6. ToriLLE → AI training harness

GPL-3.0 Python/Gym environment over Toribash Lua+TCP: observation/action
spaces (§ header), solo/uke/duo tasks, injury/win rewards, self-play.
M-Endorphin mapping: same harness shape against OUR engine (no Toribash
binary): Gym-style env, 22-controllable action space, injury/win/cuddle-style
rewards, self-play for combat AI; protocol docs in clone `docs/protocol/`
as reference. GPL code stays isolated in vendor if vendored at all.

## Board rows (denominators)

| Row | Denominator | State |
|---|---|---|
| Toribash open parts cloned + license-audited | 2 repos | 2/2 cloned, audited; vendor staging blocked (security flag, owner go-ahead needed) |
| Per-joint control layer (4 states × 20 joints + 2 grips) | 22 controllables | spec'd here, 0/22 wired |
| Grab-hand system (2 channels, break force, targets) | 2 hands | spec'd, 0/2 wired |
| Damage model (fracture, dismemberment, thresholds, decay) | 2 systems | spec'd as mode options, 0/2 wired |
| Turn/frame + replay reference (posing mode, .rpl-style) | 1 system | spec'd, 0/1 wired |
| Mod format + Lua API (rules file, hooks, defines doc) | 1 system | spec'd, 0/1 wired |
| ToriLLE-style AI harness on our engine | 1 system | spec'd, 0/1 wired |

Percentages move only on wired, playable proof (video for movement).

## Fetch jobs
See FETCH_JOBS_ADDITION.md (TB-1..TB-6): vendor staging on go-ahead,
system_defines API extraction (reference), ToriScriptAPI audit, .tbm format
spec, replay spec, Toribash manual/rules reference.
