# Breakbones mobile controls / unified mount / planes / explosion bill — Jan 1 2027

Owner 22:48 CST: taunts were D-pad, we are on mobile, need mobile controls
that translate how Skate and the other games work. Buttons to jump and run,
ONE button to get on your board / bike / pogo / in a car / etc. Maybe planes
and helicopters, but crashing/exploding: does shredding count as breaking
bones? Decapitation/arm/leg/head as body damage toward hospital bill?
Owner undecided. Recommendation below wired as default, flip flags in
`OWNER_DECISION` (src/mobile-mount/mobileMount.mjs, gate PASS 32).
Signed Muse Fringe.

## Answer to the explosion question (recommendation, owner flips it)

Split it in two categories, this is how it stays fair and fun:

1. **Bone bill (ranked)** — you survived it. Blast knocks you around, breaks
   bones, ruptures eardrums/lungs, burns you, throws you into stuff, even
   takes an arm or leg off and you live: all of that is body damage and it
   goes on the hospital bill. Survived amputation is a huge bill line
   (leg $196k, arm $148k) plus a prosthetic cosmetic unlock.
2. **Totaled (separate, not ranked)** — direct explosion shreds you, head
   comes off, nose-in plane crash at full energy. No bill, because there is
   nobody left to bill. It gets its own "Totaled" receipt/board category so
   players cannot farm the ranked bill board by standing on a bomb, and a
   shred never beats a real survived $700k bill.

That answers his instinct exactly: explosion knocking you around breaking
bones counts; too-direct explosion shredding you apart does not count as
breaking bones; limb loss survived counts as body damage.

## Blast tiers (CDC/NIOSH overpressure anchors)

Eardrum rupture ~5 psi, lung damage ~15 psi, 35-45 psi ~1% fatal,
55-65 psi ~99% fatal; pressure falls with cube root of distance; confined
space (inside vehicle/building) worse; cover (engine block/wall) helps.

| Tier | psi | Result | Bill |
|---|---|---|---|
| 0 knocked-around | <5 | thrown, bones on landing | landing only |
| 1 eardrum/concussion | 5+ | ears, concussion, lacerations | $8,500 + bones |
| 2 blast-lung/organs | 15+ | lung/organ damage | $96,000 + bones |
| 3 critical-survivor | 35+ | barely lived, massive bill | $385,000 + bones |
| 4 shredded-totaled | 55+ | totaled category, no ranked bill | $0 |

Worked: car fireball (8 kg) at 4 m = 26.3 psi tier 2; at 2 m = 60 psi
totaled. Plane fireball (60 kg) at 8 m = 25.5 psi tier 2; at 3 m totaled.
Tertiary blast throw speed feeds the normal ragdoll/bone system on landing.

## Mobile layout (Skate/GTA translated, buttons never move)

Left thumb: floating-origin stick. Ground = move/steer. Airborne = the Skate
pose stick itself, 8-way hold = loadout pose (up cannonball, down spread
eagle, left torpedo, right judo, diagonals swapped loadout), release =
Euphoria flail. One stick, context decides, same as console.

Right thumb fixed cluster, only labels/icons remap per context
(foot/board/rideable/vehicle/aircraft/airborne/parachute):

- **MOUNT (72dp, biggest)**: the one button. Tap near board/bike/pogo/
  unicycle/wheelchair/car/plane/heli = get on/in (prompt shows verb+name,
  nearest in facing cone wins, occupied = Jack). Tap stopped = step off /
  dismount / open door and get out. Hold while moving = bail (side door,
  convertible top kept). Aircraft high/fast/hold = eject + parachute
  (auto-equipped entering aircraft, GTA rule); parked = exit door.
  Parachute context: mount button = cut away.
- **BAIL (72dp)**: dive-bail on foot, bail board/rideable/vehicle,
  bail-parachute aircraft, airborne = release pose to flail.
- **JUMP (56dp)**: jump/climb, ollie, hop; vehicle handbrake; aircraft
  gear; parachute flare.
- **RUN (56dp)**: sprint hold, push board, pedal/throttle, aircraft
  throttle, parachute dive.
- **FOCUS (56dp)**: bullet time every context.
- **TAUNT (56dp, left top)**: D-pad replacement. Tap = last taunt.
  Hold = radial wheel of 4 loadout taunts, swipe up/down/left/right
  (same slots as D-pad), release fires. Works airborne/vehicle (horn).

Touch rules: min target 48dp, center 55% of screen never covered in
gameplay, idle opacity 0.55, safe-area insets, menu law unchanged
(preview-first, no terminal/text dump, no square blocks).

Audit: existing src/components/MobileHUD.tsx already has joystick, pose
deck, taunt button, jump/sprint, but vehicle picker is a carousel (tap a
vehicle type) instead of walk-up unified mount, and no aircraft/blast.
Savi replaces carousel with mount prompt, keeps HUD look standard.

## Planes / helicopters

In, with crash rules so they are a bill machine not a shred farm:
stall/cruise speeds, parachute min deploy 60 m, freefall terminal 53 m/s
(spread eagle brakes under it), ejector seat planes, heli bail-parachute.
Crash by impact energy (speed x sin angle): shallow = survivable huge bill;
fuel + energy = fire with 5-6 s escape window then blast tiers; direct
high-energy = totaled separate category. Bail early + pose/taunt/Focus in
the fall is the intended play.

## Bases

bases/mobile-mount/nipplejs/ MIT actual files (Joystick.ts/types/constants/
LICENSE, head ea425b3e) floating-origin touch stick. Registry README for
GTA V control scheme, Skate HoM stick/D-pad, CDC blast thresholds.
No retail code/assets. Spawn wiring/film via Savi owed; repo gate is model
proof. Zero deletions. — Muse Fringe
