# sp00_rail_flat for --hz 60, and for frames of the machine (--no-fixed-step): the vault from flat boards,
# with the button at the rail. A tick of the tape is one frame.
ready  boot 2400 60
allow  -

place  - 2782.2 -7899 5900 16384
ticks  flat_settle 90 0 0
ticks  flat_run 41 1 0
press  jump
ticks  flat_held 12 1 0
release jump
ticks  flat_vault 90 1 0
