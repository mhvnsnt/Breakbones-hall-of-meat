# Image check of cooked scenes

`me_image_check` shades a cooked scene from cameras of the PC game and compares
each surface with the capture taken there. It names the material that is wrong,
and what is behind it when the surface is transparent.

    me_image_check --scenes <chapter dir> --captures <private dir> \
      --cameras tools/image_check/flight_office.tsv \
      --exceptions tools/image_check/flight_office_exceptions.tsv --report out.tsv \
      --data <game data> --plain <dir with <zone>/plain> --chapter SP01b

Exit code 1 means a surface is further from the PC than 0.15 of the display
range, or 0.03 worse than its exception. Exit code 2 is an input error.

* `flight_office.tsv` holds the cameras. The exposure and the exponent of the
  last two columns were read from the tone mapping pass of the PC game while it
  drew the capture. The captures are game images and stay out of the repository.
  The field of view is 90 degrees. It was 85.424, that of the player, until 25 December 2026: the edges of the
  captures fit ours at a scale of 1.05 to 1.10 then, and at 1.00 on average now. Thin surfaces were compared with their
  neighbours. With this and the gain of the bake the exceptions went from 89 to 50, ten of them new. A shift of 1 to 20 lines remains.
* `flight_office_exceptions.tsv` is **debt, not approval**: the surfaces that
  were still wrong when the check was added. The list should only shrink.
  `--freeze <file>` writes a new one and keeps the known reasons.
* `flight_end.tsv` and `flight_end_exceptions.tsv` do the same for the end of
  Flight (zones E6 and E7): the corridor and the doors before the lift, the
  office after it, and the plaza.
* The report ends with the materials that no camera has seen.

## What it does not prove

It reads the cooked colours, light and blending on the PC. It does not run the
GXM shaders, so captures of the console are still needed. It has no sky, normal
maps, specular, reflections, dynamic light, particles or bloom.

With `--data` each pixel gets the haze toward the sun, then the colour curve of the PC game: the tone mapping,
desaturation and curve of the volume that holds the camera, by the code that `me_path_view` uses (`tools/me_view_grade.h`).
The game adds the haze after the scene, by the depth of the solid surface behind the pixel. The exception lists hold only
with both, and the last line of the output says if they were there. In E6 and E7 the curve raises the contrast a lot.
The same cook on 28 December 2026:

| List | | Mean gap | Surfaces over 0.15 |
|---|---|---:|---:|
| `flight_end`, 148 surfaces | without | 0.113 | 37 |
| | curve | 0.071 | 20 |
| | haze and curve | 0.059 | 16 |
| `flight_office`, 81 surfaces | without | 0.095 | 15 |
| | curve | 0.081 | 8 |
| | haze and curve | 0.081 | 8 |

The haze explains the dark front on the left of `st1_plaza`: four of its five materials went from 0.158 to 0.248 down to
0.004 to 0.015. The curve also showed surfaces that had passed without it. Their reasons give both colours, and say
"not explained" where nobody knows the cause.

Decals go through the functions of the console (`src/vita/decal.h`): its curve, its two kinds and its pull toward the
eye. The rows of a decal judge the decal and the surface under it together: when that surface is an exception, look at it
first.

## Proof that it catches bugs

| Cook of the Flight office | Red surfaces of 73 |
|---|---:|
| Wave 2 (`49e3729a`): black windows, unlit frosted glass, wrong light | 53 |
| Windows and frosted glass fixed | 46 |
| Light maps decoded as sRGB as well | 25, all listed as exceptions |

## The end of Flight

Distance to the PC, 0 to 1, in the cook of 2026-12-22 before and after the
material fixes of `me/fix-flight-materials`. 73 of 139 surfaces were red, 56 of
138 are now.

| Surface | Camera | Before | After |
|---|---|---:|---:|
| White door before the lift | `r1_white` | 0.538 | 0.018 |
| Office door | `st1_office` | 0.864 | 0.048 |
| Red door | `r1_door1` | 0.522 | 0.147 |
| Red painted bricks before the lift | `r1_lift2` | 0.520 | 0.262 |
| Black pipes | `r1_slc` | 0.623 | 0.250 |
| Blue wall of the plaza | `mall3_90` | 0.349 | 0.058 |
| Police car | `car25_90` | 0.234 | 0.060 |
| Security camera | `cam12_180` | 0.390 | 0.067 |
| Roof without light | `st1_roof` | 0.551 | 0.031 |
| Frame of the lift door | `r1_lift` | 0.486 | 0.546 |

The last row is not a fault of the doors: the lift is open in the capture and shut in the scene. It is .299 since moving
meshes follow the mean of a cheap light environment.

## A camera that moves

A still camera at full detail cannot show a fault that comes and goes. `me_path_view` follows a path through the cooked
scenes with what the console would draw at each step: the same vertices, draw list, levels of detail, index uploads,
mips and 8-bit blending. It compares every step with full detail and, when a capture has the name of the camera, with
the PC game.

    me_path_view --scenes <chapter dir> --cameras path.tsv --report out.tsv \
      [--captures <private dir>] [--pictures <dir>] [--threads 6] \
      [--data <game data> --plain <dir with <zone>/plain> --chapter SP01b]

* `path.tsv` has the columns of `flight_office.tsv`: zone, name, x, y, z, yaw, pitch, field of view, exposure,
  exponent. Put the rows in the order of the walk, about 25 units apart: the levels of detail depend on the steps
  before.
* With `--data` the picture goes through the grade of the volume at the camera. Use it for every comparison with the
  PC, above all in E6 and E7.
* `--pictures` writes what the console shows (`ours`), full detail (`full`), the light alone (`light`), and beams with
  the exact depth (`depth`).

The report has one row for each surface whose hue differs by more than .06 on 40 pixels: camera, `full` or `pc`, draw,
material, light map, levels with their pixels, both colours, both lights and the worst place. The row `added` tells how
far the pixels under additive light are from the PC, and how far measured rooms are from the depth.

`--wear ElevatorAd` (a part of the path of a material) shows each surface that Kismet can change with that material on.

`--surfaces table.tsv` writes one row for each view and material: the mean colour of the PC, ours with the grade, with the light of
the air, without the grade, and by how much its light would have to grow to reach the PC. Use it to judge brightness.

Exit code 1 means a level of detail changed a colour. Differences from the PC never fail the run: a surface in another
place, a sign or a screen that is not cooked, bloom and blur count as well.

## What the beams of light cost

`me_beam_cost` takes the same geometry and counts the pixels of every beam: screens, layers, pixels without light and
their reason. It also puts the beams on the 8-bit frame twice, with the first programs and with the present ones, and
gives the difference in steps. A run with `ME_ROUTE_TICKS=1` writes the cameras.

    me_beam_cost --scenes <chapter dir> --cameras TABLE.cameras.tsv [--threads 1] [--seconds 0] [--backs 1]

It counts pixels. It says nothing about the time of the console.
