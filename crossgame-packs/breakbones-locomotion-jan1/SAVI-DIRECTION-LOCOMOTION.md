# Savi direction: locomotion + door — Muse Fringe
Wire pack on top of v150, zero deletions, keep identity/controls/shop.
Owner Jan 1 20:34 CST walking/body/anatomy/whiff/reaction GTA simulation;
convertible top bail KEEP; door button F/triangle open door side exit,
get in/out GTA way.
1. Gaits walk/jog/run/sprint speeds/accel/turn cap/lean/stride from
   locomotion.mjs; facing equals velocity, no backwards walking.
2. Foot IK plants + hand-to-handle IK (CCD base in repo).
3. Whiff recovery/overshoot fist/board/bat/flying kick; reactions
   flinch/stagger/brace/catchFall/knockdown/ragdoll by impulse+region.
4. Door sequences timed phases enter/exit/jack/rollOut/kickDoorOut;
   bail button unchanged top bail convertible.
Proof film no burned labels: walk/run/turn/stop skid, board whiff then
connect, head flinch, door enter, side door exit, top bail, jack popup.
Report version, exact changes, publish public update, plays.
