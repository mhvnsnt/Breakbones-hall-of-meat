# The part of sp00_walk_cases.tape that the regression test replays: no start
# inside a wall, and none that needs an exact contact distance under a moving
# pawn. Segments after `place` and a settle involve no teleport at all.
ready  boot 900 30
allow  -

# Idle on the plank's last bevel (after a `put`).
put    - 2814.336 -7623.661 5874.436 16384
ticks  bevel_idle 20 0 0
# Railings, the four lanes of the unit test.
place  - 2814.336 -7770 5900 16384
ticks  rail_a_settle 45 0 0
ticks  rail_a_rest 34 1 0
ticks  rail_a_back 18 -1 0
place  - 2820 -7770 5900 16384
ticks  rail_b_settle 45 0 0
ticks  rail_b_rest 34 1 0
ticks  rail_b_back 18 -1 0
place  - 3014 -7770 5900 16384
ticks  rail_c_settle 45 0 0
ticks  rail_c_rest 34 1 0
ticks  rail_c_back 18 -1 0
place  - 3060 -7770 5900 16384
ticks  rail_d_settle 45 0 0
ticks  rail_d_rest 34 1 0
ticks  rail_d_back 18 -1 0
# The drop off the end of the plank.
place  - 2957.7 -7595.54 5920 -16384
ticks  plank_drop_settle 45 0 0
vel    - 0 -440 0
ticks  plank_drop_rest 12 1 0
# 25 units inside the roof, no input (after a `put`).
place  - -2120 -7886 5890 0
ticks  sunk_settle 45 0 0
put    - -2120 -7886 5825 0
ticks  sunk 40 0 0
# Run off the ramp.
place  - -940 -7886 5970 0
ticks  cover_settle 45 0 0
until  cover_run 60 1 0 2
# Land on the plastic cover from clear air (after a `put`), then slide off it.
place  - -940 -7886 5970 0
ticks  clear_settle 60 0 0
until  clear_run 60 1 0 2
put    - -381.5 -7886 5514 0
vel    - 410 0 -1200
setf   EnterFallingHeight 5876
ticks  clear_land 18 1 0
# The same with crouch pressed two ticks after the landing.
place  - -940 -7886 5970 0
ticks  crouch_settle 60 0 0
until  crouch_run 60 1 0 2
put    - -381.5 -7886 5514 0
vel    - 410 0 -1200
setf   EnterFallingHeight 5876
ticks  crouch_land 2 1 0
press  crouch
ticks  crouch_held 6 1 0
release crouch
ticks  crouch_off 9 1 0
# The hard landing misses the cover. Last and short: the fall becomes fatal.
place  - -940 -7886 5970 0
ticks  clear_hard_settle 60 0 0
until  clear_hard_run 60 1 0 2
put    - -381.5 -7886 5514 0
vel    - 410 0 -1200
setf   EnterFallingHeight 6110
ticks  clear_hard 10 1 0
