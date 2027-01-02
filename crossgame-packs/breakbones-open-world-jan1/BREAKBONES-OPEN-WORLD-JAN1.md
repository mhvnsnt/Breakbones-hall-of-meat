# Breakbones open world, missions, retail menus — Jan 1 2027

Owner Jan 1 22:22 CST: different areas, different missions, go to the
missions Skate/GTA way, decomps for open-world mission systems wired
together, RPG/story/customization, real game menus with previews of
the sets being picked, nothing obscuring the screen, no terminal
screens or text dumps, commercial retail quality. Signed Muse Fringe.

## Audit exact (v167 spawn/game, main 07d5989e)

- Levels: 8 route names in routes.js (TRAUMA ROW, SWITCHBACK, ICU
  EXPRESS, PINBALL, THE GAUNTLET, BLIND SIDE, SPLIT DECISION, LAST
  CALL) but one corridor course with obstacle lines swapped; city.js
  72 towers around it. Same level repeated, owner called it right.
- Story: 7 chapters / 21 missions data in story.js, chapter 1-2
  playable in rise.js as full-width button stacks (340px rows, text
  list), chapter 2 spots are z-distance checkpoints on the same
  corridor, chapters 3-7 generic bill completes missions[0].
- Menus: studio.js ARENA/LEVEL/MUSIC/RIG/CREW panel is a 342x328
  opaque box (#080812de backdrop) with mesh/triangle counts as text;
  team.js Rider Files is a 338x416 opaque panel (#08091af5) covering
  the rider being customized; shop.js dress() does preview on the
  avatar (keep that), rise.js story is a text dump list. No world
  map, no mission markers, no minimap blips, no fast travel, no
  districts to travel between.

## Wired (src/open-world/openWorld.mjs, gate PASS 32)

- Bannon City: 9 districts (8 route names become real areas with own
  surfaces/services/rides/look + Moon Exhibition Site), district
  graph 13 links, Dijkstra travel routes (trauma-row to blind-side
  610m via last-call), districtAt lookup, streaming rings reuse
  existing 160/120/560 manager.
- All 21 story missions placed as world markers in 8 districts
  (chapter ids match story.js exact): go to marker within 6m to
  start, abandon/fail back to free roam, complete pays RPG reward
  (xp/style/vehicleSkill/parkour/respect/heat) and unlocks district
  fast travel. Fast travel visited-only, never mid-mission.
- 27 repeatable side activities (spot-check, bail challenge, photo
  spot per district, tiers) so free roam always has a destination.
- Minimap blip: bearing/distance/edge clamp GTA radar shape.
- Retail menu standard MENU_RULES + validateMenuLayout gate: preview
  at least 45% of screen, panel at most 38%, backdrop alpha at most
  0.55, max 12 text lines, 42 chars/line, font at least 13px, real
  rider/outfit-set/deck/vehicle/arena preview required, monospace
  terminal and square-crop banned. Canonical layouts customization/
  shop/garage/worldMap/story all pass; old terminal dump layout
  rejected with 7+ errors in gate.

## Decomp/base mapping

Already in repo: gta4-reversed MIT + openRAGE (mission markers,
free roam between missions, district streaming, radar blips),
skate3recomp BSD-3 + sk8pcport study (spot challenges, film-a-line,
sponsor at spots, session markers), Mirror's Edge GPL study only
(rooftop route lines). No GTA VI code held or claimed, no retail
assets, names/looks are Breakbones own.
Pulled actual files this wave, bases/open-world/, manifest 52 to 54:
three-pathfinding MIT b55cd7e8 (navmesh A*/channel funnel, 9 files),
yuka MIT 10591304 (graph Dijkstra, goals, FSM, 10 files).

## Savi build order (proof film)

1. Free roam spawn Trauma Row, minimap blip to meet-13 marker, walk/
   board to it, marker beam + prompt, mission starts in world.
2. Travel Trauma Row to Pinball Bowl on board/vehicle, district name
   card small corner, streaming no pop-in, spot-check side activity.
3. World map menu: map preview big, mission list rail, fast travel
   to visited district only.
4. Customization menu rebuilt to MENU_LAYOUTS.customization: rider
   preview big right turning, outfit set preview on body, rail left,
   stat bars, game visible behind. Same for shop/garage/story.
5. Chapter 3 marker in Split Decision Yards, garage menu vehicle
   preview. Publish update, proof film boot to free roam to marker
   to travel to menus, no burned labels.

Gaps plain: repo gate is model proof, Spawn wiring/film decides;
district geometry/collision per area is Savi build work from existing
venue/course pieces, not claimed done here.
