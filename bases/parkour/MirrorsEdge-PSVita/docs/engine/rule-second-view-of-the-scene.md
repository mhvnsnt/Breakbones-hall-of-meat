---
title: Draw a second view of the scene into a picture of its own
kind: rule
scope: engine
status: host-proven
commits: [07973939, 4d8aa8536]
files: [src/vita/second_view.h, src/vita/render_second.cpp, src/vita/scene_lod_stream.cpp, src/vita/level_resident.cpp, src/vita/render.cpp, src/vita/gpu_scenes.h, tools/gpu_scenes.py]
games: [Mirror's Edge]
---
## Problem
UE3 draws scenes into textures: mirrors, portals, screens, and the small pictures that light a character. The renderer
could only draw what the camera of the player sees.

## Cause
The index buffer of a level holds the clusters that the main camera has chosen, at the detail that it needs. Another view
looks elsewhere. The clusters themselves are in memory that the GPU does not see.

## Change
`SecondView` is a matrix, an eye, a size of a pixel, a reach, and what is left out (moving things, blended surfaces). It
comes from a camera of its own (`second_view`), or from the camera of the player and a mirror (`mirrored_view`).
`SceneLodStream::look` walks the same clusters for it, chooses with the same rules (frustum, error, smallest size, towers,
draw distance), and copies the chosen indices into a list of the picture. It changes nothing of the main view. Moving
things keep their triangles in the main index buffer always, so they are drawn from there.

`Renderer::draw_second` draws the list into a picture of any size, before the scene of the same frame, with the programs of
the scene. When the list is too small for the view, the next picture takes coarser levels.

A mirror keeps its own points in place: a point of the glass has the same place in both pictures, so the glass reads the
picture where it stands on the screen. Its near side is the plane of the mirror, and what is behind it is cut.

`Renderer::ask_small_picture` asks for one picture of 32 by 32 that the processor reads when the GPU has finished. It
needs `small_pictures` before `Renderer::init`.

A record of `gpu_measure.flag` has room for `small` and `mirror` ([the measure](perf-gpu-scenes.md)).

A view straight down can ask only for what four lines from its eye meet (`SecondView::lines`), when only four pixels are
read. The picture below the player is made so (rule-character-light.md).

## Why it is safe
Nothing asks for a second view without its switch: no memory, no scene, no draw. `look` is const.

## Proof
`second_view_list_is_what_a_main_view_would_draw`: the same triangles as a fresh main view, in 24 directions, for levels that
fit one window of 65536 vertices and for levels that do not. `second_view_mirror_keeps_its_own_points_in_place`,
`second_view_mirror_shows_the_turned_world`, `second_view_eye_behind_the_mirror_keeps_the_usual_depth`. All files compile for the
Vita. No console run yet.

## Limits and reuse
No people, no particles, no flares and no marks are in a second view. The small picture is in the colour of the frame:
eight bits, cut at white, before the tone curve. `SmallPicture` says how to read it.
