# Mirror's Edge SP01 — Kismet AI / SWAT / Helicopter Factories & AIMoveToActor

Receipt for the host-runtime implementation of the SP01 Prologue enemy
pipeline: the cooked `Edge_Pt2` Kismet factories now spawn real, possessed
`TdBotPawn`/`TdAIController` pairs and the news helicopter, and
`Engine.SeqAct_AIMoveToActor` drives latent AI movement instead of completing
as a no-op.

## Kismet actions implemented

| Cooked class | Count in SP01 | Behavior |
|---|---|---|
| `TdGame.SeqAct_TdActorFactory` | 21 | subclass of `Engine.SeqAct_ActorFactory`; spawns the authored pawn class at the authored spawn point, spawns the AI controller, `Possess`es, binds `Spawned` |
| `TdGame.SeqAct_TdHelicopterFactory` | 1 | same dispatch; spawns `TdVehicle_Helicopter` + `TdAI_HeliController` |
| `Engine.SeqAct_AIMoveToActor` | 2+ wired | latent per-tick move toward the target actor/point; fires authored output links (`Reached` etc.) |

The class dispatch in `Kismet::kismet_class()` recognizes subclasses of
`Engine.SeqAct_ActorFactory`, not just the exact Alice class, without
regressing `AliceGame.AliceActorFactoryArchetypeAI`.

Factory creation reads the authored template chain: `TdAI_Template` objects
select the exact pawn/controller classes (`TdSpContent.TdBotPawn_*`,
`TdAI_PatrolCop`/`TdAI_Assault`/…) through their cooked `PawnClass` /
`ControllerClass` strings; the content packages `TdSharedContent` and
`TdSpContent` are preloaded at boot so the references resolve deterministically
(this also keeps the ALC3 collision keys stable across runs).

## Natives implemented

Engine (`src/core/natives_engine.cpp`):
- `Engine.WorldInfo.AllPawns`, `Engine.NavigationPoint.GetAllNavInRadius` —
  real iterators over live actors with optional radius filtering
- `Engine.Pawn.IsValidEnemyTargetFor` — melee/aim targeting query (live,
  healthy pawn other than self); exercised by `TdPlayerController.GetHumanTarget`
  once enemies exist
- `Engine.Pawn.MoveToward` / `ActorReachable` support for the latent move

Mirror's Edge (`src/core/me_sp01.cpp`):
- `TdAIController.SetMoveTarget`, `TdAIController.IsAIBlockingPath`,
  `TdAIController.SetBestAnchor`/`UpdateAnchor` — the last two are faithful
  no-ops: their retail vtable entries are null
- `TdBotPawn.IsBusyCrouching` (active full-body slot animation is a
  crouch-transition clip), `TdBotPawn.UpdateLeaning` (yaw-rate + normalized
  speed → `CurveSteepness`, retail formula/constants), `TdBotPawn.UpdateHitReaction`
  (internal relay decay; cosmetic relay boundaries documented below)
- `TdBotPawn.InterpolateSlope`, `TdMove_BotTurnStanding.CalculateLegTurnAngle`,
  `TdBotPawn.GetViewpointLocation`, `TdBotPawn.IsCrouching`,
  `TdBotPawn.TdSetRotation`, `TdAIAnimationController.IsBusyCrouching` (forwarder)

Honesty boundary: cooked property offsets do not match the retail PC layout,
so these are semantic implementations using the exact decoded retail
formulas/constants where reverse-engineered — not bit-identical recompilations.

## Animation retention fix (root-caused during testing)

Factory-spawned bots play animations their scripts look up by name at
runtime, and their `AS_AI*` animsets are assigned by script — zero cooked
objects reference them statically, so neither the dependency walk nor the
cooked per-level manifests retained those sequences before package release.
`Session::prepare` now retains every sequence of the startup `AS_AI*` sets
(`TdGame`, ~2.6 MB cooked) plus the dependency-walked assets of all
`TdBotPawn`/`TdVehicle` class defaults while package bodies are available.
The process-wide native-export diagnostic buffer is drained at boot start so
a fresh runtime never inherits a previous session's failures.

## Epilogue census (`me_sp01_play <data> <stage> FRA --epilogue`)

- settle: `heli=0 heli_ai=0 aimove=0 errors=0 missing=0`
- `Actor_Factories` / `Finish_Level` (frame 1818):
  `ai=25 bots=25 heli=1 heli_ai=1 aimove=3 cover=0 touch=25 errors=0 missing=0`
- checkpoints traversed: `News_Chopper → Cops → Rooftop_Action →
  SWAT_Response → SWAT_Response2 → Actor_Factories → Finish_Trigger →
  Final_VO → Finish_Level`
- actors: 4374 → 4578 across factory activation

## Remaining boundaries (honest)

- The helicopter factory keeps the class skeletal mesh: runtime skeletal
  mesh component replacement is not implemented.
- `SpawnIntoKismetState` is represented only by the scripted-move state;
  full combat scripting release (cover/fire directives) is approximate.
- `UpdateHitReaction` decays the internal relays; cosmetic relay visuals
  are not reproduced.
- `CalculateLegTurnAngle`/`InterpolateSlope`/`IsAIBlockingPath` are semantic
  implementations (see honesty boundary above), not bit-exact field
  reproductions.

## Reproduction

```bash
cmake -S . -B "$D/wt-sp01-ai-host" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$D/deps/usr"
cmake --build "$D/wt-sp01-ai-host"
# host suites
./amr_unit_tests                       # public, no data
ME_SP01_DATA="$D" ME_SP01_STAGE="$D/wt-sp01-ai-stage/sp01_z0" ./amr_unit_tests
# epilogue census
./me_sp01_play "$D" "$D/wt-sp01-ai-stage/sp01_z0" FRA --epilogue
# Vita cross-compile
cmake -S . -B "$D/wt-sp01-ai-vita" -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" \
  -DME_VITA=ON -DCMAKE_BUILD_TYPE=Release
cmake --build "$D/wt-sp01-ai-vita"     # me_vita.vpk
```
