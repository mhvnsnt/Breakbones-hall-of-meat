---
title: Televisions and computers of a level show their films
kind: rule
scope: engine
status: host-proven
commits: [7a1faf84, 9ce39a50, 2aca887b, 60db9a18, b557f915]
files: [src/core/screen_film.h, src/core/screen_film.cpp, src/core/me_training.cpp, src/vita/me_screen_films.h, src/vita/me_screen_films.cpp, src/vita/me_scene_material.h, src/vita/render.cpp, src/vita/scene_app.cpp, src/vita/me_main.cpp, src/core/thread_layout.cpp, tools/me_screen_frames.py, tools/me_screens.h, tools/me_diffuse_material.h, tools/me_sp01_cook.cpp, tools/deploy/recipes/cook.sh, tools/deploy/recipes/complete.py]
games: [Mirror's Edge]
---
## Problem
A television whose material shows a film was a blank surface: the cook refused the material (`non-2D texture`). A wall screen that turns four
pictures stood still on the first one.

## Cause
A `TextureMovie` holds a whole Bink film. The console has no decoder for it, and its H.264 player gives one film at a time, for the full screen.
The cook bakes a material into one picture, so it had no place for a second one.

## Change
- `me_screen_frames.py` takes each `TextureMovie` out of the player's packages and unpacks it with ffmpeg (`SCREENS` of the release recipe).
- The cook runs the graph of the material on each picture of the film, so the grid, the colour and the light behind the panel are in the
  picture and the shader does not change. All the pictures share one emission. The result is `<chapter>/screens/<hash>.film`: BC1 in the order of
  the GPU, only the blocks that changed (mean square over 4), in LZ4. The first picture has all blocks, so the loop needs no seek table.
- A material that no draw uses, `<path>@<slot>:FILM=<hash>`, follows the one of the surface and tells the renderer. Any material of any game that
  names a `TextureMovie` takes this way.
- `MeScreenFilms`: two pictures for each film, one thread for all of them (`ThreadRole::ScreenFilm`, core 2, the priority of the loads). The
  thread unpacks into the hidden picture; the renderer turns them when the GPU has finished its frame. Several surfaces share one film.
- Only while a surface with the film was drawn in the last frame. Out of sight, or in the pause, nothing is read and the film waits.
- `Play` (0x00f3e060), `Pause` (0x00f3e140) and `Stop` (0x00f3e200) of the scripts are obeyed. READ: Stop pauses and goes back to the first picture
  (BinkGoto to 1, 0x00f395e0). `AutoPlay` and `Looping` come from the object.
- A screen with a Cosine of the time gets one look for each of its pictures, `:TIME=<start>/<turn>`, found by running its graph every 0.25 s over a
  turn. The passage from one picture to the next has two looks. The clock is `WorldInfo.TimeSeconds`.
- `screens_off.flag` on the card switches the films off. boot.log says `ME screen_films=0/1` and one line for each film.

## Why it is safe
Without its file a screen keeps its first picture and the log says why. Zone E0 cooked with `--no-screen-times` in effect gave the same materials
as the release of g18. In E7, with and without films, one material differs: the television, which had no picture before.

## Proof
- MEASURED: zone E7 of the Flight has one film for its ten televisions (`Escape_St1_Lgts`): 512x256, 298 pictures, 15 a second, 7.2 MB on the
  card, 0.36 MB a second while in sight. 42 % of the blocks change from one picture to the next.
- MEASURED: nine pictures read back from the file against the film of the player. Each pixel is a straight line of the film in linear light, as
  the formula of the material asks; what is left is 0.013 rms, the steps of BC1.
- MEASURED: zone E0: the screen of RP&A shows its four slides, 5 s each, and comes back after 20 s. 12 more pictures of 5.5 KB.
- Both kinds of look are still there after `me_stream_cook` (Escape_St1_Lgts, Escape_Intro, Escape_Intro_Art).
- Tests: `screen_film*`, `thread_layout*`, and `test_a_screen_has_its_film` for the package.
- COMPUTED: 0.3 MB of memory for a film of 512x256, 128 KB of it read by the GPU.

The art package and its sequence package can each contain a forced export of one material instance.
Collect the scalar writes by full path, as the runtime does. Read the value separator after the equals
sign so that `OFF/ON` keeps its authored value. For a movie with scalar variants the film and scalars
share the look name. The renderer binds that film to the variant itself. A bare film tag still addresses
the original surface.

- READ in SP06 E5, `Factory_Arena_Spt` writes to 4944?4946, while the draws use 6082?6084 of
  `Factory_Arena`. See `decomp/g30-visual-rules.tsv` for hashes of both sources.
- MEASURED on the host with the exported positive Kismet writes, nine materials selected a lit look.
  The four CCTV files stayed byte-identical to the base cook. Each decoded to 225 pictures.
  The active computer film decoded to 303 pictures with 130 frame changes.
- Tests `me_material_states_arena_*` cover the forced exports, the scalar format and the film switches.

**Colour conversion of screen films**

Static PC textures use the PC sRGB table. A decoded movie and its overlays form one film stream and
retain the previous 2.2 transfer during that bake. Applying the PC table to the overlays alone still
changed all four CCTV hashes. With the composite kept together, the four 225-frame CCTV files of
SP06 E5 match the 2c757d9e cook byte for byte, including the film headers.

## Limits and reuse
- Not seen on a console. The objects of the console compile; nothing was linked. The time of the thread and of the card is not measured.
- On the PC the clock of Bink goes on out of sight, and it runs on real time. Here the film waits, so the place in the film differs. Accepted
  on 25 December 2026: it saves the card and the thread while nobody looks.
- After Stop the first picture shows. What the PC shows then was not read to its end.
- The fresnel term has its middle value, as everywhere in the cook. A reflection that depends on the eye is refused (the computer of the arena).
- The films of chapters 3, 8 and 9 take the same way but were not cooked. Chapter 6 E5 was cooked locally. The four views of one film (chapter 9) make a file each.
- The turning films of the loads are not here: `rule-films-over-the-screen.md`.
