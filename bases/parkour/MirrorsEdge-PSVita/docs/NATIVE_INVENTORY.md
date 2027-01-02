# Native function inventory

Every function with `FUNC_Native` in the nine packages the runtime currently
loads, with how often the script bytecode references it. The tool is
`src/host/amr_natives.cpp`; the full per-native table is
`tests/golden/native_inventory.csv`.

## Command

```
cmake -S . -B build/natives -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build/natives --target amr_natives
./build/natives/amr_natives /Users/anezium/vita-j0/madness-spike/amr-data/packages \
  Core Engine GameFramework IpDrv GFxUI Kynapse AliceGame Chapter1_L1_P Chapter1_L1_Doctor_Ins \
  --csv tests/golden/native_inventory.csv
```

Call kinds are counted separately per native: `index` (calls encoded with a
native index, resolved through the linker's native index table), `final`
(statically resolved call sites whose target is a native), and `virtual` (the
function's name used by a by-name call). The table's `calls` column is their
sum. `distinct_callers` is the number of distinct enclosing functions/states
whose bytecode contains a reference.

## Measured totals

| item | value |
| --- | ---: |
| packages linked | 9 |
| exports / imports / unresolved imports | 86903 / 3056 / 0 |
| functions (native and script) | 10655 |
| structs with bytecode (exact transcode) | 10866 (10866) |
| native functions | 2781 |
| natives dispatched by index (`inative != 0`) | 200 |
| natives dispatched by name (`inative == 0`) | 2581 |
| static references, total | 35063 |
| — index calls | 28638 |
| — final calls | 4254 |
| — virtual-name calls | 2171 |
| natives referenced at least once | 1224 |
| natives with zero static references | 1557 |
| virtual-name calls to script functions (no native target) | 7127 calls, 2658 names |
| unresolved native indices / failed bytecode walks | 0 / 0 |
| ambiguous virtual names (declared by natives in several classes) | 213, of which called 79 |

Natives per package:

| package | natives | by index | by name | index calls |
| --- | ---: | ---: | ---: | ---: |
| AliceGame | 304 | 0 | 304 | 0 |
| Core | 243 | 156 | 87 | 27498 |
| Engine | 1959 | 44 | 1915 | 1140 |
| GFxUI | 126 | 0 | 126 | 0 |
| GameFramework | 49 | 0 | 49 | 0 |
| IpDrv | 84 | 0 | 84 | 0 |
| Kynapse | 16 | 0 | 16 | 0 |

## Top 60 by static call count

| # | calls | index | final | virtual | inative | function |
| ---: | ---: | ---: | ---: | ---: | ---: | --- |
| 1 | 3675 | 3675 | 0 | 0 | 119 | Core.Object.NotEqual_ObjectObject |
| 2 | 2692 | 2692 | 0 | 0 | 130 | Core.Object.AndAnd_BoolBool |
| 3 | 1836 | 1836 | 0 | 0 | 112 | Core.Object.Concat_StrStr |
| 4 | 1552 | 1552 | 0 | 0 | 129 | Core.Object.Not_PreBool |
| 5 | 1261 | 1261 | 0 | 0 | 154 | Core.Object.EqualEqual_IntInt |
| 6 | 1207 | 1207 | 0 | 0 | 168 | Core.Object.At_StrStr |
| 7 | 1186 | 1186 | 0 | 0 | 132 | Core.Object.OrOr_BoolBool |
| 8 | 1143 | 1143 | 0 | 0 | 114 | Core.Object.EqualEqual_ObjectObject |
| 9 | 1000 | 1000 | 0 | 0 | 150 | Core.Object.Less_IntInt |
| 10 | 839 | 839 | 0 | 0 | 165 | Core.Object.AddAdd_Int |
| 11 | 796 | 796 | 0 | 0 | 171 | Core.Object.Multiply_FloatFloat |
| 12 | 621 | 621 | 0 | 0 | 231 | Core.Object.LogInternal |
| 13 | 598 | 598 | 0 | 0 | 177 | Core.Object.Greater_FloatFloat |
| 14 | 436 | 436 | 0 | 0 | 155 | Core.Object.NotEqual_IntInt |
| 15 | 382 | 382 | 0 | 0 | 176 | Core.Object.Less_FloatFloat |
| 16 | 354 | 354 | 0 | 0 | 175 | Core.Object.Subtract_FloatFloat |
| 17 | 343 | 343 | 0 | 0 | 147 | Core.Object.Subtract_IntInt |
| 18 | 342 | 342 | 0 | 0 | 151 | Core.Object.Greater_IntInt |
| 19 | 334 | 334 | 0 | 0 | 216 | Core.Object.Subtract_VectorVector |
| 20 | 318 | 318 | 0 | 0 | 172 | Core.Object.Divide_FloatFloat |
| 21 | 317 | 317 | 0 | 0 | 184 | Core.Object.AddEqual_FloatFloat |
| 22 | 316 | 316 | 0 | 0 | 212 | Core.Object.Multiply_VectorFloat |
| 23 | 312 | 312 | 0 | 0 | 146 | Core.Object.Add_IntInt |
| 24 | 309 | 309 | 0 | 0 | 113 | Core.Object.GotoState |
| 25 | 301 | 301 | 0 | 0 | 174 | Core.Object.Add_FloatFloat |
| 26 | 267 | 267 | 0 | 0 | 153 | Core.Object.GreaterEqual_IntInt |
| 27 | 261 | 261 | 0 | 0 | 186 | Core.Object.Abs |
| 28 | 228 | 228 | 0 | 0 | 254 | Core.Object.EqualEqual_NameName |
| 29 | 220 | 220 | 0 | 0 | 215 | Core.Object.Add_VectorVector |
| 30 | 212 | 212 | 0 | 0 | 225 | Core.Object.VSize |
| 31 | 202 | 202 | 0 | 0 | 226 | Core.Object.Normal |
| 32 | 198 | 198 | 0 | 0 | 280 | Engine.Actor.SetTimer |
| 33 | 178 | 0 | 178 | 0 | 0 | Engine.Canvas.SetPos |
| 34 | 176 | 0 | 175 | 1 | 0 | Engine.Canvas.DrawText |
| 35 | 175 | 0 | 0 | 175 | 0 | AliceGame.AliceCheckpoint.GetAlicePlayerController |
| 36 | 173 | 167 | 0 | 6 | 299 | Engine.Actor.SetRotation |
| 37 | 163 | 0 | 163 | 0 | 0 | Engine.Actor.PlaySound |
| 38 | 160 | 0 | 160 | 0 | 0 | Engine.Actor.Spawn |
| 39 | 159 | 159 | 0 | 0 | 281 | Core.Object.IsInState |
| 40 | 158 | 0 | 100 | 58 | 0 | AliceGame.AliceGamePawn.IsDoingSpecialMove |
| 41 | 156 | 156 | 0 | 0 | 242 | Core.Object.EqualEqual_BoolBool |
| 42 | 155 | 155 | 0 | 0 | 122 | Core.Object.EqualEqual_StrStr |
| 43 | 153 | 0 | 0 | 153 | 0 | AliceGame.AliceGameInfo.getAliceGameEngine |
| 44 | 152 | 152 | 0 | 0 | 213 | Core.Object.Multiply_FloatVector |
| 45 | 151 | 151 | 0 | 0 | 267 | Engine.Actor.SetLocation |
| 46 | 149 | 149 | 0 | 0 | 284 | Core.Object.GetStateName |
| 47 | 149 | 149 | 0 | 0 | 197 | Core.Object.IsA |
| 48 | 139 | 0 | 139 | 0 | 0 | Core.Object.GetFuncName |
| 49 | 139 | 0 | 139 | 0 | 0 | Core.Object.NotEqual_InterfaceInterface |
| 50 | 129 | 129 | 0 | 0 | 3970 | Engine.Actor.SetPhysics |
| 51 | 124 | 124 | 0 | 0 | 255 | Core.Object.NotEqual_NameName |
| 52 | 116 | 0 | 29 | 87 | 0 | Engine.ParticleSystemComponent.SetTemplate |
| 53 | 113 | 0 | 0 | 113 | 0 | Engine.Actor.ConsoleCommand |
| 54 | 113 | 0 | 0 | 113 | 0 | Engine.DebugCameraController.ConsoleCommand |
| 55 | 113 | 0 | 0 | 113 | 0 | Engine.GameViewportClient.ConsoleCommand |
| 56 | 113 | 0 | 0 | 113 | 0 | Engine.PlayerController.ConsoleCommand |
| 57 | 112 | 0 | 112 | 0 | 0 | Engine.Actor.ClearTimer |
| 58 | 100 | 100 | 0 | 0 | 182 | Core.Object.MultiplyEqual_FloatFloat |
| 59 | 96 | 96 | 0 | 0 | 232 | Core.Object.WarnInternal |
| 60 | 93 | 93 | 0 | 0 | 195 | Core.Object.FRand |

Core-declared natives account for 27498 of the 28638 index-dispatched calls;
Engine adds the other 1140. The implementation order they imply is: the
arithmetic/compare/concat intrinsics, control (`GotoState`, `IsInState`), then
the name-dispatched Engine entry points (`Actor` spawn, sound, timer and
transform calls, `Canvas` drawing).

## Limits

- Counts are static call sites, not runtime frequency. Each token that names a
  native adds one, so a function called inside a loop counts once.
- Engine C++ calls into script are invisible here: events such as `Tick`,
  `Touch`, `PostBeginPlay`, delegates and state transitions are invoked by the
  engine, not by bytecode. A native with zero static references can still be
  essential; 1557 natives have none.
- Virtual-name attribution is ambiguous when several classes declare the same
  method name. The name's count is attributed once in the totals but copied
  onto every candidate native row in the CSV, so summing that column
  overcounts. 213 names are shared, 79 are called; the largest are
  `ConsoleCommand` (113 calls, 4 candidate classes), `SetTemplate` (87, 5),
  `TakeDamage` (37, 3), `PlayAnim` (33, 3) and `SetMaterial` (31, 3).
- Statically resolved call sites targeting script functions are not attributed
  to a native and are omitted; 4254 of the 5769 such sites target natives.
- The inventory covers all nine packages, including natives never reached in
  the shipped chapters; per-package counts include every declared native.
- Only 200 of the 2781 natives carry a nonzero `inative`. The remaining 2581
  are looked up by name in this game's packages; every index-dispatched call
  resolved (0 unknown indices, 0 bytecode walk failures).
