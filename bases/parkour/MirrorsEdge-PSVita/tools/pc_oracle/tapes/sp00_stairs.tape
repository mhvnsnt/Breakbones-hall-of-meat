# op label values...
#   ready  <label> max_ticks quiet_ticks        wait until the player has control
#   allow  -                                    clear bIgnoreMoveInput
#   place  -  x y z yaw_units                   SetRotation + SetLocation, zero velocity
#   anchor - / restore -                        remember / return to the resting pose
#   ticks  <label> count forward strafe [y_limit sign]   axes written before PlayerTick
#   pad    <label> count forward strafe [y_limit sign]   same, through XInputGetState
# One tick is one UTdGameEngine::Tick of 1/30 s. A label with y_limit stops
# early like the test does.
ready  boot 900 30
allow  -
# Forward, as the test: settle above the start, return to the resting pose.
place  - 2989.5 -7900 5880 16384
ticks  settle_f 45 0 0
anchor -
restore -
ticks  forward 50 1 0 -7300 1
# Reverse.
place  - 2989.5 -7355 5800 -16384
ticks  settle_r 45 0 0
anchor -
restore -
ticks  reverse 40 1 0 -7720 -1
ticks  reverse_rest 20 0 0
# The same with the exact start pose our harness computes (floor contact).
place  - 2989.5 -7900 5880 16384
ticks  settle_f2 45 0 0
place  - 2989.5 -7900 5850 16384
ticks  forward_exact 50 1 0 -7300 1
place  - 2989.5 -7355 5800 -16384
ticks  settle_r2 45 0 0
place  - 2989.5 -7355 5783.71338 -16384
ticks  reverse_exact 40 1 0 -7720 -1
# Repeat inside the same process.
place  - 2989.5 -7900 5880 16384
ticks  settle_f3 45 0 0
anchor -
restore -
ticks  forward_again 50 1 0 -7300 1
# The off-centre crossing at the end of the same test (its third 5850 check).
place  - 2974.638 -7355 5810 -16205
ticks  settle_o 45 0 0
anchor -
restore -
ticks  offcentre 45 1 0
