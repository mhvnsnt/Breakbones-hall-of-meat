# Skate 3 agent harness

The harness launches the locally built recomp, waits for stable gameplay state,
controls input injection through a named pipe, and records machine-readable
experiment evidence.

No executable, runtime DLL, game data, log, or run result is committed. Build
and stage the local pair first:

```powershell
.\Build-Recomp.ps1
.\harness\Launch-Agent-Harness.ps1
```

The launcher:

1. Verifies executable/runtime hashes in local `build-info.json`.
2. Installs a pending pair after the prior game process closes.
3. Copies a fresh launch executable so runtime patching cannot mutate the base.
4. Starts with local `runtime/game`.
5. Enables source-level direct boot.
6. Waits for three stable `ready=1` samples.
7. Disables input injection before returning `AGENT_READY`.

The game must not already be running when the launcher starts. It is safe to
close and relaunch during experiments.

## Input client

```powershell
.\harness\Skate3-Input.ps1 status
.\harness\Skate3-Input.ps1 replay `
  -Path .\harness\sequences\kickflip.json
.\harness\Skate3-Input.ps1 observe
.\harness\Skate3-Input.ps1 coverage
.\harness\Skate3-Input.ps1 disable
```

The client supports status, enable/disable, reset, replay, raw queue commands,
observation reset/read, function coverage, and input-reader inspection. Use
JSON replay files instead of timing keystrokes externally.

## Experiments

`Skate3-Experiment.ps1` can set/reset a native session marker and run one replay
against a repeatable local baseline:

```powershell
.\harness\Skate3-Experiment.ps1 set-marker
.\harness\Skate3-Experiment.ps1 run `
  -Replay .\harness\sequences\kickflip.json
```

The supervisor consumes manifests in `experiments`:

```powershell
.\harness\supervisor\Invoke-Experiment.ps1 `
  -Manifest .\harness\experiments\baseline\kickflip.json
.\harness\supervisor\Invoke-Suite.ps1 `
  -Directory .\harness\experiments\baseline
```

Outputs go to ignored `logs`, `results`, and `runs` directories.

## Animation fixtures

TOML fixtures under `experiments/fixtures` describe loose custom assets and
leaf replacements. They intentionally do not include the referenced ABIN.
Generate local banks and fixtures with `skate3-anim install`.

Pass a fixture at launch:

```powershell
.\harness\Launch-Agent-Harness.ps1 -AdditionalArguments @(
  '--skate3_trick_override_file=harness/experiments/fixtures/example.local.toml'
)
```

Verify custom asset load, database/clip lookup, leaf replacement binding,
native stream evaluation, and the expected action-graph leaf. These establish
technical activation, not correct skeletal semantics or visual quality.

Use internal state for readiness, replay telemetry for input, native collectors
for trick identity, and matched controls plus user confirmation for pose
correctness. A bail or respawn alone is not proof of animation corruption.
