---
title: Light people with the lamps of the levels around them
kind: rule
scope: engine
status: proposed
commits: [65028481, 5c9aa2b7, 0bbae5d6, c17fbdd3, a5d07aff, 31bd026f5, 07b6e29ae, 56722e642, 951a31773, 01cacd64d, 29a23bc1f, 4d8aa8536]
files: [src/core/character_light.h, src/core/character_light.cpp, src/core/me_scene_lamps.cpp, src/core/level_collision.cpp, src/vita/npc_light.cpp, src/vita/alice_file.h, src/core/material.cpp, tools/me_cook_characters.cpp, src/vita/me_sp01_vita.cpp, src/vita/me_characters.cpp, src/vita/render.cpp, shaders/tex_char_v.cg, src/vita/picture_below.h, src/vita/scene_app.cpp, tests/unit/test_character_light.cpp, tests/unit/test_second_view.cpp]
games: [Mirror's Edge]
---
## Problem
Everybody had the light of a sunny roof, in an office and in a sewer too. A white vest shone in a dark street.

## Cause
The renderer had one constant light for all characters. The PC works it out. Read in the executable: a pawn has a `DynamicLightEnvironmentComponent`. It sums the lights of the loaded levels at one
point into second order spherical harmonics, one set per colour.

- A lamp counts when it is enabled, when its lighting channels meet those of the mesh, and when the point is inside its
  radius (0x00ff1490). `CompositeDynamic` of the lamp takes the place of `Dynamic`. A mesh that names no channel gets
  `Dynamic` when it is attached (0x00d321a0).
- Its strength is `(1 - d²/r²)^falloff`, times the square of the cone for a spot, times the colour (`(byte/255)^2.2`, 0x0115e240, not the sRGB curve) and the brightness.
  The inner angle of a spot has the upper hand: the outer one is never less than .001 rad wider (0x00f62690).
- A lamp that casts shadows asks one ray (0x00ff11e0). The sky asks none.
- Lamps that stand are summed every 0.3 s, give or take a fifth, for somebody in the picture, and every 4 s for the
  others. Far from the eye of the player this wait is longer: by the distance over twice the radius of the bounds, between 1
  and 10 times (0x00ff5b40), asked again in every tick. The light goes to the new sum in a straight line and is there in
  the last tick before the next one (0x00ff29d0). Lamps that ride are summed in every tick (0x00ff58e0).
- The bounce adds a share of the light from the opposite side (0x00ff4b60): .2 for a pawn, .1 for the arms of the player.
- After the bounce comes `AmbientGlow`, the same from every side (0x00ff52fb). It is 0 by default. The maps set it on
  210 actors: 138 `InterpActor`, 64 `SkeletalMeshActor` and 8 `KActor`, up to a full 1.0 in the Mall.
- The result is drawn as one lamp in the main direction plus the rest (0x00ff4690).
  The PC skips that lamp when the squared length of the luminance direction is below 0.00001
  (0x00ff3eb6). This applies to the shadow too. An even sky stays entirely in the rest.

## Change
`CharacterLights` keeps the live light components of the loaded levels and does this sum. There is no cook and no file:
the lamps are objects of the levels already, so a scene that switches, fades, colours, widens or moves one is followed.

The vertex program shows `ambient + lamp * max(floor, n.direction)`. The rest of the light gives its mean to `ambient`
and its slope along the lamp to `lamp`. With `floor` -1 the same program shows the constant light of before.

Most of the price is not the length of a ray. A free ray of 400 units cost as much as one of 76,000 (.2 to .3 ms on the
Vita, computed from instructions), because outside of `World::tick` each query reads every mover of the level again. So:

- the rays are asked at the end of `World::tick`, where the list of the movers that the queries of the tick made still
  holds. A free ray fell from .2 to .3 ms to about .1 ms
- one ray in a tick for the lamps that stand, over everybody, and one for those that ride. A sum may take some ticks, and
  who waits longest goes first
- the places and radii of the lamps that stand are in a table of their own, asked eight at a time. Hundreds of lamps are
  loaded, a few are near
- lamps that ride are in a list of their own, because only they are asked in every tick
- a thing that leaves the picture keeps its light for 60 s, so it needs no whole sum in one tick when it comes back
- somebody who has moved less than 10 units keeps his answers for 2 s
- the collision world remembers what was in the way last for each lamp of each person, in a table of its own
- people outside of the picture are summed too, so that their light is ready when they come in

A weapon in a hand has the light of the pawn that holds it. A dropped one is an actor of its own, a `TdPickup`, and has the
light of the place where it lies, by the environment and the channels of its own mesh.

The materials of the guards and of the arms and legs of the player have a second light, the custom lighting "Southern
hemisphere" of the package. It adds `D * (clamp(edge-z)*desaturate(S, down) + share*clamp(edge+z)*desaturate(S, up))`, z
being the height of the normal. S is a picture of 2 by 2 pixels. The cooker writes edge, share and the two desaturations in
a row of the material that no section draws, and `vertex_shade` hands them to the vertex program. Eleven materials have it.

Every pawn takes that picture of its surroundings (SceneCaptureCharacterComponent), but only the start of the player's
pawn gives it to her materials (0x012b0920 calls 0x012bb280). A guard keeps the grey of the package, 128 of 255, which is
.216.

The picture of the player (`PictureBelow`) is straight down, 160 degrees wide, from 20 to 1000 below her, with 2 by 2
pixels. Four pixels are four lines, 2.836 to each side for one down. So we draw only the clusters and the moving things that a line meets, into
32 by 32 pixels of which four are read, and take their mean. A new one is made after a second and 245 units (0x00f96e70),
and the old colour goes over to it in half a second (0x00f9f092). Until the first one she has the grey of the guards.

COMPUTED for the Vita over the 366 pictures of the Flight route, the walk and the draws in one tick: .39 ms, at most .97.
Moving things and the GPU are not in these numbers. The log of the console gives the measured one (`player_picture us=`).
`player_grey.flag` gives her the grey for good.

It is OFF. `level_light.flag` on the console and `ME_LEVEL_LIGHT` on the host switch it on.

## Why it is safe
Without the light no picture is asked, and its target does not exist. The light reads the game and writes nothing into it. It has no part in the random numbers of the game.

## Proof
- `character_light_sphere_has_the_numbers_of_the_pc`: the sphere against its closed form.
- `character_light_of_today_is_the_same_in_the_new_program`: the constant light, 2,000 random sides of a body.
- `character_light_on_the_roof_is_that_of_the_pc`: a guard and the arms of the player on the roofs of the Edge, read in the
  memory of the PC game (the sum at +0x1fc of the light environment). Sun, sky, one lamp and the bounce: all 27 numbers
  within .0003 of a light of about 1. This case found that our colours used the sRGB curve: .6 %
  too little blue in the sun, and more for a darker colour.
- `second_view_below_the_player_reads_four_lines`, `second_view_of_four_lines_has_what_they_meet`: the four lines go
  through the middle of the pixels that are read, and every cluster that points along them are in is drawn. The pace, the
  fade and the mean of the pixels.
- `character_light_adds_the_second_light_of_a_surface`, `character_light_reads_the_second_light_of_the_materials`: the second
  light against its formula, and the numbers of the eleven materials in the package.
- `character_light_follows_the_lamps_of_a_level`: each lamp of three real levels is switched, faded, coloured, widened and
  moved, and the sum follows.
- `character_light_finds_what_is_in_the_way`: something in the way of the sun at eleven distances is found, with one ray
  in a tick from the body to the far end.
- `character_light_far_away_waits_longer`: the sums in a minute near, at 5 m and far away, the wait that ends when somebody
  comes near, and the straight line of the light.
- `character_light_leaves_out_no_near_lamp`: 2,084 places in three real levels, the same lamps in the same order as a test of
  every lamp, also after a lamp grew and after another one went away.
- `character_light_spreads_its_rays_over_the_ticks`: at most one ray in a tick, and the same light in the end as the sum
  at once.

The state of all actors and the skinned vertices are equal with and without the light on every tick of the Flight route, seeds 1 to 3.

COMPUTED for the Vita from the instructions of the host on that route, 17,387 ticks: the lamps cost .047 ms in the mean, .301
at the 99th percentile, .915 at most, and 183 ticks are over .3 ms. The longer wait far away took only 7 % of the sums
off (4,705 to 4,372): the people of this route are near, and a dear tick is one whole sum with its ray, not many sums.

## Limits and reuse
- The picture below the player is cut at white, 1 over the exposure. People and particles are not in it, and it has run on no
  console yet. No pixel of the PC has been compared with it.
- One place of the PC has been compared, on a roof in the sun. Two more were recorded in the Stormdrain and wait for a level
  on the disk. No picture has been compared since the second light.
- An older picture (guard in the last room of chapter 1) seemed to show guards too dark. It was not a fair test: he had
  walked since his light was made, and his place was fitted by eye.
- With level_light.flag, 0x00ed9170 tests the box of the mesh against the cooked planes of each light. Any exclusion wins.
  An empty inclusion list lets every box through. Of six lights with bUseVolumes, two spots have cooked planes.
  `character_light_volumes_include_and_exclude_pawn_bounds` checks both lists after package release, including a box crossing a plane.
- The ray passes through people. On the PC a guard can stand in the light of another.
- On the PC a thing whose bounds have not moved at all keeps its sum (0x00ff5b40). Ours is summed again, from kept rays. The
  radius is that of the mesh where the game keeps no bounds; without one the wait is the short one.
- The point is the place of the actor. On the PC it is the centre of the joined bounds of his components that use this light
  environment, and the channels are those of all of them together (0x00ff2810). At the measured place this moves a number by
  .015 at most.
- A mesh whose light environment is off meets the lamps by their own channels. The PC lights it per pixel, here it is lit
  like the others.
- The program has one lamp and one ambient colour. The curvature of the rest is lost.
- The crowd keeps the constant light.
- The shadow that a light environment throws on the floor is not drawn.
