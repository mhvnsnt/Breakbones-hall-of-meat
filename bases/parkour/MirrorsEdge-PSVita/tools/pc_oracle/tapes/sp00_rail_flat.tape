# The railing at the end of the planks, with no button: she runs into it from flat boards and vaults.
# The target of the last leg is as high as the place where the vault began, so from the ground only the
# 0.3 s timer of the move ends that leg. Record at 30 and at 60 Hz: a tick of 1/30 s leaves 2.2e-8 s after
# nine, and the tenth finds no distance left.
ready  boot 900 30
allow  -

place  - 2782.2 -7899 5900 16384
ticks  flat_settle 45 0 0
ticks  flat_vault 60 1 0

# The control: the jump comes first, she drops below the target and the move gives up in time.
place  - 2782.2 -7899 5900 16384
ticks  jump_settle 45 0 0
ticks  jump_run 20 1 0
press  jump
ticks  jump_held 6 1 0
release jump
ticks  jump_vault 34 1 0
