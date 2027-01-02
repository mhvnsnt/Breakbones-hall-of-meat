# Button input on the long flat roof before the first plank, then the railings.
# Each segment starts with `place` and a settle; the action itself follows with
# no teleport in between. `press` and `release` send the pad key to PlayerInput
# right before the next tick, and the game's own bindings do the rest.
ready  boot 900 30
allow  -

# Crouch and stand up, no stick.
place  - -4813 -7926 5890 0
ticks  crouch_settle 45 0 0
press  crouch
ticks  crouch_down 25 0 0
release crouch
ticks  crouch_up 25 0 0
# Jump on the spot: six ticks held.
press  jump
ticks  hop_held 6 0 0
release jump
ticks  hop 45 0 0
# 180 turn on the spot.
press  turn
ticks  turn_held 3 0 0
release turn
ticks  turn 40 0 0

# Running jump and landing.
place  - -4813 -7926 5890 0
ticks  leap_settle 45 0 0
ticks  leap_run 45 1 0
press  jump
ticks  leap_held 6 1 0
release jump
ticks  leap 50 1 0

# Slide: crouch while running.
place  - -4813 -7926 5890 0
ticks  slide_settle 45 0 0
ticks  slide_run 60 1 0
press  crouch
ticks  slide_held 40 1 0
release crouch
ticks  slide_up 25 1 0

# 180 turn while running, then run on.
place  - -4813 -7926 5890 0
ticks  spin_settle 45 0 0
ticks  spin_run 45 1 0
press  turn
ticks  spin_held 3 1 0
release turn
ticks  spin 40 1 0

# Jump at the railing: a vault if the game offers one. Last, it leaves the roof.
place  - 2814.336 -7770 5900 16384
ticks  vault_settle 45 0 0
ticks  vault_run 18 1 0
press  jump
ticks  vault_held 6 1 0
release jump
ticks  vault 30 1 0
