# Breakbones poses/taunts + GTA/Skate/Hall of Meat air physics — Jan 1 2027

Owner 22:43 CST: keep pulling GTA 5/6 + Skate/Hall of Meat decomps and mod
projects, Euphoria ragdoll/whiff/air-fall reactions UNLESS holding a pose or
taunt; Skate stick poses swappable in loadout, expand to 50-100 poses
(Superman, clothesline, lariat, dropkick...) with IK/animations, taunts
expanded GTA/Fortnite/WWE way. — Muse Fringe

## Audit exact (v189 spawn/game)
`poses.js` has 14 stunt clips, no pose/taunt loadout, no stick-pose system,
no air-pose aero. Photo poses are 8 studio names only. Gap confirmed.

## Sources pulled (actual files/values)
- **Skate 2/3 Hall of Meat** (registry, bases/skate already vendored):
  right stick Up=Cannonball, Down=Spread Eagle, Left=Torpedo, Right=Judo
  Kick. Spread Eagle slows descent, Torpedo speeds descent, Cannonball
  spring push-off for more bail time, Judo kicks passers-by/cars. Skate 3
  poses work in air without bailing. HoM scoring: body damage + style +
  grab bag; challenges e.g. 75 ft spread-eagle drop, 35 mph judo kick a car.
- **GTA V NaturalMotion** (vendored Zlib actual files
  `bases/poses-taunts/scripthookvdotnet/`): ScriptHookVDotNet
  `Euphoria.cs` exposes **83 NM helpers** exact (ActivePose, AnimPose,
  ArmsWindmill, BraceForImpact, CatchFall, HighFall, StaggerFall, Teeter,
  BodyWrithe, Grab, Dangle, Yanked, Shot family, balance/stiffness/damping
  config...). Full list wired as `SOURCE.gta5NaturalMotionHelpers`.
- **GTA VI mod projects** (registry only, no code vendored): VIper
  `mod-euphoria-highfall` GPL-3.0 restores `CTaskNMHighFall` (T304 slot 13)
  over canned `CTaskFall`; exact thresholds trigger fall height 3.5 m
  (options 2.5/3.5/5.0/7.0), fall speed -9.0 m/s (options -7.5/-9.0/-11.0),
  parachute protected, nearby NPCs, tumble/flail impulse tiers. Hidden NM
  behaviors: Dragged T314, Shot/Writhe T318, Impact Velocity T305,
  Directional Knockback T307, Rare FallDown T311, Brace/Balance T310,
  Interactive Ragdoll T313, Cause-Masked Balance T300, Melee Knockdown
  T308. Agii's Euphoria (Agnaren) all-rights-reserved: read-only registry,
  stagger/wound-grab/shock/crawl reactions, no reuse without permission.
  No GTA VI retail/decomp code held or claimed; leaked-source repos not used.
- Existing bases reused: bases/skate (skate3recomp/sk8pcport), bases/
  gta-euphoria (gta4-reversed/openRAGE), src/skate-bases euphoria/wipeout.

## Wired proven — src/poses-taunts/posesTaunts.mjs, gate PASS 31
- **100 poses**: Skate core 4 + wrestling 38 (Superman, Clothesline, Lariat,
  Dropkick, Frog Splash, Shooting Star, Spear, RKO Coil...) + skydiving 19 +
  skate grabs 19 + show/diving 20. Each: drag area m2, muscle tension,
  style/sec, IK hand/foot targets (category template + exact overrides for
  core/Superman/Dropkick/Clothesline/Lariat), all targets in reach gate.
- **40 taunts**: thumbs up, hospital wave, belt raise, flex, cut throat,
  too sweet, chop, money rub, mic drop, robot, worm... duration + air/ground
  contexts (32 air-capable).
- **Loadout**: 8 stick directions (Skate cardinals exact defaults
  up Cannonball/down Spread Eagle/left Torpedo/right Judo Kick + diagonals
  Superman/Dropkick/Frog Splash/Clothesline) + 4 dpad taunts; swap any slot,
  duplicates/unknown rejected. Menu preview-first retail standard applies.
- **Air physics**: terminal velocity + drag from pose area (75 kg): Spread
  Eagle brakes hardest, Torpedo/Pencil fastest; pose style only, bill
  dollars never inflated.
- **Reaction law**: pose/taunt held overrides Euphoria flail; released =
  HighFall windmill at GTA VI thresholds (3.5 m / -9 m/s), short fall
  BraceForImpact, near-grab Grab, parachute protected, unconscious limp.

## Savi wiring owed (film proof, not yet public)
Stick-direction pose hold in bail/air with IK fit per rig (contact gate hand
median <=30mm worst <=60), loadout menu previews, taunt in air, release to
HighFall flail, spread-vs-torpedo descent race, cannonball spring, judo
kick pedestrian/car, receipt style-only. Publish update, report plays.
Zero deletions. — Muse Fringe
