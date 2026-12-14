# Breakbones in FiveM — the plan

Boss order 2026-12-14: the same game definitions travel to FiveM. That is
what `public/data/` is for — poses, scoring, bones and spot layouts as
plain data files that the web game and the FiveM version both read, so the
two versions can never drift apart. This file says what carries over, what
doesn't, and the order we build it in. Plain words, complete picture.

## What carries over (same data, new host)

- **Spot layouts → props placed in the GTA world.** Each piece in a spot
  file (`ramp`, `quarter`, `rail`, `stairs`, `ledge`, `platform`, `wall`,
  `crate`, `barrel`, `ring`, `launcher`, `spawn`) maps to a GTA prop or a
  small set of props. The client reads the spot JSON, picks an anchor
  point in Los Santos (a rooftop cluster, a plaza, a highway stretch),
  and places every piece at anchor + its x/y/z with its facing and scale
  using `CreateObject`. Rings become glowing hoops you fly through;
  launchers become boost pads. Player-built spots from web BUILD mode
  save in the same format, so a spot built on the phone can be dropped
  into FiveM as-is.
- **Poses → animation + ragdoll shove.** The 13 bail poses (4 cardinal
  Skate poses flagged in `poses.json`) become: play the closest GTA
  animation for the body shape, then hand the body to GTA's ragdoll with
  a force push so the fall still feels physical. The pose list, names and
  style points are identical; only the body mechanics underneath change.
- **Scoring, bill and combo → server decides.** `scoring.json` loads on
  the server: four buckets (Points / Body Damage / Style / Objects), the
  5-second combo window, pose hold 0.8s for 1500, gesture 750, and the
  multiplier rules (+0.4x per break, +0.3x pose held through a break,
  +0.5x per smashed prop). The client reports events ("broke left femur",
  "held cannonball", "smashed crate"); the server adds it up. That keeps
  scores honest in multiplayer — a cheater's client can't invent a bill.
- **Bones → damage zones.** The 13-bone table (name, category, hospital
  cost, break impulse) maps onto GTA's body zones: head, neck, chest,
  spine, pelvis, each arm, each leg. Hard impacts on a zone add damage;
  bruised at 20, broken at 50, bill charged at the break — same numbers
  as the web game, straight from the shared file.
- **Gestures → animations.** Shaka, horns, wave, point, fist pump are
  taunt animations fired while bailed (RT), worth 750 style points each.
  GTA has close matches for all five in its animation library.

## What does NOT carry over

- **The web code itself.** No React, no Three.js, no our ragdoll solver.
  FiveM runs Lua/JavaScript against GTA's engine; the game logic gets
  rewritten against GTA's tools, guided by the shared data. The data is
  the contract, not the code.
- **The GLB girls as-is.** Laura, Karlach and Baker can't just be dropped
  in as web models. In FiveM they become streamed peds: the model has to
  be converted to GTA's ped format (skeleton, skinning, textures) and
  streamed by the resource, or we start with GTA peds dressed to match
  and convert the real girls as a later step. This is the biggest single
  chunk of work in the whole layer.
- **The exact ragdoll feel.** Our web body is muscle-driven — poses pull
  limbs, broken bones go weak, she protects her head. GTA's ragdoll is
  GTA's: stiffer, its own joint limits, its own get-up. We tune forces
  and animation blends to get close to the Hall of Meat feel, but it will
  read as "GTA body doing Breakbones rules", not a pixel copy. Push-off
  (A on ground contact while bailed) and held slow-mo (hold LT) carry
  over as inputs; how the body answers is GTA physics.
- **Menus as web pages — actually, half carries.** FiveM's UI (NUI) is
  literally a web page inside the game, so the picture-card menus can be
  rebuilt in the same style. The code is new, the look travels.

## Resource shape (how the FiveM version is packaged)

One resource, `breakbones`:

```
breakbones/
  fxmanifest.lua        -- declares the resource, its scripts and files
  shared/               -- THE SAME data files as public/data/
    poses.json
    scoring.json
    spots/rooftops.json
    spots/plaza.json
    spots/highway.json
  client/               -- runs on each player's game
    main.lua            -- bail/pose/gesture input, ragdoll control
    spots.lua           -- reads spot JSON, CreateObject prop placement
    hud.lua             -- Hall of Meat card, combo, bill (NUI page)
  server/               -- runs on the server, the referee
    scoring.lua         -- buckets, combo window, multiplier, bill
    bones.lua           -- damage zones, bruised/broken, costs
  stream/               -- converted ped models (the girls), later step
```

The `shared/` JSON is copied from `public/data/` — one source of truth in
this repo, copied in at packaging time, never edited in two places.

## Build order

1. **Data first (done, this lane):** `public/data/` — poses, scoring,
   bones, three example spots, schema docs. Web BUILD mode and FiveM both
   build on these files.
2. **Skeleton resource:** fxmanifest + shared JSON loading on client and
   server, one spot (plaza) placed as props at a chosen Los Santos anchor,
   spawn + bail + ragdoll working. Proof: fall through a ring, land, get
   up.
3. **Scoring referee:** server-side buckets/combo/bill from
   `scoring.json`, Hall of Meat card on screen. Proof: a bail that breaks
   a bone and shows the bill, same numbers as web.
4. **Poses + gestures:** 13 poses mapped to animations + ragdoll force,
   5 gestures on RT, push-off and held slow-mo. Proof: hold a cardinal
   pose through a crash for the style bonus.
5. **All three spots + BUILD spots:** rooftops and highway anchors,
   player-built spot files loading in FiveM.
6. **The girls:** convert Laura/Karlach/Baker to streamed peds (or
   dressed GTA peds first if conversion stalls — game playable either
   way, real girls land when converted).
7. **Multiplayer layer:** shared spots, other players watching bails,
   leaderboards off the server scoring.

Nothing here waits on the web game being finished — the data files are the
bridge, and they're in. Web and FiveM grow side by side off the same
rulebook.
