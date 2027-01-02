# The horizontal bar of the tutorial. She jumps to it, takes it, and turn is pressed N ticks (1/30 s) after the first tick on the bar.
# Before each case she lets go, so that every case begins with a real take. The stick is free on the bar.
# Pressed after 9 ticks: the turn clip at the next tick. After 12: around at the next tick, without a clip. After 15
# and 18: the clip after the next way through the bottom.
ready boot 900 20
allow -
put - -7856 -4150 4950 16384
vel - 0 500 250
until t03_air 60 1 0 60
ticks t03_wait 8 0 0
press turn
ticks t03_turn 3 0 0
release turn
ticks t03_after 87 0 0
press crouch
until t03_off 40 0 0 2
release crouch
ticks t03_fall 6 0 0
put - -7856 -4150 4950 16384
vel - 0 500 250
until t06_air 60 1 0 60
ticks t06_wait 17 0 0
press turn
ticks t06_turn 3 0 0
release turn
ticks t06_after 87 0 0
press crouch
until t06_off 40 0 0 2
release crouch
ticks t06_fall 6 0 0
put - -7856 -4150 4950 16384
vel - 0 500 250
until t04_air 60 1 0 60
ticks t04_wait 11 0 0
press turn
ticks t04_turn 3 0 0
release turn
ticks t04_after 87 0 0
press crouch
until t04_off 40 0 0 2
release crouch
ticks t04_fall 6 0 0
put - -7856 -4150 4950 16384
vel - 0 500 250
until t05_air 60 1 0 60
ticks t05_wait 14 0 0
press turn
ticks t05_turn 3 0 0
release turn
ticks t05_after 87 0 0
press crouch
until t05_off 40 0 0 2
release crouch
ticks t05_fall 6 0 0
