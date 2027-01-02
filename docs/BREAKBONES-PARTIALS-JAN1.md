# Breakbones partials completion — Muse Fringe, Jan 1 2027

Owner 23:10 CST: anything partial keep working using decomps from
main games mentioned (GTA 5/6, Skate/Hall of Meat, Euphoria, Killer
Bean/Max Payne/Dead to Rights, FlatOut, BeamNG/Rigs of Rods).

Partials closed in repo model (`src/partials/partials.mjs`, gate
PASS 31), Spawn wiring/film via Savi owed:

- **Stick pose selection**: radial deadzone 0.12 rescaled
  (three-gamepad-controls MIT vendored `bases/partials/`, head
  394fc585), 8-way sector + 6° hysteresis, Skate cardinals exact
  Up Cannonball / Down Spread Eagle / Left Torpedo / Right Judo
  Kick, release = flail.
- **Grip IK**: two-bone solve, reachable error <1mm, unreachable
  named, gate median ≤30mm / worst ≤60mm (v188 188/256mm sample
  fails gate, as it should), settle 120ms.
- **Plane** (helicopter existed, plane did not): GTA flight
  registry W/S throttle, A/D yaw, stick pitch/roll, G gear;
  stall 28 m/s, cruise 85, max 140, parachute eject ≥60m,
  nose-in high-energy = totaled-risk, shallow = survivable bill.
  FlightControls GPL-3 registry only, no code vendored.
- **Damage deformation**: morph weights dent/swell/twist/
  protrusion per region (true skin deformation targets, not
  attached meshes), GTA V ped damage + Blade & Sorcery registry.
- **Fingers/toes**: 20 individual digits, own thresholds
  (finger 220N, toe 420N), bruise/fracture/compound/sever each,
  never shared nearby data.
- **Sever**: clean separation, piece independent physics body
  with spin, stump cap, head-off ranked / shredded Totaled
  ruling unchanged.
- **Districts**: 9-district 3x3 grid (not one compressed road),
  district lookup by position.
- **Minimap**: plotted blips heading-rotated, range 400m,
  edge-clamp (not distance list only).
- **Venues**: AABB collision + surface per venue.
- **Renderer**: 72 towers → 3 instanced batches, real frustum
  culling, LOD 60/140/500, pixel cap 1.5, shadow 1024/60m,
  settings applied flag, pop-in counter.

Gaps plain: repo gate model proof; Spawn geometry/IK fit/film
decide quality. No GTA VI decomp/leaked code held or used.
Zero deletions. — Muse Fringe
