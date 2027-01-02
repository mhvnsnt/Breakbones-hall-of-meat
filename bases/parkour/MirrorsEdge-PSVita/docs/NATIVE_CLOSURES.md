# Native closure size

How much recompiled engine code each script native pulls in, to size the reimplementation work. `closure_*` is the native's generated body plus everything reachable through `sub_XXXXXXXX(ctx, base);`, `closure3_*` stops after 3 hops. `referenced`/`static_calls` come from `native_inventory.csv`, `own_bytes` is the generated body size, per-native data in `tests/golden/native_closures.csv`.

## Command

    python3 tools/native_closure.py

Run time 5.8 s (0.03 s of it traversal). Parsed 57,052 functions from 234 files (233.9 MB): 235,696 call sites, 183,192 to `sub_*` functions and 52,504 to register save/restore helpers, 169,432 distinct caller->callee pairs, 50,658 indirect sites.

Join coverage, then the closure-size distribution of the 1,194 referenced natives that have a symbol:

| item | value |
| --- | ---: |
| inventory natives (referenced / measured) | 2,781 (1,224 / 1,194) |
| natives with a symbol in the map | 2,682 of 2,882 records, 2,374 symbols (200 records have no inventory key, 99 inventory rows are unmapped) |
| symbols shared by several natives | 161 backing 498 records |
| closure_bytes <2 KB | 249 (20.9%) |
| closure_bytes 2-20 KB | 546 (45.7%) |
| closure_bytes 20-200 KB | 134 (11.2%) |
| closure_bytes 200 KB-2 MB | 247 (20.7%) |
| closure_bytes >2 MB | 18 (1.5%) |

## Largest closures (top 40 by closure_bytes)

| # | native | closure | # | native | closure |
| ---: | --- | ---: | ---: | --- | ---: |
| 1 | AliceGame.AliceGameEngine.LoadCheckpoint | 7.2 MB | 2 | AliceGame.AliceGameEngine.SaveCheckpoint | 6.1 MB |
| 3 | Engine.PlayerController.ClientFlushLevelStreaming | 5.9 MB | 4 | Engine.LocalPlayer.SpawnPlayActor | 5.0 MB |
| 5 | Engine.UIObject.SetPrivateBehavior | 4.6 MB | 6 | Engine.WorldInfo.SeamlessTravel | 4.2 MB |
| 7 | Engine.UIObject.SetWidgetStyleByName | 4.2 MB | 8 | Engine.UIScene.LogDockingStack | 4.0 MB |
| 9 | Engine.Actor.GetPackageGuid | 4.0 MB | 10 | Core.Object.DynamicLoadObject | 4.0 MB |
| 11 | Core.Object.FindObject | 3.9 MB | 12 | AliceGame.AliceGameKynapsePawn.CustomNPC | 3.6 MB |
| 13 | Engine.SkeletalMeshComponent.SetPhysicsAsset | 3.4 MB | 14 | Engine.SkeletalMeshComponent.ForceSkelUpdate | 3.4 MB |
| 15 | Engine.SkeletalMeshComponent.SetHasPhysicsAssetInstance | 3.4 MB | 16 | Engine.KActorFromStatic.MakeDynamic | 2.7 MB |
| 17 | Engine.Actor.Spawn | 2.6 MB | 18 | Engine.SeqAct_Interp.SetPosition | 2.0 MB |
| 19 | Engine.UICalloutButton.SetInputTag | 2.0 MB | 20 | Engine.UICalloutButton.SubscribeToInputProxy | 1.9 MB |
| 21 | Engine.UIComp_DrawString.SetScale | 1.9 MB | 22 | Engine.UIComp_DrawString.SetWrapMode | 1.9 MB |
| 23 | Engine.UIComp_DrawString.SetAlignment | 1.9 MB | 24 | Engine.UICalloutButton.UnsubscribeFromInputProxy | 1.9 MB |
| 25 | Engine.Actor.SetCollisionType | 1.9 MB | 26 | Engine.SkeletalMeshComponent.SetAnimTreeTemplate | 1.9 MB |
| 27 | AliceGame.AliceGamePawn.PlayQueuedSpeakLine | 1.9 MB | 28 | Engine.EmitterPool.GetPooledComponent | 1.8 MB |
| 29 | Engine.SkeletalMeshActor.PlayQueuedSpeakLine | 1.8 MB | 30 | Engine.GameUISceneClient.CreateScene | 1.8 MB |
| 31 | Engine.UIScreenObject.CreateWidget | 1.8 MB | 32 | Engine.WorldInfo.UpdateMusicTrack | 1.8 MB |
| 33 | Engine.UIComp_DrawImage.SetImage | 1.8 MB | 34 | Engine.UIRoot.SetDataStoreFieldValue | 1.8 MB |
| 35 | Engine.Actor.CreateAudioComponent | 1.7 MB | 36 | Engine.UIRoot.GetDataStoreFieldValue | 1.7 MB |
| 37 | Engine.WorldInfo.PrepareMapChange | 1.7 MB | 38 | Engine.UICalloutButtonPanel.GetCalloutInputProxy | 1.7 MB |
| 39 | Core.Object.StaticSaveConfig | 1.7 MB | 40 | Core.Object.SaveConfig | 1.7 MB |

## Most-called natives (top 40 by static calls)

| # | calls | native | closure | # | calls | native | closure |
| ---: | ---: | --- | ---: | ---: | ---: | --- | ---: |
| 1 | 3,675 | Core.Object.NotEqual_ObjectObject | 3.5 KB | 2 | 2,692 | Core.Object.AndAnd_BoolBool | 5.2 KB |
| 3 | 1,836 | Core.Object.Concat_StrStr | 199.1 KB | 4 | 1,552 | Core.Object.Not_PreBool | 2.4 KB |
| 5 | 1,261 | Core.Object.EqualEqual_IntInt | 3.4 KB | 6 | 1,207 | Core.Object.At_StrStr | 201.0 KB |
| 7 | 1,186 | Core.Object.OrOr_BoolBool | 5.3 KB | 8 | 1,143 | Core.Object.EqualEqual_ObjectObject | 3.4 KB |
| 9 | 1,000 | Core.Object.Less_IntInt | 3.6 KB | 10 | 839 | Core.Object.AddAdd_Int | 3.4 KB |
| 11 | 796 | Core.Object.Multiply_FloatFloat | 3.6 KB | 12 | 621 | Core.Object.LogInternal | 171.2 KB |
| 13 | 598 | Core.Object.Greater_FloatFloat | 3.8 KB | 14 | 436 | Core.Object.NotEqual_IntInt | 3.5 KB |
| 15 | 382 | Core.Object.Less_FloatFloat | 3.8 KB | 16 | 354 | Core.Object.Subtract_FloatFloat | 3.6 KB |
| 17 | 343 | Core.Object.Subtract_IntInt | 3.2 KB | 18 | 342 | Core.Object.Greater_IntInt | 3.6 KB |
| 19 | 334 | Core.Object.Subtract_VectorVector | 4.1 KB | 20 | 318 | Core.Object.Divide_FloatFloat | 310.6 KB |
| 21 | 317 | Core.Object.AddEqual_FloatFloat | 4.9 KB | 22 | 316 | Core.Object.Multiply_VectorFloat | 4.3 KB |
| 23 | 312 | Core.Object.Add_IntInt | 3.2 KB | 24 | 309 | Core.Object.GotoState | 639.1 KB |
| 25 | 301 | Core.Object.Add_FloatFloat | 3.6 KB | 26 | 267 | Core.Object.GreaterEqual_IntInt | 3.7 KB |
| 27 | 261 | Core.Object.Abs | 2.3 KB | 28 | 228 | Core.Object.EqualEqual_NameName | 3.9 KB |
| 29 | 220 | Core.Object.Add_VectorVector | 4.1 KB | 30 | 212 | Core.Object.VSize | 2.4 KB |
| 31 | 202 | Core.Object.Normal | 4.8 KB | 32 | 198 | Engine.Actor.SetTimer | 620.1 KB |
| 33 | 178 | Engine.Canvas.SetPos | 5.8 KB | 34 | 176 | Engine.Canvas.DrawText | 566.3 KB |
| 35 | 175 | AliceGame.AliceCheckpoint.GetAlicePlayerController | 1.1 KB | 36 | 173 | Engine.Actor.SetRotation | 1014.5 KB |
| 37 | 163 | Engine.Actor.PlaySound | 272.8 KB | 38 | 160 | Engine.Actor.Spawn | 2.6 MB |
| 39 | 159 | Core.Object.IsInState | 614.6 KB | 40 | 158 | AliceGame.AliceGamePawn.IsDoingSpecialMove | 2.9 KB |

## Big systems (top 30 callees, by closures x bytes)

Callees ranked by `closures x own bytes` over the 1,075 distinct closures behind those natives; none of them is a script native.

| symbol | closures | own bytes | closures x bytes |
| --- | ---: | ---: | ---: |
| SUB_82DD2158 | 367 | 35.4 KB | 12.7 MB |
| SUB_82318108 | 69 | 162.0 KB | 10.9 MB |
| SUB_82DD0910 | 367 | 17.9 KB | 6.4 MB |
| SUB_82DC19A8 | 131 | 41.7 KB | 5.3 MB |
| SUB_82DD1820 | 367 | 13.9 KB | 5.0 MB |
| SUB_82DB7C00 | 236 | 17.5 KB | 4.0 MB |
| SUB_82A39430 | 11 | 372.4 KB | 4.0 MB |
| SUB_82DD0680 | 367 | 10.4 KB | 3.7 MB |
| SUB_82DD2A50 | 367 | 10.0 KB | 3.6 MB |
| SUB_82DD15E0 | 367 | 8.5 KB | 3.1 MB |
| SUB_82A4CCF0 | 354 | 8.8 KB | 3.0 MB |
| SUB_82327C90 | 49 | 60.6 KB | 2.9 MB |
| SUB_825DDBC8 | 20 | 139.0 KB | 2.7 MB |
| SUB_822B26C0 | 54 | 50.4 KB | 2.7 MB |
| SUB_82DD0388 | 367 | 7.0 KB | 2.5 MB |
| SUB_823200C0 | 49 | 47.7 KB | 2.3 MB |
| SUB_82DD1478 | 367 | 5.8 KB | 2.1 MB |
| SUB_822B1BE8 | 49 | 40.1 KB | 1.9 MB |
| SUB_82DD0D18 | 367 | 5.1 KB | 1.8 MB |
| SUB_82DBFBF0 | 49 | 35.3 KB | 1.7 MB |
| SUB_82320D38 | 49 | 35.3 KB | 1.7 MB |
| SUB_82DD0560 | 367 | 4.4 KB | 1.6 MB |
| SUB_82DC80C0 | 52 | 30.9 KB | 1.6 MB |
| SUB_826007A8 | 29 | 51.5 KB | 1.5 MB |
| SUB_82311098 | 49 | 29.0 KB | 1.4 MB |
| SUB_82DC9B28 | 131 | 9.4 KB | 1.2 MB |
| SUB_82DBE008 | 367 | 3.2 KB | 1.2 MB |
| SUB_82DBD6C8 | 134 | 8.7 KB | 1.1 MB |
| SUB_82A35B80 | 11 | 98.6 KB | 1.1 MB |
| SUB_82DC7758 | 367 | 2.9 KB | 1.0 MB |

## Limits

- Indirect calls are counted once per `REX_CALL_INDIRECT_FUNC(ctr.u32);` site (50,658 sites, 21.7% of all call sites) and never followed: every closure is a lower bound, and for 376 of the 1,194 measured natives it is only the native's own body.
- The union of the measured closures is 3,731 functions (18.2 MB, 7.8% of the graph): the most engine code any referenced native can reach by direct calls.
- A closure is everything reachable, not the code the native uniquely needs; shared functions appear in hundreds of closures, so `closure_bytes` must not be summed across natives.
- 161 symbols back 498 natives (vtable thunks, identical exec stubs), so those natives report identical closures; 4 duplicate map keys keep the smaller body.
- 99 inventory natives have no symbol in the map, all 84 IpDrv natives and 15 Engine ones, so 30 referenced natives stay blank; 245 call symbols have no recompiled definition, all `__imp__*` imports, and are leaves.
- Largest closure: `AliceGame.AliceGameEngine.LoadCheckpoint`, 7.2 MB (3.1% of the graph, 1,019 indirect sites); direct calls stay local, so the numbers compare natives usefully, but the indirect sites inside each closure hide most of the real reach.
