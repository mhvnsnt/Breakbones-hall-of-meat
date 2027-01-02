# Breakbones physics + medical/anatomy — Jan 1 2027
— Muse Fringe. Owner Jan 1 19:42 CST: Hall of Meat is the only thing
really like it, FlatOut modes close, no game built like this; wants lots
of physics, real medical/anatomic, body physics, general physics,
gravity and non-gravity, moon level/mission, velocity scientific,
decomps/repos open and closed that already do this pulled and wired
just like those, real research, actually do it, not lazy halfway data.

## What landed
- `src/physics-medical/physicsMedical.mjs` pure wired core + gate
  `src/physics-medical/test/physics-medical-gate.mjs` PASS (numbers below).
- Pruned source bases in `bases/physics/` + `bases/medical/`, manifest
  entries appended to `bases/MANIFEST.json` (upstream/head/license/
  files/bytes/prune rule). Full trees live at upstream heads.
- Savi pack `crossgame-packs/breakbones-physics-medical-jan1/`.

## Bases pulled (verified Jan 1 2027, gh api + HEAD)
| Base | License | Breakbones system |
|---|---|---|
| jrouwe/JoltPhysics | MIT | runtime ragdoll/contact/constraint solver base, game-ready |
| dimforge/rapier | Apache-2.0 | web/WASM rigid-body + joints, Spawn-stack fit |
| erincatto/box2d | MIT | 2D modes/minigames solver |
| google-deepmind/mujoco | Apache-2.0 | muscle/joint/contact dynamics, active ragdoll tuning |
| bulletphysics/bullet3 (now bullet4) | Apache-2.0 | ragdoll/constraint reference |
| NVIDIA-Omniverse/PhysX | BSD-3 | articulation/joint limits reference |
| projectchrono/chrono | BSD-3 | vehicle/terrain/multibody reference |
| sofa-framework/sofa | LGPL-2.1 | medical soft-tissue/FE simulation, offline calibration |
| opensim-org/opensim-core | Apache-2.0 | musculoskeletal biomechanics, muscle forces |
| febiosoftware/FEBio | MIT | bone/soft-tissue FE fracture calibration, offline |
| BioGearsEngine/core | Apache-2.0 | physiology consequences (bleed, shock, vitals), stale ~1yr noted |

Registry/reference only, NOT pulled, plain: Euphoria/NaturalMotion
(proprietary, licensing ended 2017), BeamNG core (closed; RoR already
in bases), GTA/RAGE, Skate Hall of Meat, FlatOut, Kerbal Space Program,
SpaceEngine (proprietary). SMPL-X model data non-commercial research
only, do not ship. Drake (BSD-3 in LICENSE.TXT), ArtiSynth (BSD-2),
Principia n-body (MIT), Basilisk (ISC), OpenSpace, Delirium Physics
Euphoria RE (GPL-3, study only) verified and registered here; pull
next wave if runtime needs them. THUMS/GHBMC human body models are
consortium-licensed, not open pulls. Honest gap: no top-tier permissive
fracture-injury repo exists; FEBio+SOFA+OpenSim+BioGears is the real path.

## Wired physics (gate-proven numbers)
Gravity presets Earth 9.81, Moon 1.62, Mars 3.71, Europa 1.31,
Titan 1.35, zero-G 0, Jupiter 24.79 m/s2 (NASA fact sheet rounds
Moon 1.6, Mars 3.7). Air density per preset drives drag/terminal.
- 20 m drop: Earth v 19.81 m/s t 2.02 s; Moon v 8.05 t 4.97;
  Mars v 12.18; zero-G no fall. Moon/Earth impact KE ratio 0.165.
- Jump 3 m/s: Earth apex 0.46 m hang 0.61 s; Moon apex 2.78 m hang 3.70 s.
- Launch 20 m/s 45deg: Earth range 40.8 m, Moon 246.9 m (no air, no drag).
- Terminal velocity Earth spread 41.4 m/s, head-down 81.7; Moon none.
- KE = 1/2 m v2: 75 kg at 90 km/h = 23,438 J. Impact g = v2/(2d)/9.81:
  10 m/s stopping in 0.05 m = 101.9 g.
- Windshield ejection 90 km/h unbelted: exit 76.5 km/h, six regions
  shattered in model, bill $290,800 with organ lines. Seatbelt = no
  ejection, ride-down. Glass speed loss 15% is game tuning, named.

## Wired medical/anatomy
13 bill bones (ragdoll.ts INITIAL_BONES) mapped: medical name, ICD-10
family (S02 skull, S12 cervical, S22 ribs, S32 pelvis, S42 humerus,
S52 radius, S72 femur, S82 tibia), segment mass, fracture energy,
force range, bill cost range. 36-bone ABIN rig maps onto 13 regions.
Force ranges from published cadaver/FE literature, mode-dependent,
game-tuned, not medical advice: femur 5,000-8,230 N, tibia
4,110-8,450 N, skull 4.5-14.1 kN, humerus ~6,077 N mean, distal
radius 1,448-2,752 N, whole-thorax rib fracture 1,200-5,900 N
(bare-rib 87 N is NOT in-body threshold). G tolerance: relaxed +Gz
G-LOC ~3-3.5 G sustained; brief restrained impact far higher, model
duration+direction. Falls: trauma threshold >6 m (~10.8 m/s),
50% mortality ~10.5 m with head/chest injury in cited series.
Costs: US mean fracture admission ~$12,839 (2013), femoral $16,423,
hip stay $15,400 HCUP 2011, distal radius episode $6.6-8.2k; game
bill is charge-scale (charges run several x costs), ranges in code.
Joint dislocation torque limits + ICD S43/S53/S63/S73/S83/S93/S13.
Organ lines: concussion CT, pneumothorax chest tube, spinal cord
monitoring, pelvic hemorrhage, fat embolism ICU, ER trauma activation.
Citations: NASA planetary fact sheet; PMC10974023 femur/tibia review;
Yoganandan 1995 skull; PMC9596540 humerus; PMC4254763 radius;
FAA G tolerance memo; Springer falls-from-height series;
PMC5440958 + HCUP sb168 costs; ICD-10 S-code families.

## Moon mission design
Hall of Meat: Moon. g 1.62, EVA suit +55 kg mass (KE up, fall slower),
crater rim mega ramp, lander bail, rover windshield ejection, low-g
parkour, earthrise scoreboard, no-air no-drag launches. Scoring note:
same height = slower Moon impact, so score comes from launch speed,
airtime, rotations, suit-mass KE, not fall height alone. Zero-G arena
and Mars/Europa/Titan/Jupiter presets same system, one dial.

## Gaps plain
Repo core proven; Spawn/Savi wiring is pack direction, not yet in
public build. FEBio/SOFA/OpenSim/BioGears are offline calibration
bases, not runtime in web build. Fracture thresholds are literature
ranges game-tuned, no person-exact tolerance claimed. Drake/ArtiSynth/
Principia/Basilisk registered not vendored this wave.
