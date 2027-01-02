# The synthetic boxes of me_walking_sp00_step_limits_and_headroom, rebuilt in the
# PC game from three of the level's own box-shaped BlockingVolumes, moved to an
# empty place high above the map. The floor's top is z 20000, the step's face is
# x 0. Ops beyond sp00_walk_cases.tape:
#   box    <actor> x y z  min_x min_y min_z max_x max_y max_z
#          move the actor to x y z; the bounds are checked after the move
#   hide   <actor>|base 1         take its component out of collision; the actor's
#                                 own bCollideActors does not change
#   phys   <label> count ax ay az  performPhysics alone, like tick_pawn in the test
ready  boot 900 30
allow  -
box    BlockingVolume_12 720 1411 19558  -700 -1539 19430 848 1539 20000
# Settling on the flat box shows the rest height.
put    - -300 0 20100 0
ticks  box_settle 45 0 0
# Step 35.
box    BlockingVolume_11 1420 460 19593  0 -589 19433 1549 589 20035
put    - -80 0 20090 0
vel    - 450 0 0
phys   step35_phys 12 1200 0 0
put    - -80 0 20090 0
vel    - 450 0 0
ticks  step35 12 1 0
put    - -330 0 20095 0
ticks  step35_settle 30 0 0
ticks  step35_rest 40 1 0
# Step 36.
box    BlockingVolume_11 1420 460 19594  0 -589 19434 1549 589 20036
put    - -80 0 20090 0
vel    - 450 0 0
phys   step36_phys 12 1200 0 0
put    - -80 0 20090 0
vel    - 450 0 0
ticks  step36 12 1 0
put    - -330 0 20095 0
ticks  step36_settle 30 0 0
ticks  step36_rest 40 1 0
# Step 37.
box    BlockingVolume_11 1420 460 19595  0 -589 19435 1549 589 20037
put    - -80 0 20090 0
vel    - 450 0 0
phys   step37_phys 12 1200 0 0
put    - -80 0 20090 0
vel    - 450 0 0
ticks  step37 12 1 0
put    - -330 0 20095 0
ticks  step37_settle 30 0 0
ticks  step37_rest 40 1 0
# Step 38.
box    BlockingVolume_11 1420 460 19596  0 -589 19436 1549 589 20038
put    - -80 0 20090 0
vel    - 450 0 0
phys   step38_phys 12 1200 0 0
put    - -80 0 20090 0
vel    - 450 0 0
ticks  step38 12 1 0
put    - -330 0 20095 0
ticks  step38_settle 30 0 0
ticks  step38_rest 40 1 0
# Step 40.
box    BlockingVolume_11 1420 460 19598  0 -589 19438 1549 589 20040
put    - -80 0 20090 0
vel    - 450 0 0
phys   step40_phys 12 1200 0 0
put    - -80 0 20090 0
vel    - 450 0 0
ticks  step40 12 1 0
put    - -330 0 20095 0
ticks  step40_settle 30 0 0
ticks  step40_rest 40 1 0
# Step 42.
box    BlockingVolume_11 1420 460 19600  0 -589 19440 1549 589 20042
put    - -80 0 20090 0
vel    - 450 0 0
phys   step42_phys 12 1200 0 0
put    - -80 0 20090 0
vel    - 450 0 0
ticks  step42 12 1 0
put    - -330 0 20095 0
ticks  step42_settle 30 0 0
ticks  step42_rest 40 1 0
# Step 44.
box    BlockingVolume_11 1420 460 19602  0 -589 19442 1549 589 20044
put    - -80 0 20090 0
vel    - 450 0 0
phys   step44_phys 12 1200 0 0
put    - -80 0 20090 0
vel    - 450 0 0
ticks  step44 12 1 0
put    - -330 0 20095 0
ticks  step44_settle 30 0 0
ticks  step44_rest 40 1 0
# Step 46.
box    BlockingVolume_11 1420 460 19604  0 -589 19444 1549 589 20046
put    - -80 0 20090 0
vel    - 450 0 0
phys   step46_phys 12 1200 0 0
put    - -80 0 20090 0
vel    - 450 0 0
ticks  step46 12 1 0
put    - -330 0 20095 0
ticks  step46_settle 30 0 0
ticks  step46_rest 40 1 0
# Step 48.
box    BlockingVolume_11 1420 460 19606  0 -589 19446 1549 589 20048
put    - -80 0 20090 0
vel    - 450 0 0
phys   step48_phys 12 1200 0 0
put    - -80 0 20090 0
vel    - 450 0 0
ticks  step48 12 1 0
put    - -330 0 20095 0
ticks  step48_settle 30 0 0
ticks  step48_rest 40 1 0
# Step 15, ceiling 20 above the standing box.
box    BlockingVolume_11 1420 460 19573  0 -589 19413 1549 589 20015
box    BlockingVolume_18 -2 260 19856  -130 -388 20200 190 388 20240
put    - -80 0 20090 0
vel    - 450 0 0
phys   low15_phys 12 1200 0 0
put    - -80 0 20090 0
vel    - 450 0 0
ticks  low15 12 1 0
put    - -330 0 20095 0
ticks  low15_settle 30 0 0
ticks  low15_rest 40 1 0
box    BlockingVolume_18 -2 260 29836
# Step 25, ceiling 20 above the standing box.
box    BlockingVolume_11 1420 460 19583  0 -589 19423 1549 589 20025
box    BlockingVolume_18 -2 260 19856  -130 -388 20200 190 388 20240
put    - -80 0 20090 0
vel    - 450 0 0
phys   low25_phys 12 1200 0 0
put    - -80 0 20090 0
vel    - 450 0 0
ticks  low25 12 1 0
put    - -330 0 20095 0
ticks  low25_settle 30 0 0
ticks  low25_rest 40 1 0
box    BlockingVolume_18 -2 260 29836
# Restored 48 units inside the floor, without and with a ceiling 6 above.
box    BlockingVolume_11 1420 460 19558  0 -589 19398 1549 589 20000
put    - -300 0 20042 0
phys   deep_phys 23 0 0 0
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
