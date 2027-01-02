# Engine natives

The Engine natives the first level and the most-called script reach, implemented
on top of `World` in `src/core/natives_engine.cpp` and registered by
`register_engine_actor_natives(vm, world)`. Behaviour comes from the game's own
recompiled bodies (`DEFINE_REX_FUNC(sub_*)` in
`mac-run/alice-mac/generated/default/alice_recomp.*.cpp`), reached through
`tests/golden/compat_matrix.csv` (`target_evidence`); parameter lists and call
counts come from `tests/golden/native_inventory.csv`.

A native with a script body is called through `EX_NativeParm` tokens: when the
call comes from script, the parameter readers (`Vm::get_*`) consume the caller's
argument expressions; when the host calls it as an event, they read the
parameter buffer. Optional parameters follow the compiled default in the
caller (`EX_EmptyParmValue`/`EX_EndFunctionParms` makes `Vm::last_parm_given()`
false), so every native that has one restores its declared default.

Natives marked **partial** implement everything script can observe (properties,
events, return values) and log once, per native, what the runtime does not
simulate. The log lines are also listed in `docs/KNOWN_DIVERGENCES.md`.

| Native | Recompiled | Behaviour implemented | Status |
|---|---|---|---|
| Engine.Actor.SetLocation | SUB_82588838 | read the vector; dead actor -> false; unchanged location -> true; otherwise write `Location` and return true | partial: no collision sweep, base movement or component transform |
| Engine.Actor.SetLocationNoCheck | SUB_825888D0 | same as SetLocation (the game's body forwards to the same mover) | partial, as above |
| Engine.Actor.SetRotation | SUB_82588968 | read the rotator; dead actor -> false; unchanged -> true; otherwise write `Rotation` and return true | partial: no attached-actor or component rotation |
| Engine.Actor.SetPhysics | SUB_82672A28 | compare and write `Physics`, then send `PhysicsChangedFor(self)` to `PhysicsVolume` | partial: no physics simulation |
| Engine.Actor.SetHidden | SUB_8258A2F8 | compare and write `bHidden` | partial: no render components to mark dirty |
| Engine.Actor.SetOwner | SUB_82588D68 | refuse a dead actor, the same owner and ownership cycles; `LostChild` on the old owner, `Owner` write, `Children` array move, `GainedChild` on the new owner | complete for script; `Children` is only maintained here (see divergences) |
| Engine.Actor.SetCollision | SUB_826A6398 | write `bCollideActors`, `bBlockActors`, `bIgnoreEncroachers` (all three optional, default false) | partial: the touch/volume pass reads the flags each tick; encroachment checks are not simulated |
| Engine.Actor.SetCollisionSize | SUB_825884C0 | write `CollisionHeight`/`CollisionRadius` on `CollisionComponent` when it exists | partial: no collision primitives or bounds update |
| Engine.Actor.SetCollisionType | SUB_82588570 | apply actor and collision-component flags and mirror the replicated mode | partial: no immediate touch refresh or PhysX reattachment |
| Engine.Actor.SetTickIsDisabled | SUB_8258A800 | write `bTickIsDisabled`; `World::tick` checks the same property, so the level's tick lists are not needed | complete |
| Engine.Actor.SetBase | SUB_826A64D8 | compare and write `Base`, then send `BaseChange` to the actor | partial: no floor offset, skeletal attachment or attachment movement |
| Engine.Actor.SetDrawScale | SUB_825885F8 | write `DrawScale` | partial: no component transform or bounds update |
| Engine.Actor.SetDrawScale3D | SUB_825886A0 | write `DrawScale3D` | partial, as above |
| Engine.Actor.IsInPersistentLevel | SUB_8258C690 | true when the actor's outer level is `WorldInfo`'s persistent level; the optional flag only accepts that level here | partial: no level streaming |
| Engine.Actor.AllActors | SUB_826A8768 | `Vm::iterate` over `World::actors()`, skipping dead actors and non-`BaseClass` actors; the `out` actor is written each iteration | partial: `InterfaceClass` is not filtered |
| Engine.Actor.DynamicActors | SUB_826A8A00 | as AllActors, additionally skipping `bStatic` actors | partial: `InterfaceClass` is not filtered |
| Engine.Actor.LocalPlayerControllers | SUB_826AB3C0 | iterates the controllers whose `Controller.Player` is set (the local player) | partial: no player/game viewport |
| Engine.Actor.GetALocalPlayerController | SUB_8258BDB8 | returns the first controller whose `Player` is set | partial: no player/game viewport |
| Engine.Actor.OverlappingActors | SUB_826AAE10 | iterator over `bCollideActors` actors whose primitive overlaps the actor, or a box of `Radius` at `Loc`; `BaseClass`, `bIgnoreHidden` filtered | partial: the radius test uses the actors' collision boxes, not the engine's cylinder hash |
| Engine.Actor.CollidingActors | SUB_826AA910 | iterator over the actors inside `Radius` of `Loc`, BaseClass filtered | partial: `bUseOverlapCheck`, `InterfaceClass` and `HitInfo` are read and not used |
| Engine.Actor.VisibleCollidingActors | SUB_826AA210 | as CollidingActors; in Mirror's Edge only those that nothing of the world and no mover hides from `Loc` | partial, as above |
| Engine.Actor.FindEventsOfClass | script body | answered from the Kismet registry (class, enabled, `MaxTriggerCount`, `Originator`) because the cooked array filter finds nothing in the instance `GeneratedEvents`; the native replaces the script body | complete for the events the runtime registers |
| Engine.WorldInfo.GetLocalPlayerPawn | SUB_82586310 | the `Pawn` of the first controller whose `Player` is set | complete for one local player |
| Engine.Pawn.IsAliveAndWell | SUB_825746A8 | `Health > 0` (float, int or byte property; AlicePawn's `Health` is the int 10000) and the actor is live | complete |
| AliceGame.AliceCheckPointManager.RegisterWhenApplyRecord / UnRegisterWhenApplyRecord / UpdateRegisterWhenChange | SUB_82A8AB68 family | read the actor and both names, log once | partial: no checkpoint save data |
| Engine.Actor.ConsoleCommand | SUB_82588290 | log the command (`bWriteToLog` defaults to true) and return an empty string | partial: no console/viewport |
| Engine.Actor.GetLanguage | SUB_8258CEE0 | returns `INT`, the packages' `.int` locale | partial: no platform locale (see divergences) |
| Engine.Actor.SetForcedInitialReplicatedProperty | SUB_82588DF0 | reads both parameters and logs once | partial: no network replication, so there is no list to keep |
| Engine.WorldInfo.IsConsoleBuild | SUB_825853F8 | `ConsoleType <= 1` (Any and Xbox 360 are console builds; the optional parameter defaults to Any) | complete: this build is the Xenon one |
| Engine.DecalComponent.GetDecalMaterial | SUB_8250A5F0 | return the `DecalMaterial` property | complete |
| Engine.InterpActor.SetShadowParentOnAllAttachedComponents | SUB_824FF2E0 | no script state; logs once | partial: no attached components |
| Engine.PrimitiveComponent.SetHidden | SUB_823FBB50 | write `HiddenGame` and `HiddenEditor` | partial: no render components |
| Engine.PrimitiveComponent.SetBlockRigidBody | SUB_827AA8F0 | write `BlockRigidBody` | partial: no physics body to update |
| Engine.MeshComponent.GetNumElements | SUB_823FCEC8 | returns 0 (no mesh asset is loaded) | partial: no mesh resources |
| Engine.GameEffectSpeedController.QueueReset | SUB_8225FFC8 | clears `SpeedControlParaQueue` and its two cursors | partial: no game-speed/time-dilation consumer |

| Engine.WorldInfo.AllControllers | SUB_826A5C30 | `Vm::iterate` over `World::actors()`, skipping dead actors and non-`BaseClass` actors (the same loop as AllActors) | partial: no net relevancy filter |
| Engine.WorldInfo.AllNavigationPoints | SUB_826A51D8 | as AllControllers, used with `Engine.PlayerStart` | partial: no navigation graph |
| Engine.WorldInfo.GetMapName | SUB_82585DA8 | the persistent level's package name; the prefix flag does not change it | complete for a single persistent level |
| Engine.WorldInfo.GetGameSequence | SUB_825851F0 | returns the persistent level’s Kismet root when initialized | implemented |
| Engine.WorldInfo.NotifyMatchStarted | SUB_82585628 | logs that the script flags are ignored | initial LevelLoaded outputs run through the world lifecycle |
| Engine.WorldInfo.IsInSeamlessTravel | SUB_82585B68 | false | complete: no map travel |
| Engine.GameEngine.GetOnlineSubsystem | SUB_825A8D80 | returns None, logs once | partial: no online subsystem |
| Engine.GameInfo.GetNextPlayerID | SUB_82586BF0 | returns a process-global counter and increments it | complete: the recompiled body is the same counter |
| Engine.GameInfo.GetGameEngine | SUB_82586D40 | returns `World::game_engine()` | partial: a bare engine object, no subsystems |
| AliceGame.AliceGameInfo.getAliceGameEngine | SUB_82A8AD60 | returns the same `World::game_engine()` object | partial: `CurrentUserID` stays -1 (no profile) |
| Engine.Pawn.SetAnchor | SUB_82574BD8 | writes `Anchor` | partial: the navigation handle and AnchorItem are not resolved |
| Engine.Pawn.ClearPathStep | SUB_825756E8 | no-op, logs once | partial: no navigation path |
| Engine.Pawn.SetDesiredRotation | SUB_82573A88 | writes `DesiredRotation`, `bDesiredRotationSet`, `bLockDesiredRotation`, `bUnlockWhenReached`; returns whether the rotator changed | partial: no rotation interpolation |
| Engine.Actor.AllOwnedComponents | SUB_826A9360 | `Vm::iterate` over the actor's `Components` array, filtered by `BaseClass` | partial: subobject components do not exist |
| Engine.Actor.TouchingActors | SUB_826A9578 | `Vm::iterate` over the actor's `Touching` array (written by the touch pass), filtered by `BaseClass` | partial: only the actors the pawn's pass has recorded |
| Engine.Actor.AttachComponent | SUB_8258A5D8 | adds the component to the actor's `Components` and sets its `Owner` and `bAttached` | partial: no component scene |
| Engine.Actor.Trace | SUB_826A70C8 | sweeps the segment/extent against the level collision; writes `HitLocation` (the contact point), `HitNormal` and `HitInfo.Actor`/`Component`; returns the owning level actor, or `HitLocation = TraceEnd`/None on a miss. With `bTraceActors` the nearest actor cylinder/box hit is compared with the world hit and the nearer wins | partial: actor primitives are axis-aligned boxes (cylinders are radius,radius,half-height); decals, terrain and complex collision are not traced |
| Engine.Actor.FastTrace | SUB_826A7C40 | the same world query, returns true when the segment is clear | partial, as Trace (no actor pass) |
| Engine.Actor.TraceComponent | SUB_826A7620 | the same world query limited to the named component's triangles; returns true on a hit | partial, as Trace |
| Engine.Actor.TraceActors | SUB_826A97C0 | the actor part of the trace as a foreach: computes the segment once, then yields `Actor`, `HitLoc`, `HitNorm` nearest first, filtered by `BaseClass` | partial: the actors' cylinders/boxes/bounds; placed static mesh geometry belongs to the world trace |
| Engine.Actor.MakeNoise | SUB_8258BB78 | reads both parameters, logs once | partial: no AI or hearing |
| Engine.Actor.EnableForceTranslucency | SUB_8258BDE8 | writes `bForceTranslucency` and `ForceTranslucencyAlpha` | partial: no renderer |
| Engine.PlayerController.SetViewTarget | SUB_82576F30 | writes `ViewTarget` | partial: no camera or viewport blend |
| Engine.PlayerController.HasClientLoadedCurrentWorld | SUB_82576E10 | true | complete for a local listen server |
| Engine.PlayerController.GetPlayerNetworkAddress | SUB_82575E70 | `127.0.0.1:0` | partial: no net driver |
| Engine.PlayerController.ClientUpdateLevelStreamingStatus | SUB_82577138 | reads all four parameters, logs once | partial: no level streaming |
| Engine.PlayerController.ClientFlushLevelStreaming | SUB_82577330 | no-op, logs once | partial: no level streaming |
| Engine.InventoryManager.InventoryActors | SUB_826AB1A8 | `Vm::iterate` over `InventoryChain` and the `Inventory.Inventory` links | complete for script inventory |
| Engine.HUD.GetConfigSettings | SUB_822F4508 | no-op, logs once | partial: no HUD renderer |
| Engine.UIInteraction.GetDataStoreClient | SUB_82510208 | returns None | partial: no Scaleform/UI data store |
| Engine.PrimitiveComponent.SetTranslation | SUB_823FC640 | writes `Translation` | partial: no component transform or bounds update |
| Engine.PrimitiveComponent.SetLightEnvironment | SUB_823FBD00 | swaps `LightEnvironment` and `PreviousLightEnvironment` | partial: no lighting |
| Engine.PrimitiveComponent.SetShadowParent | SUB_823FBC30 | writes `ShadowParent` and `bHasExplicitShadowParent` | partial: no shadows |
| Engine.SkeletalMeshComponent.AttachComponent | SUB_82712E00 | writes the component's `AttachedToSkelComponent` | partial: no skeleton or bone attachment |
| Engine.SkeletalMeshComponent.SetParentAnimComponent | SUB_82713BE0 | writes `ParentAnimComponent` | partial: no animation |
| Engine.SkeletalMeshComponent.SetAnimTreeTemplate | SUB_827159D8 | writes `AnimTreeTemplate` and `bAnimTreeInitialised` | partial: no animation tree evaluation |
| Engine.SkeletalMeshComponent.AllAnimNodes | SUB_82715BA8 | runs the loop skeleton and yields nothing | partial: no animation tree |
| Engine.MeshComponent.SetMaterial | SUB_823FCE20 | stores `Material` at `ElementIndex` in the `Materials` array | partial: nothing renders |
| Engine.MaterialInstanceTimeVarying.ClearRenderingThreadParameterMaps | SUB_82A8D768 | no-op, logs once | partial: no render thread |
| Engine.FaceFXAsset.MountFaceFXAnimSet | SUB_82581A60 | no-op, logs once; in Mirror's Edge it mounts the set ([the faces](engine/rule-face-clips.md)) | partial: no FaceFX in the other game |
| GFxUI.GFxMovie.Start | SUB_82A0A4E8 | reads `StartPaused`, returns false | partial: no Scaleform |
| GFxUI.GFxMovie.Advance | SUB_82A0B248 | reads `Time`, logs once | partial: no Scaleform |
| GFxUI.GFxMovie.SetFocus | SUB_82A0AD88 | reads both flags, logs once | partial: no Scaleform |
| AliceGame.AlicePawn.UpdateAliceDressLoading | SUB_82AAE690 | logs once | partial: no dress streaming |
| AliceGame.AlicePawn.AttachToEvent | SUB_82AABFD0 | reads the class, logs once | partial: no Kismet events |
| AliceGame.AlicePawn.GetVorpalBlade | SUB_82AAD2B8 | finds the first `AliceGame.VorpalBlade` in the inventory chain | complete for script inventory |
| AliceGame.AlicePawn.GetHobbyHorse | SUB_82AAD300 | same for `AliceGame.HobbyHorse` | complete for script inventory |
| AliceGame.AlicePawn.GetUserWonderlandDress | SUB_82AAE5C8 | returns `CurWonderlandDress` | partial: no profile |
| AliceGame.AlicePawn.SetCurAbilityCamera / SetCurCameraPreset | SUB_82AADB28 / SUB_82AADF18 | zeros the out struct | partial: no cameras |
| AliceGame.AlicePawn.GetCurAbilityCamera / GetCurCameraPreset / GetActiveCameraPreset | SUB_82AADCB0 / SUB_82AAE0A0 / SUB_82AAD968 | zero the out struct and return false when live camera bindings are unavailable | partial: live camera bindings replace the fallback where enabled |
| AliceGame.AlicePawn.SavePreviousAbilityCamera / GetPreviousAbilityCamera / IsPreviousAbilityCamera / RestorePreviousAbilityCamera | SUB_82AADE20 / SUB_82AADE40 / SUB_82AADD68 / SUB_82AADEF8 | save the live camera reference, read or compare its record, and restore and clear the saved slot | complete for script camera state |
| AliceGame.AlicePawn.GetActiveCameraPresetNum | SUB_82AAD920 | returns 0 | partial: no cameras |
| AliceGame.AlicePawn.SetCurAbilityCameraNull / SetCurCameraPresetNull | SUB_82AADBD8 / SUB_82AADFC8 | log once | partial: no cameras |
| AliceGame.AliceGamePawn.AutoSetMaterialsForAllSkelComponents | SUB_82AAAF50 | reads the flag, logs once | partial: no mesh or materials |
| AliceGame.AliceGamePawn.SetMeshTranslationOffset | SUB_82573D58 | reads both parameters, logs once | partial: no mesh component |
| AliceGame.AlicePlayerController.DLCGetStatus | SUB_82AB29B0 | returns 0 (not installed) | partial: no DLC/online store |
| AliceGame.AttackActorInfo.Reset | SUB_824C9360 | clears `AttackActor`, the trigger counters, `bShieldDamage` and both actor lists | complete |
| AliceGame.AliceCheckPointManager.RegisterWhenPostBeginPlay | SUB_82A8AB68 | reads the actor, logs once | partial: checkpoint saving is not implemented |
| Engine.PlayerController.IsLocalPlayerController / Engine.Controller.IsLocalPlayerController | SUB_824E2570 | true when the controller's `Player` is an `Engine.LocalPlayer` | complete for the one local player the host creates |
| Engine.PlayerController.SetOnlyUseControllerTiltInput | SUB_82576918 | reads the bool, logs once | partial: controller tilt is not simulated |
| Engine.PlayerController.SetUseTiltForwardAndBack | SUB_825769B8 | reads the bool, logs once | partial, as above |
| Engine.PlayerController.SetControllerTiltActive | SUB_82576878 | reads the bool, logs once | partial, as above |
| Engine.PlayerController.SetControllerTiltDesiredIfAvailable | SUB_825767D8 | reads the bool, logs once | partial, as above |
| Engine.PlayerController.IsControllerTiltActive | SUB_82576790 | false | partial: no tilt hardware |
| AliceGame.AlicePlayerController.DoesAliceGameSupportSecondController | SUB_82AB1268 | false (one local player), logs once | partial: no second local player |
| Engine.Camera.SetViewTarget | SUB_825727C0 | writes `ViewTarget`, reads the optional transition params | partial: no viewport or camera blend |
| Engine.Pawn.SetRemoteViewPitch | SUB_82574B50 | `RemoteViewPitch = NewRemoteViewPitch >> 8` | complete for the property |
| Engine.Pawn.IsDoingASpecialMove / AliceGame.AliceGamePawn.IsDoingASpecialMove | SUB_82A8EA50 | `SpecialMove != SM_None` (the byte enum's 0) | complete |
| Engine.Engine.GetAudioDevice | SUB_8258D580 | returns one VM-owned `Engine.AudioDevice` when the caller belongs to the registered audio world. Created on first use. Returns None without a matching runtime. World teardown releases the runtime and its cached reference | partial: mixing runs in the host audio runtime |
| AliceGame.AlicePlayerController.GeneratingBinkVideos | SUB_82AB1680 | reads `fDeltaTime`, logs once | partial: no Bink playback |
| AliceGame.AlicePlayerController.PlayBinkFile | SUB_82AB12B0 | reads the file name and both flags, logs once | partial, as above |
| AliceGame.AlicePlayerController.PauseBinkFile | SUB_82AB14A0 | reads the flag, logs once | partial, as above |
| AliceGame.AlicePlayerController.StopBinkFile | SUB_82AB13E8 | logs once | partial, as above |
| AliceGame.AlicePlayerController.IsPlayingBinkFile | SUB_82AB1408 | false, logs once | partial, as above |
| GFxUI.GFxMovie.ActionScriptVoid | SUB_82A22678 | reads the path, logs once | partial: no Scaleform |

## Combat-path Engine natives (W1 closure batch)

The standard Engine natives on Alice's combat path (registry gaps from
`exchange/results/w1-combat-native-closure.csv`, behaviour per the UE3
reference and `exchange/specs/SPEC-W1-combat-native-gaps.md`). Each keeps the
script-visible state the engine writes and logs once what is not simulated.
One unit case per native lives in `tests/unit/test_w1_natives.cpp`.

| Native | Recompiled | Behaviour implemented | Status |
|---|---|---|---|
| Engine.Actor.AutonomousPhysics | SUB_82588C90 | PHYS_RigidBody+ROLE_Authority early-out; `Acceleration` rounded to 0.1 (`0.1f * int(10 * a)`) | partial: performPhysics is the host pawn tick (movement.cpp), not re-run here |
| Engine.Actor.ComponentList | SUB_826A9138 | `Vm::iterate` over the actor's `Components` filtered by `BaseClass` | partial: as AllOwnedComponents, no subobject components |
| Engine.Actor.DrawDebugBox / Cone / Cylinder / Line | SUB_82589428 / 82589C68 / 82589A60 / 825890F0 | consume all parameters; nothing is drawn | partial: no debug line batcher / renderer |
| Engine.Actor.IsPlayerOwned | SUB_823D6CB0 | `GetTopOwner()->GetAController()->bIsPlayer` (owner chain, controller/pawn dispatch) | complete for script |
| Engine.Actor.Move | 0x82588738 (native 266) | `Location += Delta`, returns true for a live actor; the reference declares the native without a body, and its sibling `moveSmooth` shows the `MoveActor(this, Delta, Rotation, 0, Hit)` call | partial: no collision sweep, as for SetLocation |
| Engine.Actor.SetNetUpdateTime | SUB_8258BFC0 | `NetUpdateTime = NewUpdateTime` | complete |
| Engine.ActorComponent.DetachFromAny | SUB_82571BE0 | checks `bAttached` and membership in the owner's `Components` for direct actor detach. Looks for skeletal attachments by parent pointer or by searching the owner's component arrays and nested skeletal attachments. Clears the skeletal link and preserves unrelated actor ownership | partial: no component scene, streaming notification or PhysX release |
| Engine.Camera.PlayCameraAnim | SUB_825728E0 | takes an instance from `FreeAnims` or lazily creates one up to the eight-instance limit. Writes the play parameters and adds it to `ActiveAnims`. Draws the RNG for random start only. `bSingleInstance` updates parameters and preserves playback time and looping | partial: instance timing is tracked without interp-track playback |
| Engine.Camera.StopCameraAnim | SUB_82572D78 | immediate or zero-blend stops finish the instance and return it to `FreeAnims`. Other stops begin blend-out. Camera ticks recycle instances after blend-out or natural completion | partial, as above |
| Engine.ClothComponent.DeleteSimulator | SUB_82537518 | logs once | partial: no cloth simulator exists to tear down |
| Engine.EmitterCameraLensEffectBase.UpdateLocation | SUB_824FF038 | flips the camera rotation's X/Y axes for the new `Rotation` (matrix->rotator), `Location = CamLoc + X * DistFromCamera * detmath::tan(BaseFOV/2)/detmath::tan(FOV/2)` | partial: particle system and component update not simulated |
| Engine.Engine.IsEditor | SUB_825853E0 | returns false (this is the game) | complete |
| Engine.Pawn.GetPawnViewLocation | 0x82575308 | `Location + (0,0,BaseEyeHeight)`; native event with no override in the cooked AliceGame script | complete |
| Engine.ParticleSystemComponent.KillParticlesForced | SUB_824FF798 | walks `EmitterInstances` in ascending order, skips null slots, force-kills each instance with argument 0 | partial: no emitter instance exists before the ARCH7 particle runtime, so the walk kills nothing |
| Engine.Pawn.GetViewRotation | 0x825752A0 | `Controller.Rotation`; without a controller, a non-authority pawn viewed by the local PlayerController takes its `BlendedTargetViewRotation`; otherwise the pawn `Rotation` | complete for the single local player |
| Engine.Pawn.IsPlayerPawn | SUB_82575258 | `Controller && Controller->bIsPlayer` | complete |
| Engine.Pawn.SetRootMotionInterpCurrentTime | SUB_82575708 | `RootMotionInterpCurrentTime = inTime` | partial: skel-pose root-motion extraction not simulated |
| Engine.PhysicsAsset.DetectAABBHitGround | SUB_824F2AE8 | builds the receiver asset's bounds from the current host bone pose, tests the ground box and writes contact and material on overlap | host pose only, with optional debug bounds recorded in the VM log |
| Engine.PhysicsAssetInstance.GetTotalMassBelowBone | SUB_824F2EE0 | returns 0 (no bodies participate in the sum) | partial: no articulated bodies |
| Engine.PhysicsAssetInstance.SetAllMotorsAngularDriveParams / SetAllMotorsAngularPositionDrive | SUB_824F3698 / 824F3400 | consume parameters, log once | partial: no motors on any body |
| Engine.PhysicsAssetInstance.SetNamedBodiesFixed / SetNamedRBBoneSprings | SUB_824F3050 / 824F3C90 | consume the bone-name array and parameters, log once | partial: no bodies to fix or spring |
| Engine.PlayerController.GetViewTarget | SUB_825770F0 | PlayerCamera branch: pending target, then camera `ViewTarget`, validity-checked, pawn fallback, controller `ViewTarget` synced; otherwise `ViewTarget` with pawn/controller fallback (written) | partial: no PRI/RealViewTarget follow or blend events |
| Engine.PrimitiveComponent.AddImpulse | SUB_827AB8B8 | consumes impulse/position/bone/bVelChange, logs once | partial: no rigid body |
| Engine.PrimitiveComponent.SetCullDistance | SUB_823FBDC8 | writes `CachedMaxDrawDistance` when it changes | partial: no deferred reattach |
| Engine.PrimitiveComponent.SetRBChannel | SUB_827AD1E0 | writes the `RBChannel` byte | partial: no physics bodies to update |
| Engine.PrimitiveComponent.SetRBCollidesWithChannel | SUB_827AD078 | sets the channel bit of the `RBCollideWithChannels` bitfield struct (field index = channel) | partial, as above |
| Engine.PrimitiveComponent.WakeRigidBody | SUB_827AA688 | consumes the bone name, logs once | partial: no rigid body to wake |
| Engine.RB_BodyInstance.EnableBoneSpring | SUB_824F4B18 | writes `bEnableBoneSpringLinear`/`bEnableBoneSpringAngular`, consumes the target matrix | partial: no PhysX spring joint |
| Engine.SkeletalMeshComponent.FindBodyInstanceNamed | SUB_82717158 | returns None | partial: no body instances exist |
| Engine.UILabel.SetValue | SUB_8252C4E0 | stores the text in `DataSource.MarkupString` | partial: no UI renders or data store resolves |
| Engine.Terrain.GetLayerAlpha | SUB_824EFEB0 | inverts the actor transform, rounds and clamps to a heightmap vertex, and reads the cooked alpha byte for each layer divided by 255. Missing maps return 0 | Alice-specific native. The reference confirms the vertex transform and raw alpha lookup. Whether Alice composes layer weights in this native is unverified |

## Actor touch, volumes and actor traces

`src/core/actor_collision.{h,cpp}` is the actor layer over the level collision
world (`src/core/collision.{h,cpp}`, docs/COLLISION.md). The engine names and
the order it follows:

| Step | Engine name / evidence | Behaviour implemented |
|---|---|---|
| Primitive | `UPrimitiveComponent` / `UCylinderComponent` / `UBoxComponent` / `UVolume::Brush` | `ActorShape` reads `CollisionRadius`/`CollisionHeight` (a half height, as `Engine.CylinderComponent` stores it), `BoxExtent`, or the brush `Model`'s `FBoxSphereBounds`. Placed `StaticMeshComponent` actors are the world geometry, so they are not repeated. |
| Move query | `AActor::MoveSmooth` (SUB_82672DA0), `AActor::Touch` | each pawn move also sweeps the blocking actors' boxes (`actor_blocking_sweep`); a blocking actor sends `Bump(Other, OtherComp, HitNormal)` on both actors instead of `HitWall`. |
| Touch begin | `AActor::Touch`, `AActor::PostTouch` | when a moved pawn's box starts overlapping an actor with `bCollideActors`, both `Touching` arrays gain the other actor, the touched actor receives `Touch` then `PostTouch`, the mover receives `Touch`, and the Kismet events attached to either actor are checked (`Touched`, output 0). |
| Touch end | `AActor::UnTouch` | when the pair separates the arrays lose each other, both actors receive `UnTouch`, and the events fire `UnTouched` (output 1). |
| Trigger limits | `USeqEvent_Touch::CheckTouchActivate` (SUB_826C2690), `CheckUnTouchActivate` (SUB_826C2798) | `bPlayerOnly` requires the instigator's `Controller.Player`; `ClassProximityTypes` / `IgnoredClassProximityTypes` are tested with `is_a`; `bAllowDeadPawns` rejects a pawn with `Health <= 0`; `bUseInstigator` picks the activator. `MaxTriggerCount` and `ReTriggerDelay` are enforced by `Kismet::activate_event`. |
| Force overlap | `SeqEvent_Touch.bForceOverlapping` | the first pass after the pawn is placed reports an existing overlap as a touch, which is how the checkpoint start fires the Doctor_Ins event (the shipped game leaves Alice inside the trigger). |
| Volume enter | `UVolume::Encompasses` (SUB_826AE0F8), `UVolume::EncompassesPoint` (SUB_826AE178) | each pawn's volume set is tested every tick from the brush bounds; entering sends `ActorEnteredVolume(Other)` to the volume and, for a `PhysicsVolume`, writes `Pawn.PhysicsVolume` and sends `PhysicsVolumeChange(NewVolume)`. |
| Volume leave | `AActor::ActorLeavingVolume`, `APawn::PhysicsVolumeChange` | leaving sends `ActorLeavingVolume(Other)`; a physics volume clears `Pawn.PhysicsVolume` and sends `PhysicsVolumeChange(None)`. |
| Actor trace | `AActor::TraceActors` (SUB_826A97C0), `AActor::Trace` with `bTraceActors` (SUB_826A70C8), `AActor::TouchingActors` (SUB_826A9578) | actor boxes are swept by the same segment; `Trace` returns the nearer of the world and actor hits when `bTraceActors` is set; `TraceActors` iterates the actor hits nearest first; `TouchingActors` iterates the `Touching` array. |

The narrow phase treats a cylinder as its axis-aligned box
`(radius, radius, half height)` and a brush volume as its oriented
`FBoxSphereBounds` box. In Mirror's Edge two cylinders touch as circles
(`bodies_touch`). `Actor.Trace` with `bTraceActors` and `TraceActors`
return the actor's `CollisionComponent` in `HitInfo.Component` only for
components that exist; a level `BlockingVolume` is not an actor hit (its brush
is world geometry).

Divergences recorded in `docs/KNOWN_DIVERGENCES.md`: no encroachment
(`EncroachingOn`/`EncroachedBy`), no collision hash for two non-pawn movers, no
per-polygon non-convex volume containment, and no complex-collision flags.

## Game startup on the host

`src/core/game.cpp` runs the game part of `UGameEngine::LoadMap` in the order the
game's cooked script expects. The class comes from the config string
`Engine.GameInfo.DefaultGameType`; `Engine.GameInfo.GetDefaultGameClassPath`
reads it (`PathName(DefaultGameType)`). The static default
`Engine.GameInfo.SetGameType` returns the `Class` property (the class the event
was invoked on), so it does not choose the class in this build.

| Step | Event | Evidence and script-visible effect |
|---|---|---|
| 1 | read `DefaultGameType` | `Engine.GameInfo.DefaultGameType` is a config `StrProperty`; the cooked value is `AliceGame.AliceGameInfo` (`Engine.GameInfo.GetDefaultGameClassPath`, 31 B) |
| 2 | set `WorldInfo.NetMode = NM_ListenServer` | the Xenon process is server and client; `Engine.GameInfo.RestartPlayer` aborts when `bRestartLevel` is set in any other non-server mode |
| 3 | `Engine.Actor.Spawn(GameClass)` | `UGameEngine::LoadMap` spawns the GameInfo before the world begins play |
| 4 | `WorldInfo.Game = GameInfo` | `err`/`InitGame` spawn children that read `WorldInfo.Game` |
| 5 | `Engine.GameInfo.InitGame(Options, out ErrorMessage)` | 2022 B: clamps `MaxPlayers`/`MaxSpectators`, `GameDifficulty`, `TimeLimit`; spawns `BroadcastHandler`, `AccessControl` and `CheckPointManager`; reads the online subsystem |
| 6 | `Engine.GameInfo.InitGameReplicationInfo()` | 74 B: `ReceivedGameClass` on `GameReplicationInfo` (None here, guarded) |
| 7 | `World::begin_play` | `Engine.Actor.PreBeginPlay` (358 B) for every actor, then `PostBeginPlay` and `SetInitialState`; `AliceGameInfo.PostBeginPlay` (377 B) spawns `RemoteSpeaker_Generic` and `AliceSpeechManager`, `Engine.GameInfo.PostBeginPlay` (97 B) clamps `MaxIdleTime` |
| 8 | `Engine.GameInfo.PreLogin(Options, Address, out ErrorMessage)` | 375 B: AccessControl and perf/spectator options; none apply to the local player |
| 9 | `Engine.GameInfo.Login(Portal, Options, UniqueId, out ErrorMessage, out PlayerController)` | 2903 B: `FindPlayerStart` (627 B) -> `SpawnPlayerController` (53 B, `Engine.Actor.Spawn` of `PlayerControllerClass`) -> StartSpot/PRI -> `GetNextPlayerID` -> `ChangeName` |
| 10 | `Engine.GameInfo.PostLogin(PlayerController)` | 1318 B: counters, `GetPlayerNetworkAddress`, `GenericPlayerInitialization` (265 B), then `RestartPlayer` (1874 B) |
| 11 | `Engine.GameInfo.RestartPlayer(PC)` | 1874 B: `FindPlayerStart` -> `ChoosePlayerStart` (391 B) -> `RatePlayerStart` -> `SpawnDefaultPawnFor` -> `Possess` -> `SetPlayerDefaults` |
| 12 | `AliceGameInfo.SpawnDefaultPawnFor(PC, StartSpot)` | 433 B: sets `AliceArcheTypeID = 1`, spawns `DefaultPawnClass` with `AliceCachedArcheType[1]`, then `AlicePlayerController.PostSpawnPawn` |
| 13 | `Controller.Possess(Pawn, false)` / `AlicePlayerController.Possess` | 328 B / 651 B: `Pawn.PossessedBy`, `Controller.Pawn`, `SetFocalPoint`, `Restart`; the Alice override asks `getAliceGameEngine.CurrentUserID` and skips persistent save loading when it is -1 |

The PlayerStart used on the first level is
`Chapter1_L1_P.TheWorld.PersistentLevel.PlayerStart_0`; the pawn spawns at its
`Location` and `Rotation.Yaw`. The local player and its camera are created
between Login and PostLogin (next section); there is still no viewport, so the
camera POV is kept by the host rather than `UpdateCamera`.

## Local player, input and the player tick (host)

The cooked script has the whole client side of a local player; only the
`ULocalPlayer` object and the frame driver are engine natives.

| Step | Event / native | Evidence and script-visible effect |
|---|---|---|
| 1 | create `Engine.LocalPlayer` | the engine-native `Engine.LocalPlayer.SpawnPlayActor` (SUB_8257CCC0) owns the local player; the class's `Actor`, `CurrentNetSpeed`, `ConfiguredLanSpeed` and `ControllerId` are the fields `GameInfo.PostLogin` and the input system read |
| 2 | `PlayerController.Player = local player` | `GameInfo.PostLogin` (1318 B) reads `NewPlayer.Player.CurrentNetSpeed`; `AlicePlayerController.Possess` asks `getAliceGameEngine.CurrentUserID` |
| 3 | `Engine.PlayerController.InitInputSystem` (492 B) | asserts `PlayerInput == None`, creates `new(self) InputClass` (`AliceGame.AlicePlayerInput`), adds it to `Interactions`, calls `RegisterOnlineDelegates` and the three tilt-input setters; `AlicePlayerController.InitInputSystem` (233 B) calls the super and `PlayerInput.InitControlLayout` |
| 4 | `Engine.PlayerController.SpawnPlayerCamera` (166 B) | spawns `CameraClass` (`AliceGame.AlicePlayerCamera`, owned by the controller) and calls `InitializeFor(self)`; `AliceGameInfo.SpawnDefaultPawnFor` (433 B) needs `NewPlayer.PlayerCamera` when it calls `InitializeFor(ResultPawn)` |
| 5 | `Engine.PlayerController.PlayerTick` (288 B) | if `PlayerInput != None`: `PlayerInput.PlayerInput(DeltaTime)`; if `bUpdatePosition`: `ClientUpdatePosition`; `PlayerMove(DeltaTime)`; `AdjustFOV(DeltaTime)` |
| 6 | `PlayerInput.PlayerInput` | `Engine.PlayerInput.PlayerInput` (1283 B) and `AliceGame.AlicePlayerInput.PlayerInput` (1947 B): `RawJoyUp = aBaseY`, `aBaseY *= 2 * MoveForwardSpeed`, `aForward += aBaseY`, `Outer.HandleWalking`, `InputVector = (aForward, aStrafe, 0)` |
| 7 | `PlayerMove` in the current state | `AliceGame.AlicePlayerController.PlayerWalking.PlayerMove` (2694 B): `UpdateAccel` -> `UpdateDeltaRotation` -> `ProcessMove` (Role 3) or `ReplicateMove` (Role < 3) |
| 8 | `ProcessMove` | `AliceGame.AlicePlayerController.PlayerWalking.ProcessMove` (330 B): `Pawn.Acceleration = newAccel`, `Pawn.SetRotation(Pawn.Rotation + DeltaRot)`, `CheckJumpOrDuck` |
| 9 | pawn physics | the engine's `APawn` tick (native C++, no script body: `Engine.Pawn` has no `Tick` and `Engine.Actor.Tick` is empty) integrates `Velocity`, clamps to `GroundSpeed`, applies the physics volume's `GroundFriction`, and turns towards `DesiredRotation` at `RotationRate` (`src/core/movement.cpp`) |

The host runs the world's actor ticks first (`World::tick`: `Tick` event, the
pawn physics inserted where `APawn::Tick` runs, state code, timers), then the
local player's `PlayerTick`, then the Kismet tick. This is the engine order:
the script has no caller of `PlayerTick` except the two overrides that call
their super (`Engine.PlayerController.WaitingForPawn.PlayerTick` 185 B,
`AliceGame.AlicePlayerController.PlayerTick` 3206 B); the empty
`Engine.GameViewportClient.Tick` event (3 B) belongs to the viewport client
whose C++ `Tick` drives the local players after `UWorld::Tick`. The move
produced in frame N therefore reaches the pawn in frame N+1, as it does in
UE3.

Input is the raw device state: at the start of every frame the host zeroes the
accumulators (`aBaseX/Y/Z`, `aForward`, `aStrafe`, `aUp`, `aTurn`, `aLookUp`,
`aMouseX/Y`) and writes the scheduled raw axes on the script `PlayerInput`
object before `PlayerTick`. `amr_world --input` names the axes the cooked
`[Engine.PlayerInput]` bindings use: `forward`/`back` are `aBaseY`
(`MoveForward`/`MoveBackward`, Speed ±1), `strafe` is `aStrafe`,
`turnkey` is `aBaseX` (`TurnLeft`/`TurnRight`, Speed ±200), `lookup` is
`aLookUp`, `up` is `aUp`; `turn` is the raw gamepad look axis `aTurn`,
`mousex`/`mousey` are `aMouseX`/`aMouseY`. `--input forward:30-150` drives it.

The camera has no viewport, so `AlicePlayerController.UpdateRotation` writes
the control rotation (`Engine.Actor.SetRotation` on the controller) and
`Engine.Camera.GetCameraViewPoint` returns `CameraCache.POV`. The host keeps
that POV on the pawn's eye location and the controller's yaw before every
`PlayerTick`, which is what `ProjectInputToCameraSpace` reads to turn the raw
forward axis into a world direction.

## Pawn movement over the level collision

`src/core/movement.cpp` reproduces `APawn::physWalking` and
`APawn::physFalling` (`Engine/Src/UnPhysic.cpp` in `docs/UE3_COMPATIBILITY_
MATRIX.md`) over the geometry of `docs/COLLISION.md`. The pawn cylinder is
`Engine.Default__Pawn.CollisionCylinder` (`CollisionRadius` 34,
`CollisionHeight` 78, the half height) from the cooked CDOs and is approximated
by the axis-aligned box inscribed in it, extent
`(34/√2, 34/√2, 78)` = `(24.04, 24.04, 78)`. The cooked
`Engine.Pawn.MaxStepHeight` (35) and `WalkableFloorZ` (0.7),
`Engine.PhysicsVolume.GroundFriction` (8 s^-1), `TerminalVelocity` (3500) and
`AirControl` (0.05), and `Engine.WorldInfo.DefaultGravityZ` (-750) are read
from the packages (the level has no `PhysicsVolume` actor, so the default
volume's values apply).

`PHYS_Walking` integrates `Acceleration` (clamped to `AccelRate`), clamps the
horizontal speed to `GroundSpeed`, decays it with `GroundFriction` when no
acceleration is set, sweeps the move, slides along a wall, steps up
`MaxStepHeight` when the raised move is clear and the top is flat, and snaps
to a walkable floor up to `MaxStepHeight` below (or switches to
`PHYS_Falling` when none is there). `PHYS_Falling` adds gravity, clamps the
fall to `TerminalVelocity`, steers with `AirControl`, sweeps the move, and
lands on a walkable floor: physics returns to `PHYS_Walking` and `Landed` is
sent. A blocked steep surface sends `HitWall`; `Bump` is sent only for a
blocking pawn-like actor (this level has none). The walking velocity is
rescaled to the distance actually moved, so a stopped pawn reports speed 0.
`DesiredRotation` is interpolated at `RotationRate` (the cooked CDO's 20,000
units/s on each axis), clearing `bDesiredRotationSet` and
`bUnlockWhenReached` when reached.

The level collision is built once after `adopt_levels` and installed before
`start_game`; `install_level_collision` also keeps the startup level set as
the pawn's walking world, while the trace world grows with the streamed
levels. `place_pawn_on_floor` snaps the spawned pawn onto the walkable floor
below it (the spawn is a few units above the floor).

The event names the script expects are the cooked `Engine.Actor.Landed`
(`HitNormal`, `FloorActor`), `Engine.Actor.HitWall` (`HitNormal`, `Wall`,
`WallComp`) and `Engine.Actor.Bump` (`Other`, `OtherComp`, `HitNormal`);
positions in the script's own events use the same parameter names.

In the first level the controller's `UpdateAccel` sets `Pawn.GroundSpeed` from
`MaxRunningSpeed` (585) while moving and `MaxWalkingSpeed` (150) when idle; the
pawn's own CDO has 400 and `AccelRate` 2048.

The cooked Engine package has no script body for `Pawn.Move`, `MoveSmooth` or
`AutonomousPhysics` on this path (they are C++ natives; `Engine.Pawn` declares
no `Tick` and `Engine.Actor.Tick` is empty). The natives the path does reach
are the transform and direction ones: `Engine.Actor.SetRotation`,
`Engine.Pawn.SetDesiredRotation`, `Engine.Pawn.SetRemoteViewPitch`,
`Engine.Actor.SetPhysics` (called by index from `Pawn.SetMovementPhysics`) and
the input axes. `movement.cpp` is the C++ tick those natives feed. The
recompiled/native names this pass follows: `APawn::physWalking`,
`APawn::physFalling`, `AActor::MoveSmooth` (`SUB_82672DA0`),
`UPhysicsVolume::GetGravityZ` (`SUB_8258BF78`), `AActor::Trace`
(`SUB_826A70C8`), `AActor::FastTrace` (`SUB_826A7C40`) and
`AActor::TraceComponent` (`SUB_826A7620`).

## Effect on the first level

`amr_world --ticks 90` before these natives: 5 script error groups (the missing
DecalComponent, WorldInfo, InterpActor and Actor natives) and 90 live actors.
After: **0 script error groups**, 93 live actors (three are spawned by
`PreBeginPlay` once it gets past the missing natives), and 22 VM log lines.
The same holds at 900 ticks.

## What `World` does not provide

`World` exposes `get_bool/get_byte/get_float/get_object/get_name/get_vec/get_rot`
and the matching setters. Engine natives also need:

- **Component and class references** (`CollisionComponent` is a
  `ComponentProperty`, not an `ObjectProperty`). `World::get_object` returns
  None for it; `natives_engine.cpp` reads the property directly.
- **Non-actor property access.** `World::prop` only searches
  `Engine.Actor`; `World::prop_of(object, name)` searches the object's own
  class, which is how the pawn's `GroundSpeed`/`AccelRate` and the controller's
  `PlayerInput`/`PlayerCamera` are reached. Component natives
  (`DecalComponent.GetDecalMaterial`, `PrimitiveComponent.SetHidden`, ...) still
  use `Class::find_prop`.
- **The `Children` array.** Adding/removing an element is done with
  `ScriptArray`, `prop_inner` and `array_resize` from `props.h`.
- **Level identity and `Outer.WorldInfo`.** `Engine.Level` is a native-only
  class with no linked properties. `adopt_levels` gives each level object a
  buffer and writes the WorldInfo pointer at `Engine.Actor.WorldInfo`'s offset,
  which is the property the cooked script's `Outer.WorldInfo` actually names.
  `Core.Object.Outer` is separate storage from `Object::outer`; `World::spawn`
  and the local player keep both in step.
- **A local player.** `LocalPlayer` (`src/core/player.h`) creates it and
  `World` drives `PlayerTick` after the actor ticks.

## Tests

`tests/unit/test_player.cpp` covers the local player with synthetic packages:
`LocalPlayer::create` sets `Player`, calls `InitInputSystem` then
`SpawnPlayerCamera`, and the input axes are written and cleared;
`World::tick` runs actor ticks before the player tick and the pawn physics
between them; `tick_pawn` accelerates to `GroundSpeed`, decelerates with the
friction and interpolates `DesiredRotation`; `SetRemoteViewPitch` and
`IsDoingASpecialMove` are called through the VM with parameter buffers. The
collision cases use `GeometryCollisionWorld` with synthetic boxes and
triangles: step up a 20-unit step, slide along a wall while the tangential
motion continues, fall under gravity and land with one `Landed`, accept a 30°
walkable slope, reject a 63° slope as falling, and snap the initial placement
onto a floor.
`tests/unit/test_collision.cpp` adds the `TraceComponent` component filter and
the floor/backface filters (a downward-wound ceiling is skipped by
`min_normal_z` 0.7; a surface the move leaves is culled).
`tests/unit/test_actor_collision.cpp` builds a synthetic level with a pawn, a
trigger, a TriggerVolume, a PhysicsVolume and a blocking pawn: it covers the
cylinder primitives and their overlap, the touch pass (Touch/PostTouch/UnTouch
counts, the `Touching` arrays, `bCollideActors` filtering), the volume pass
(ActorEnteredVolume/ActorLeavingVolume, PhysicsVolumeChange and
`Pawn.PhysicsVolume`), the actor trace order and the blocking sweep.


`tests/unit/test_world_data.cpp` loads the nine packages, links and
instantiates them, adopts `Chapter1_L1_P` and `Chapter1_L1_Doctor_Ins` and
skips (prints SKIP) when the package directory is absent. It covers:

- `SetTimer`/`IsTimerActive`/`GetTimerCount`/`GetTimerRate`/`ClearTimer` on a
  non-static level actor, a looping timer over exact `dt` steps (two calls every
  second tick with rate 0.25 and `dt` 0.25, counted through a probe native), the
  removal of a cleared timer and a one-shot timer;
- `Spawn` of a concrete, non-static, deletable Engine actor class (location,
  rotation, `WorldInfo`, `CreationTime`) and `Destroy`;
- `SetLocation`, `SetRotation`, `SetHidden`, `SetPhysics`, `SetCollision`,
  `SetDrawScale` and `SetTickIsDisabled` through a hand-built caller stream in
  the VM's memory bytecode layout, so the real parameter readers run;
- `AllActors` and `DynamicActors` counts against a manual count, with a real
  iterator body, and `LocalPlayerControllers` yielding zero times;
- `WorldInfo.IsConsoleBuild` with an omitted and an explicit console type.
