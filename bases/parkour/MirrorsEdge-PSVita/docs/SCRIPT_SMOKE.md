# Script smoke test

How much of the game's own UnrealScript the VM runs today. The tool links nine packages, instantiates every CDO and calls each candidate function three times with fixed inputs, the class default object as self. Every call uses a fresh parameter buffer; results after the first run are compared with a second load/link/execute pass in the same process. This is a measurement of our VM and its natives, not ground truth for the shipped game.

## Command

```
cmake -S . -B build/run -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build/run --target amr_run amr_unit_tests
./build/run/amr_unit_tests
./build/run/amr_run ../amr-data/packages \
  Core Engine GameFramework IpDrv GFxUI Kynapse AliceGame Chapter1_L1_P Chapter1_L1_Doctor_Ins \
  --csv tests/golden/script_smoke.csv --doc docs/SCRIPT_SMOKE.md
```

## Totals

| item | value |
| --- | ---: |
| functions (native and script) | 10655 |
| non-native functions with bytecode | 7874 |
| candidates | 4609 |
| — pure (no missing native, no EX_New/EX_Context, no unresolved or bodyless call) | 1476 |
| not pure: missing natives / EX_New / EX_Context / unresolved call / bodyless callee | 1561 / 127 / 2855 / 1734 / 398 |
| skipped: latent or iterator / backward jump outside pure code / bodyless callee | 0 / 525 / 293 |
| executed candidate functions | 3791 |
| calls attempted (3 input sets each) | 11373 |
| calls that returned normally | 9181 (81%) |
| calls that raised (of which timed out, crashed) | 2192 (1, 0) |
| distinct error groups | 189 |
| VM steps executed | 178692 |

Candidates are non-native functions with bytecode declared by a class, whose parameters are Int, Float, Bool, Byte, Name, Str, Vector or Rotator. Functions owned by a state, on classes without CDO values, or with other parameter kinds are not candidates: 730 / 0 / 2535. The purity rows overlap.

## Top 40 error groups

| calls | message |
| ---: | --- |
| 422 | native not implemented: Engine.UIScene.GetWorldInfo |
| 178 | native not implemented: GFxUI.GFxMovie.ActionScriptVoid |
| 121 | native not implemented: Engine.Actor.SetTimer |
| 118 | native not implemented: Engine.Actor.ClearTimer |
| 78 | native not implemented: Engine.Actor.Spawn |
| 64 | operand is not a property |
| 63 | native not implemented: Engine.Actor.Destroy |
| 50 | native not implemented: Engine.Actor.IsTimerActive |
| 27 | native not implemented: AliceGame.AliceGamePawn.IsDoingSpecialMove |
| 27 | native not implemented: Engine.Actor.PlaySound |
| 27 | native not implemented: Engine.ParticleSystemComponent.SetActive |
| 27 | native not implemented: Engine.ParticleSystemComponent.SetTemplate |
| 27 | native not implemented: Engine.PlayerController.ConsoleCommand |
| 25 | native not implemented: Engine.AnimNodeSequence.SetAnim |
| 24 | native not implemented: Engine.ParticleSystemComponent.DeactivateSystem |
| 24 | native not implemented: GFxUI.GFxMovie.GetGameViewportClient |
| 19 | native not implemented: Engine.AudioComponent.Stop |
| 18 | native not implemented: Engine.GameUISceneClient.GetActiveScene |
| 18 | native not implemented: Engine.SequenceObject.GetWorldInfo |
| 15 | native not implemented: AliceGame.AliceGameWeaponBase.GetWeaponMesh |
| 15 | native not implemented: Engine.AudioComponent.Play |
| 15 | native not implemented: Engine.Engine.IsEditor |
| 15 | native not implemented: Engine.PrimitiveComponent.PutRigidBodyToSleep |
| 15 | native not implemented: Engine.SkeletalMeshComponent.SetSkeletalMesh |
| 15 | native not implemented: GFxUI.GFxMovie.Invoke |
| 12 | native not implemented: AliceGame.AlicePlayerCamera.Project |
| 12 | native not implemented: Engine.Actor.DrawDebugCylinder |
| 12 | native not implemented: Engine.LightComponent.UpdateColorAndBrightness |
| 12 | native not implemented: Engine.Pawn.GetPawnViewLocation |
| 12 | native not implemented: Engine.PlayerController.ClientTravel |
| 12 | native not implemented: Engine.SkeletalMeshActor.GetFaceFXSkelMeshComp |
| 12 | native not implemented: Engine.SkeletalMeshComponent.DetachComponent |
| 12 | native not implemented: Engine.SkeletalMeshComponent.FindAnimSequence |
| 12 | native not implemented: Engine.SkeletalMeshComponent.GetSocketWorldLocationAndRotation |
| 12 | native not implemented: GFxUI.GFxMovie.Close |
| 11 | native not implemented: AliceGame.AliceGamePawn.IsDoingASpecialMove |
| 11 | native not implemented: Engine.CoverLink.GetSlotIdxToLeft |
| 10 | native not implemented: Engine.AudioComponent.FadeOut |
| 9 | native not implemented: AliceGame.AliceGameEngine.SetSoundVolume |
| 9 | native not implemented: Engine.Actor.BasedActors |

Messages are grouped with the trailing ` in <function> @<offset>` removed, so one row is one VM or native failure.

## Missing natives by first execution failure

For each candidate the first failing call of the three is taken; the table counts the candidates whose first failure was `native not implemented` on that native. Top 20 of 182:

| candidates | native |
| ---: | --- |
| 145 | Engine.UIScene.GetWorldInfo |
| 60 | GFxUI.GFxMovie.ActionScriptVoid |
| 40 | Engine.Actor.ClearTimer |
| 40 | Engine.Actor.SetTimer |
| 26 | Engine.Actor.Spawn |
| 21 | Engine.Actor.Destroy |
| 17 | Engine.Actor.IsTimerActive |
| 9 | AliceGame.AliceGamePawn.IsDoingSpecialMove |
| 9 | Engine.Actor.PlaySound |
| 9 | Engine.ParticleSystemComponent.SetActive |
| 9 | Engine.ParticleSystemComponent.SetTemplate |
| 9 | Engine.PlayerController.ConsoleCommand |
| 8 | Engine.ParticleSystemComponent.DeactivateSystem |
| 8 | GFxUI.GFxMovie.GetGameViewportClient |
| 7 | Engine.AnimNodeSequence.SetAnim |
| 6 | Engine.AudioComponent.Stop |
| 6 | Engine.GameUISceneClient.GetActiveScene |
| 6 | Engine.SequenceObject.GetWorldInfo |
| 6 | Engine.SkeletalMeshComponent.SetSkeletalMesh |
| 5 | AliceGame.AliceGameWeaponBase.GetWeaponMesh |

## Missing natives by static reach

Candidates whose walked bytecode reaches the native, directly or through calls resolved on the owning class. Top 20 of 514:

| candidates | native |
| ---: | --- |
| 183 | Engine.Actor.SetTimer |
| 178 | Engine.Actor.Spawn |
| 138 | Engine.Actor.PlaySound |
| 113 | Engine.Actor.ClearTimer |
| 102 | AliceGame.AliceGamePawn.PlayConfigAnim |
| 86 | AliceGame.AliceGamePawn.IsDoingSpecialMove |
| 86 | Engine.SequenceEvent.CheckActivate |
| 79 | Engine.Actor.Destroy |
| 71 | Engine.AudioComponent.Play |
| 68 | Engine.WorldInfo.GetLocalPlayerPawn |
| 64 | GFxUI.GFxMovie.ActionScriptVoid |
| 55 | Engine.ParticleSystemComponent.SetActive |
| 52 | Engine.AudioComponent.Stop |
| 49 | Engine.ParticleSystemComponent.DeactivateSystem |
| 41 | Engine.Actor.IsTimerActive |
| 36 | Engine.Pawn.IsAliveAndWell |
| 33 | AliceGame.AlicePlayerController.CanDoSpecialMove |
| 32 | Engine.SkeletalMeshComponent.GetSocketWorldLocationAndRotation |
| 31 | Engine.PlayerController.ConsoleCommand |
| 30 | Engine.SkeletalMeshComponent.SetSkeletalMesh |

## Throughput and determinism

The execution phase took 10.322 s for 178692 VM steps: **0.017 million steps per second**. Harness overhead dominates that wall time: the average completed call is 16 steps, every call runs in a forked copy of the runtime, and 1 calls hit the 200 ms watchdog. Inside the calls the VM spent 0.269 s (0.7 million steps per second); the 121 successful calls of at least 100 steps, which amortise the per-call setup, ran 47674 steps in 0.007 s (7.2 million steps per second), the closest figure to interpreter speed. Calls above the 5000000-step budget: 0 (largest completed call 4840 steps). Loading, linking, instantiation and static reach are excluded. The pipeline ran twice; candidate count, purity, skips, ok/raised calls, error groups, both native rankings, VM step count and every golden row matched exactly.

## Golden file and limits

`tests/golden/script_smoke.csv` has one row per call that returned normally: function path, input set index, return value and out parameters. It is a regression baseline of this VM, not of the shipped game, so a change there means the VM or a native changed behaviour, not that the game disagrees. Candidates whose reach holds a callee without bytecode are skipped before execution: that path in the VM corrupts managed parameters. Only the nine loaded packages are covered; engine-driven events, states, delegates and calls made on other objects (EX_Context) are not followed by the reach walk, so static counts are lower bounds.
