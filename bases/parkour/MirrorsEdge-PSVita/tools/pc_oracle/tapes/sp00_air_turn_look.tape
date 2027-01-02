# The turn in the air (move 25) after a look to the side. A run, a jump, eight ticks in the air, then one tick in which the game turns
# the view by its own input (raw aTurn), and turn is pressed. a: no look. b, c: 20 degrees to each side. d: 45 degrees.
# The yaw before the raw turn is the one the PC reached with it. At 30 Hz the recorder does not use it, the replay on ours does.
ready boot 900 20
allow -
put - -4813 -7900 5850 0
ticks a_settle 45 0 0
ticks a_run 40 1 0
press jump
ticks a_jump 3 1 0
release jump
ticks a_air 5 1 0
drive a_look 0 1 0 0 0 0
press turn
ticks a_turn 3 1 0
release turn
ticks a_after 70 0 0
press jump
ticks a_up 3 0 0
release jump
ticks a_rest 60 0 0
put - -4813 -7900 5850 0
ticks b_settle 45 0 0
ticks b_run 40 1 0
press jump
ticks b_jump 3 1 0
release jump
ticks b_air 5 1 0
drive b_look 0 1 0 0 3700 1.12
press turn
ticks b_turn 3 1 0
release turn
ticks b_after 70 0 0
press jump
ticks b_up 3 0 0
release jump
ticks b_rest 60 0 0
put - -4813 -7900 5850 0
ticks c_settle 45 0 0
ticks c_run 40 1 0
press jump
ticks c_jump 3 1 0
release jump
ticks c_air 5 1 0
drive c_look 0 1 0 0 -3700 -1.12
press turn
ticks c_turn 3 1 0
release turn
ticks c_after 70 0 0
press jump
ticks c_up 3 0 0
release jump
ticks c_rest 60 0 0
put - -4813 -7900 5850 0
ticks d_settle 45 0 0
ticks d_run 40 1 0
press jump
ticks d_jump 3 1 0
release jump
ticks d_air 5 1 0
drive d_look 0 1 0 0 8198 1.224
press turn
ticks d_turn 3 1 0
release turn
ticks d_after 70 0 0
press jump
ticks d_up 3 0 0
release jump
ticks d_rest 60 0 0
