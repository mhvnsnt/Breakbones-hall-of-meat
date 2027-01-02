# The cases behind the walking tests that failed in
# tests/unit/test_me_walking_collision.cpp. Two kinds of start:
#   *_rest  settles, then walks on with no teleport in between;
#   *_raw   settles, then `raw`: like the unit test's own pose write, it changes
#           Location and keeps Base and Floor;
#   others  begin right after `put`, which clears Base and sets Floor to (0,0,1).
# More ops than sp00_stairs.tape:
#   put    - x y z [yaw]          exact pose, no encroachment test, even in a floor
#   raw    - x y z [yaw]          write Location only
#   vel    - x y z                write Velocity
#   setf   <pawn float> value     write a float property
#   setb   <pawn bool> 0|1        write a flag
#   press|release  jump|crouch|turn   key event before the next tick
#   until  <label> max forward strafe state     ticks until MovementState is state
ready  boot 900 30
allow  -

# plank_edge_and_railings: idle on the plank's last bevel, at contact height.
put    - 2814.336 -7623.661 5874.436 16384
ticks  bevel_idle 20 0 0
# Moving up the other bevel.
put    - 2977.018 -7496.059 5900.875 -16205
vel    - 8.19 -485.325 0
ticks  bevel_up 3 1 0
# Railings, the four lanes of the test: 34 ticks forward, 18 back.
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
# The drop off the end of the plank, from the test's contact pose.
put    - 2957.7 -7595.54 5890.59277 -16384
vel    - 0 -440 0
ticks  plank_drop 12 1 0
# The same drop with a settled start.
place  - 2957.7 -7595.54 5920 -16384
ticks  plank_drop_settle 45 0 0
vel    - 0 -440 0
ticks  plank_drop_rest 12 1 0

# sloped_roof: the release beside the roof.
place  - 1840.1 -4650 4880 -16384
ticks  seam_settle 45 0 0
put    - 2649.3 -4977.2 4314 32768
vel    - -2.8 0 0
ticks  seam 18 1 0

# stationary_floor_invalidation: 25 units inside the roof, no input.
place  - -2120 -7886 5890 0
ticks  sunk_settle 45 0 0
put    - -2120 -7886 5825 0
ticks  sunk 40 0 0

# scaffold_landing: the fall onto the plastic cover, then the slide off it.
place  - -940 -7886 5970 0
ticks  cover_settle 45 0 0
until  cover_run 60 1 0 2
put    - -375 -7886 5514 0
vel    - 410 0 -1200
setf   EnterFallingHeight 5876
ticks  cover_land 24 1 0
# The same landing from clear air: at x -375 the pawn starts inside the wall.
place  - -940 -7886 5970 0
ticks  clear_settle 60 0 0
until  clear_run 60 1 0 2
put    - -381.5 -7886 5514 0
vel    - 410 0 -1200
setf   EnterFallingHeight 5876
ticks  clear_land 18 1 0
# Crouch pressed two ticks after that landing, like the test's Crouching case.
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

# The poses above as the unit test writes them.
place  - 2814.336 -7770 5900 16384
ticks  bevel_idle_settle 45 0 0
raw    - 2814.336 -7623.661 5874.436
ticks  bevel_idle_raw 5 0 0
place  - 2974.638 -7355 5810 -16205
ticks  bevel_up_settle 45 0 0
raw    - 2977.018 -7496.059 5900.875
vel    - 8.19 -485.325 0
ticks  bevel_up_raw 3 1 0
place  - 2957.7 -7595.54 5920 -16384
ticks  plank_drop_settle2 45 0 0
raw    - 2957.7 -7595.54 5890.59277
vel    - 0 -440 0
ticks  plank_drop_raw 12 1 0
place  - 1840.1 -4650 4880 -16384
ticks  seam_settle2 45 0 0
raw    - 2649.3 -4977.2 4314 32768
vel    - -2.8 0 0
ticks  seam_raw 18 1 0
place  - -2120 -7886 5890 0
ticks  sunk_settle2 45 0 0
raw    - -2120 -7886 5825
setb   bJustTeleported 1
ticks  sunk_raw 40 0 0

# The hard landings, last and ten ticks each: one more tick starts a fatal fall.
place  - -940 -7886 5970 0
ticks  cover_hard_settle 60 0 0
until  cover_hard_run 60 1 0 2
put    - -375 -7886 5514 0
vel    - 410 0 -1200
setf   EnterFallingHeight 6110
ticks  cover_hard 10 1 0
place  - -940 -7886 5970 0
ticks  clear_hard_settle 60 0 0
until  clear_hard_run 60 1 0 2
put    - -381.5 -7886 5514 0
vel    - 410 0 -1200
setf   EnterFallingHeight 6110
ticks  clear_hard 10 1 0
