# Breakbones v167 upgrade wave — Jan 1 2027 — Muse Fringe

Owner: keep upgrading, decomps wired, physics better, quality up. v167 live, 10 plays.

## Exact v167 partials audited in spawn/game (head e781fa1a)
- Moving jack: `foot.js` jack sets `s.v=0`, car static; no relative-speed grab window.
- Window: locked smash is cue+shake only (`s.busted`, smash sound), no glass/shards/hand injury.
- Counter: fight driver punch is animation state, no reach/facing hit test.
- Throw: `TRAINING BILL` flat formula `75*9.81*1.51*12`, not ranked injury.
- IK: grip/plant targets calculated, rendered hand/foot never measured.
- Chapter 2: distance checkpoints, no collision venues/surfaces.
- Instancing: `city.js` planInstancing groups computed, then individual `spawn(o)`,
  fake frustum plane `[0,0,1,500]`, LOD by origin distance.

## Bases pulled actual files (MIT, bases/upgrade-v167/)
- pmndrs/cannon-es `dd971c4a` ContactEquation + RaycastResult + LICENSE
- gkjohnson/three-mesh-bvh `5ea9ded9` MeshBVH + LICENSE (venue collision)
- mrdoob/three.js `631b2cba` InstancedMesh + LOD + LICENSE

## Wired proven — src/upgrade-v167/upgradeV167.mjs, gate PASS 18
- movingJack: relative speed grab <=3.2 m/s, chase to 7, too fast refused;
  locked phases smashWindow/reachLock, heat witness+locked+moving, car coasts.
- windowSmash: strike KE vs tempered threshold 7.5J, shards, laceration bill, grip penalty.
- counterAttack: reach 1.45m + facing dot >=0.55 hit test, guard blocks, whiff recovery 540ms.
- rankedThrow: impact velocity/KE/avg force/peak g, bone thresholds, bill counts ranked,
  grass softer than asphalt.
- measureRenderedIK: scores ACTUAL rendered joint world positions; pass hand median
  <=30mm worst <=60, foot worst <=25, slide <=10. Bad sample fails gate.
- VENUES rooftop-gap/parking-deck/sponsor-yard collision boxes, floor/slope/surface,
  landing bill scale by surface.
- instancingPlan: 72 towers -> 6 draw calls (key x tier batches), frustumVisible real
  camera cone+far culling replaces fake plane.

## Gaps plain
Repo gate is model proof. Spawn film must prove: moving jack pull-out, window shards,
counter connect/block, ranked throw bill on receipt, rendered IK close-up numbers
from engine samples, chapter 2 venue collisions, boot city no pop-in instanced.
