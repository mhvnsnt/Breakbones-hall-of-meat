---
title: The small films turn while a level loads, with the words of the game's script, drawn by a thread without the GPU
kind: rule
scope: engine
status: host-proven
commits: [ae96234e, 2588c2b3, 12829d8f, 2d2f5d7e]
files: [src/core/screen_film.h, src/core/screen_film.cpp, src/core/screen_ink.h, src/core/screen_ink.cpp, src/core/ui/loading_words.h, src/core/ui/loading_words.cpp, src/core/ui/widget_text.cpp, src/core/thread_layout.cpp, src/vita/me_loading_film.h, src/vita/me_loading_film.cpp, src/vita/render.h, src/vita/render.cpp, src/vita/me_main.cpp, tools/me_cook_loading_film.cpp, tools/deploy/recipes/cook.sh, tools/deploy/recipes/complete.py]
games: [Mirror's Edge]
---
## Problem
While a level loads the PC turns a small film: red figures that fight on a white ground. Ours showed a still page with a word.
Over the film the PC writes LOADING and a hint, and LOADING CHAPTER over a story film. Ours wrote one word of its own.

## Cause
The film player of the console needs megabytes that the level wants at that time, and the renderer does not exist during a load.

## Change
- The cook writes the film as pictures of BC1 in rows, only the blocks that changed, in LZ4: the file of the
  [televisions](rule-films-on-surfaces.md) with the flag `kScreenFilmRows`.
- `MeLoadingFilm` is one thread (`ThreadRole::LoadingFilm`, core 2, the priority of the loads). It reads a picture and draws the changed blocks
  straight into the picture on the display. It asks nothing of the GPU, so it goes on while a renderer ends and the next one starts.
- `LoadingFrame` holds that picture between two renderers and owns the film. The renderer that takes the picture takes the film too, and ends it before its
  own first picture. A second `show_loading` in between lets it go on.
- READ: the start of the program shows the film for no map, `LoadingSimple` (0x011c5ac0); every other load, also the way back to the title,
  takes `LoadingFaith01` to `03` by a dice (0x011c6a70).
- `loading_films_off.flag` on the card gives the still page back.

- A title without its city makes a new plain renderer: the loading frame has taken a picture of the first one, and only a new one adopts it
  and ends the film. The page of a chapter that is not there adopts it too, and the end of the program stops the film.

The words:
- The game's own script `TdGameEngine.OnLoadLevel` runs before the level is left. It picks the hint and reads the text in the player's language.
  We only made its natives: `AddOverlay` (0x00b09cd0), `AddOverlayWrapped` (0x00b09f50), `RemoveAllOverlays` (0x00afd500).
- READ: `place_overlays` puts the letters where 0x00ac6370 does; the lines of the hint break as in 0x00c3daf0. A text without a colour is black.
- `ScreenInk` mixes the letters into the picture, block by block. The film writes each block once, with its letters: they never blink.
- The still page takes the same words, so they stay when the films are off. The word of ours is left for a page without any of the two.
- The dice of the hint does not move the game's own row of chance: the state is put back.

## Why it is safe
A film that is not there leaves the page with its word. A damaged one stops where it is, and the log says why. The thread has ended before the memory of
the picture is given back: `reset`, the destructor and `shutdown` all wait for it.

## Proof
- `screen_film_in_rows_draws_over_the_screen`: nine pictures over the turn of a film, each pixel, and nothing outside.
- `screen_film_refuses_a_damaged_file` and the other cases of `screen_film`.
- MEASURED: the four films of the player cooked and read back on the host.
- `test_release_complete.py`: a package without such a film is red.

- `test_the_script_writes_over_the_film_of_a_load`: the three kinds of load, red without the natives. Green with the other 33 walks (36e76e55).
- `screen_ink_mixes_the_letters_over_the_picture`, `screen_film_keeps_the_words_over_each_picture`, `ui_paragraph_breaks_at_spaces_and_inside_a_long_word`.
- MEASURED against the function of the PC (`tools/ui_text_bench`, kind `L`): 12,300 texts in the Latin languages and 600 in each of eight others, all the
  same bit for bit.

## Gain
| Case (MEASURED on the host, 960x544, 30 pictures a second) | Card | Read each second | Memory of the heap |
| --- | --- | --- | --- |
| `LoadingFaith01` to `03` | 3.5, 2.3, 2.3 MB | 0.62 to 0.78 MB | 0.33 MB |
| `LoadingSimple` | 0.05 MB | 0.03 MB | 0.27 MB |

At 15 pictures a second the reads are 0.36 to 0.44 MB.

## Limits and reuse
- The film fills the screen here. The PC leaves a bar of 2 lines at this size.
- LOADING CHAPTER stays for the whole story film: ours plays it before the load. The PC removes it when the level is there.
- Not seen on a console, and it can make a load longer: the film reads the same card. Compare one load with and without the flag. If it costs, cook
  the films with 15 pictures a second.
- The film can tear: it is drawn into the picture on the display, after the start of the blank.
- A wait inside a level, for a zone, keeps its word on the picture.
