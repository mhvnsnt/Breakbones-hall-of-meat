# W2 final wings and the Chapter 1 exit

The RES-0061 routes use the cooked sequence links, event keys, spawn factories,
checkpoint actions and Sphinx packages. The live fixtures admit the authored
touch and context events, then deliver NPC death and breakable notifications to
the bindings created by the factories. They do not assign encounter counts or
change progression links.

The player projectile pass gives AimSwitch actors a zero-extent check against
their collision component. A contact calls cooked `DamageByProjectile` before
synthetic projectile `Touch`. The script owns damage admission, the two recovery
timers, checkpoint notification and the `Destroyed` event. `PlayDeathEffect`
writes valid instance rows to their original mesh slots. As with other
`SetMaterial` calls, the reflected overrides are updated but the baked scene
renderer does not currently reflect the material swap.

`ScenarioOptions::bink_backend` accepts a game-thread playback service for
`SeqAct_PlayBinkMovie`. It starts the named movie, acknowledges whether it is
still playing and accepts a stop request. `Kismet::request_bink_skip` is the
separate skip-input hook. Without a service, the action finishes without
starting playback. Neither host nor Vita ships a Bink decoder in this change.

The final checkpoint's cooked `Finished` pin starts its one-second delay, after
which Chapterpoint selects the configured chapter entry. A chapter request is
staged on `World` and returned in `ScenarioStats` at the scenario boundary.
This does not launch a new world, reload the chapter-ending save or force a
Chapter 2 spawn position. The distinct `LoadLastCheckPoint` sentinel uses the
existing saved-checkpoint continuation when one is available.
