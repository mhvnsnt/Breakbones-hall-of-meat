# The part of sp00_box_steps.tape that the regression test replays: every step
# is approached from a settled run, none from an exact contact pose. The boxes
# are the level's own BlockingVolumes, moved high above the map. The floor's top
# is z 20000 and the step's face is x 0. Only `deep*` and `gone*` begin right
# after a `put` or `raw`; `gone_settle` has to, see the comment there.
ready  boot 900 30
allow  -
box    BlockingVolume_12 720 1411 19558  -700 -1539 19430 848 1539 20000
# Settling on the flat box shows the rest height.
put    - -300 0 20100 0
ticks  box_settle 45 0 0
# Step 35.
box    BlockingVolume_11 1420 460 19593  0 -589 19433 1549 589 20035
put    - -330 0 20095 0
ticks  step35_settle 30 0 0
ticks  step35_rest 40 1 0
# Step 36.
box    BlockingVolume_11 1420 460 19594  0 -589 19434 1549 589 20036
put    - -330 0 20095 0
ticks  step36_settle 30 0 0
ticks  step36_rest 40 1 0
# Step 37.
box    BlockingVolume_11 1420 460 19595  0 -589 19435 1549 589 20037
put    - -330 0 20095 0
ticks  step37_settle 30 0 0
ticks  step37_rest 40 1 0
# Step 38.
box    BlockingVolume_11 1420 460 19596  0 -589 19436 1549 589 20038
put    - -330 0 20095 0
ticks  step38_settle 30 0 0
ticks  step38_rest 40 1 0
# Step 40.
box    BlockingVolume_11 1420 460 19598  0 -589 19438 1549 589 20040
put    - -330 0 20095 0
ticks  step40_settle 30 0 0
ticks  step40_rest 40 1 0
# Step 42.
box    BlockingVolume_11 1420 460 19600  0 -589 19440 1549 589 20042
put    - -330 0 20095 0
ticks  step42_settle 30 0 0
ticks  step42_rest 40 1 0
# Step 15, ceiling 20 above the standing box.
box    BlockingVolume_11 1420 460 19573  0 -589 19413 1549 589 20015
box    BlockingVolume_18 -2 260 19856  -130 -388 20200 190 388 20240
put    - -330 0 20095 0
ticks  low15_settle 30 0 0
ticks  low15_rest 40 1 0
box    BlockingVolume_18 -2 260 29836
# Step 25, ceiling 20 above the standing box.
box    BlockingVolume_11 1420 460 19583  0 -589 19423 1549 589 20025
box    BlockingVolume_18 -2 260 19856  -130 -388 20200 190 388 20240
put    - -330 0 20095 0
ticks  low25_settle 30 0 0
ticks  low25_rest 40 1 0
box    BlockingVolume_18 -2 260 29836
# Restored 48 units inside the floor, without and with a ceiling 6 above.
box    BlockingVolume_11 1420 460 19558  0 -589 19398 1549 589 20000
put    - -300 0 20042 0
ticks  deep 23 0 0
put    - -300 0 20100 0
ticks  deep_settle 45 0 0
raw    - -300 0 20042
ticks  deep_raw 23 0 0
box    BlockingVolume_18 -302 260 19794  -430 -388 20138 -110 388 20178
put    - -300 0 20042 0
ticks  deep_low 23 0 0
box    BlockingVolume_18 -2 260 29836
# Remove the floor under an idle pawn. Its base keeps bCollideActors. From
# contact height the first ticks leave RelativeLocation equal to the pawn's real
# offset, which is what lets the game reuse the floor without a new check.
put    - -300 0 20091 0
ticks  gone_settle 10 0 0
hide   base 1
ticks  gone_idle 10 0 0
setb   bForceFloorCheck 1
ticks  gone_forced 5 0 0
# The same once the pawn has fallen onto the floor.
hide   BlockingVolume_12 0
put    - -300 0 20100 0
ticks  landed_settle 45 0 0
hide   base 1
ticks  landed_idle 5 0 0
