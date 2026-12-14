# Breakbones game data — one set of definitions, every version of the game

These files are the game's rulebook in plain data. The web game reads them
from the site (`data/poses.json` etc., served by GitHub Pages with the rest
of `public/`). The FiveM version ships the **same files** inside its
resource as shared data — same poses, same scoring, same spots, no
re-typing and no drift between versions. Change a number here, both games
change. See `FIVEM_LAYER.md` at the build root for the FiveM plan.

All files carry `"version": 1`. If a field ever changes meaning, bump the
version; readers should refuse a version they don't know rather than guess.

## poses.json

Three lists. Every entry: `id` (stable machine name, never rename),
`name` (what the player sees), `kind`, `stylePoints` (Style bucket points
for holding it, see scoring.json).

- `poses` — the 13 bail poses (Hall of Meat body shapes while falling).
  Extra field `cardinal`: `true` on the 4 classic Skate poses —
  Spread Eagle, Cannonball, Torpedo, Coffin. These are the ones bound to
  the four stick directions; the rest are extras.
- `grabs` — 9 grabs: 6 skate grabs (`kind: "skate_grab"`: Indy, Melon,
  Method, Stalefish, Tail Grab, Nose Grab) and 3 bike grabs
  (`kind: "bike_grab"`: One Hand, Seat Grab, Tire Grab).
- `gestures` — 5 taunt gestures (`kind: "gesture"`): Shaka, Horns, Wave,
  Point, Fist Pump. Fired while bailed; worth 750 style points.

## scoring.json

- `buckets` — the four Hall of Meat score buckets: `points` (raw stunt
  points), `body_damage` (the hospital bill — the headline), `style`
  (poses/grabs/gestures), `objects` (destructibles smashed).
- `combo.windowSeconds` — 5. Keep scoring inside the window and the combo
  (and multiplier) stays alive; let it lapse, or settle, and it banks.
- `pose.holdSeconds` — 0.8, how long a pose must be held to count.
  `pose.points` — 1500. `gesture.points` — 750.
- `multiplier` — starts at 1.0x. `boneBreakBonus` +0.4x per broken bone;
  `poseHeldThroughBreakBonus` +0.3x and `poseHeldThroughBreakPoints` 2500
  for holding a pose through a break; `destructibleSmashBonus` +0.5x and
  `destructibleSmashPoints` 5000 per smashed prop;
  `boneBreakScoreFactor` 1.5 (a broken bone scores its hospital cost ×1.5
  into Points). `rules` repeats these in plain words for menus/HUD copy.
- `damageThresholds` — per-bone damage runs 0–100. `bruised` at 20,
  `broken` at 50. The bill is charged once, at the moment of the break.
- `bones` — the 13-bone table, copied exact from `INITIAL_BONES` in
  `src/physics/ragdoll.ts`: `id`, `name`, `category`
  (head/torso/arms/legs), `cost` (hospital dollars), `breakImpulse`
  (impact strength needed to break it). If the code table ever changes,
  this file must change with it — they are the same table in two places
  until the web game loads this file directly.

## spots/*.json — spot layouts

One file per spot. Exactly this shape:

```json
{ "version": 1, "name": "Skate Plaza", "theme": "plaza",
  "pieces": [ { "id": "p1", "type": "spawn", "x": 0, "y": 0, "z": 34, "rotY": 180, "scale": 1 } ] }
```

- `name` — display name. `theme` — look/kit selector (`rooftops`,
  `plaza`, `highway` so far); the reader picks materials/props by theme.
- `pieces` — every placed thing. Fields: `id` (unique in the file),
  `type` (below), `x`/`y`/`z` in metres from the spot origin
  (y is up; a piece sits at that height), `rotY` facing in degrees
  (0 = facing -z, the direction the example lines run; 180 = facing +z),
  `scale` size multiplier (1 = standard piece).
- Piece types: `spawn` (exactly one; where the player starts, `rotY` =
  starting facing), `ramp` (launch/kicker ramp), `quarter` (quarter pipe),
  `rail` (grind rail), `stairs`, `ledge`, `platform` (flat deck/roof),
  `wall`, `crate` and `barrel` (destructibles — Objects bucket),
  `ring` (fly-through score ring, floats at its x/y/z), `launcher`
  (boost pad that throws the player along its facing).
- Coordinates are local to the spot, plaza-scale (within ~120 m). Each
  host places the whole spot at its own world anchor: the web game builds
  meshes at these offsets, FiveM spawns props at anchor + offset.

The three shipped examples are real playable lines, spawn to finish:
`rooftops.json` (roof gaps, rings, a launcher, drop to the street),
`plaza.json` (quarters, rails, ledges, stairs, launcher), `highway.json`
(vehicle-bail line: launcher over the lanes, crates/barrels to smash).
Player-built spots from BUILD mode save in this same format.

## How each version reads these

- **Web (now):** files live in `public/data/`, so Pages serves them next
  to the game. Load with `fetch('data/poses.json')` etc. (relative path —
  the game runs from a sub-path on Pages).
- **FiveM (later):** the same files go in the resource's `shared/` folder
  and are listed in `fxmanifest.lua` under `files` + `shared_scripts`
  (or loaded with `LoadResourceFile`). Client uses spots/poses to place
  props and pick animations; server uses scoring.json so the bill and
  combo are decided server-side and can't be faked by a client.
