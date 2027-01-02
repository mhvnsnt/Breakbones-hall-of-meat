# Qualification kit tools

Copy the runtime Python and shell files (not the host tests) beside the kit's
arm configs, stage trees, kit README and expected receipts before sealing with
`manifest.py --write`. Run `device.py plan` offline to inspect the order. The
runner stages only profiles with a configured arm, runs the required
`boot-workers` arm first, and runs an optional W1 fight profile before W1
regressions. Keep the reservation, backup and restore instructions in the kit
README.

`run-session.sh` writes driver, validation and coredump exit codes per arm to
`evidence/arm-status.tsv`. An ordinary receipt failure is recorded and later
arms still run. A failed stage, driver (after a quit attempt), boot receipt, or
coredump check stops further arms. The coredump check only lists and reads card
files. Restore remains a separate operator step. The runner returns the final
summarizer status if it reaches the end.

Each arm's launch-to-exit deadline is
`ceil(2 * (startup_seconds + ticks * wall_seconds_per_tick))` using the fitted
values for its arm type.
Use `heap_high_water 0` for timing arms and keep `memory 1` for the end report.
Collect the heap peak in a separate diagnostic arm. For the fight timing arm,
set `timing_window FIRST-LAST` to the intended verdict window and seal the
expected pawn digest in `expected/w1-fight-digest.txt`.

Host-only checks are `qualification_receipts` and `qualification_mock_session`
in CTest. The latter runs the real session planner and runner against local
stubs and never opens a device connection.
