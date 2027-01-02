# Natural starts from rest: no teleport between the settle and the walk, so
# Base and Floor are what the game itself left there. Ops: see sp00_stairs.tape.
ready  boot 900 30
allow  -
place  - 2989.5 -7900 5880 16384
ticks  rest_f 45 0 0
ticks  walk_f 50 1 0 -7300 1
place  - 2989.5 -7355 5800 -16384
ticks  rest_r 45 0 0
ticks  walk_r 45 1 0
place  - 2974.638 -7355 5810 -16205
ticks  rest_o 45 0 0
ticks  walk_o 45 1 0
# Stop on the ramp, then start again.
place  - 2989.5 -7355 5800 -16384
ticks  rest_s 45 0 0
ticks  walk_s 10 1 0
ticks  stop_s 40 0 0
ticks  again_s 40 1 0
