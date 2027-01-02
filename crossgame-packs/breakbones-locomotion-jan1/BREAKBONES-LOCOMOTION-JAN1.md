# Breakbones locomotion, body reaction, vehicle door — Jan 1 2027
Owner 20:34 CST: more walking physics, actual body/anatomy physics,
ragdoll cool but more whiff and reaction and moving around GTA style,
simulation style upgrades. Convertible jumping out top cool KEEP bail
button; door button open door jump out side, get in cars GTA way.
— Muse Fringe

## Wired proven repo side
`src/locomotion/locomotion.mjs`, gate PASS 23 checks.
- Gaits idle/walk 1.6/jog 3.4/run 5.6/sprint 7.8 m/s, accel, turn rate
  capped per gait, lean, stride, cadence. Facing equals velocity gate
  (dot 1, backwards -1 caught), turnToward rate-limited, no snap turns.
- Foot IK plant targets alternate, lift/ground per foot; CCD IK base
  vendored solves hand-to-handle and foot plants in engine.
- Whiff: fist/board/bat/flying kick swing + recovery + overshoot,
  connect recovers fast, board/bat/kick whiff staggers. Miss costs time,
  that is the simulation feel.
- Reaction by impulse + anatomy region: flinch/stagger/brace/catchFall/
  knockdown/ragdoll, head hit staggers, car hit ragdolls, Euphoria
  strength/damp/ms per state matching photoEuphoria table.
- States: idle..sprint, turnInPlace, stopSkid, whiff, reactions, getUp,
  enterVehicle/seated/exitVehicle/bailTop/bailSide.

## Vehicle door GTA way
Door button F / triangle. Bail button unchanged, convertible top bail
kept exact. Sequences timed phases: handToHandle 200ms, doorOpen 450ms
68deg, sit/stepOut, doorClose 380ms. Enter 1100ms class, exit 1530ms
total gate-proven, jack occupied car = Grand Theft Auto achievement,
moving exit over 30 km/h = rollOut, door missing = kickDoorOutExit.
Door swing hit + kick door out already in stats-combat moves.

## Bases pulled actual files
bases/locomotion/ ecctrl (pmndrs, MIT, head e2cab804) animation state
controller/resolver/types + Math; three.js CCDIKSolver (MIT, head
ef8cc643) + licenses. Manifest appended 45 to 47 projects. Euphoria
FiveM base already in bases/photo-euphoria. No GTA code held or claimed;
GTA is the feel target, systems rebuilt ours.

## Gaps plain
Spawn wiring via Savi pack, not yet public. Walk/run/turn/whiff/reaction
animation clips and hand-to-handle IK fitting in engine decide quality;
paired/contact gate numbers apply before showing. Proof film spec in
Savi direction: walk/run/turn/stop, board whiff + connect, head flinch,
car door enter, door exit side, convertible top bail, jack.
