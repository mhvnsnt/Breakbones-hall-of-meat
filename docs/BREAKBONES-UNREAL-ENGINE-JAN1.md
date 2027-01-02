# Breakbones Unreal / engine route, Jan 1 2027

Signed: Muse Fringe

Owner order Jan 1 2027 19:43 CST: loves Happy Wheels, crash test dummy
games, FlatOut physics. Wants the engine down for Breakbones and his other
games, Unreal actually into this, owner has Unreal access and Epic
connection, Unreal 5.3 or most recent, Blender, highest level, research so
we are not guessing or shooting in the dark.

Plain answer up front: **two builds, one game.**
1. **Spawn build stays public and makes money now.** Savi keeps upgrading
   it wave by wave. It is the playable, watchable, shareable version today.
2. **Unreal native build is the flagship.** Same design, same score, same
   hospital bill, same modes. Built in this repo as a real Unreal project,
   proof film gate per milestone, playable proof first.
Shared design, score and physics data feeds both, so neither build is
throwaway work. Unreal does not replace Spawn until the Unreal build plays
better on video and the owner says so.

## What version is current, Jan 2027

- **Unreal Engine 5.9, released December 10, 2026**, is the most recent
  version. Not 5.3. Epic feed and release coverage agree: 5.7 Nov 2025,
  5.8 June 2026, 5.9 Dec 10 2026.
- Unreal Engine 6 early access is targeted end of 2027, full release 12 to
  18 months after that. UE6 drops Blueprints and the Actor framework for
  Verse. A game shipping in 2027 or 2028 builds on 5.9 and does not wait.
- 5.9 headline additions: faster Nanite culling, Unreal Animation
  Framework, experimental WebAssembly/WebGPU browser builds, Gaussian
  splats, AI agent tooling (Unreal Canvas, Unreal Assistant, expanded
  Unreal MCP), revised license (below). Most 5.9 headline features are
  Experimental. Production-ready by 5.8/5.9: MegaLights, Iris replication,
  Chaos Cloth, Mutable, Substrate materials, PCG framework.
- Sources: unrealengine.com feed and 5.7/5.9 release posts, Epic licensing
  and FAQ pages, UE 5.9 feature radar and release overview summaries
  checked Jan 1 2027. Full URLs in Sources at the end.

## Owner Epic/Unreal holdings, checked first

From memory and repo records, exact state, no guessing:

- Owner has an Epic account and Unreal access (owner statement Jan 1
  19:43 CST, and Dec 2026 work below).
- Dec 25 2026: owner chose to put Unreal Engine 5.9 into The Bastard repo
  in 100MB pieces after being told the zip is about **41.41GB, about 414
  pieces**, would grow the repo by that size, and carried Epic
  redistribution and GitHub flag risk. **Download, splitting, pushing and
  verification were pending, not done.** No verified engine copy is held
  in any repo from that plan.
- Dec 26 2026: GitHub fine-grained token route for the Colab Unreal
  pieces failed twice at the confirm-access code step. **No token was
  created.** Plan switched to Modal. No token, password or secret is in
  this repo and none goes in.
- This VM, measured Jan 1 2027: 4 cores, 7.8GiB RAM, 150G disk with 43G
  free (72% used), no GPU. **This machine cannot run Unreal Editor.**
  Epic Linux requirements for 5.9: Ubuntu 22.04 or Rocky Linux 8, quad-core
  2.5GHz+, **32GB RAM, GeForce RTX 2080 class GPU with 8GB+ VRAM**, Vulkan
  driver NVIDIA 570+ or AMD RADV 24.2.8+. The Linux 5.9.0 zip is about
  42GB compressed, about 81.4GiB unpacked, 331,433 files. A source build
  needs roughly 350 to 400GB and hours of compile. **Nobody downloads the
  engine onto this VM.** Engine work needs a GPU machine: Oracle cloud
  check, Kaggle, Modal, or a rented GPU box, owner money word required
  before any paid route.
- Storage law applies: the 42GB engine zip never sits on this disk and
  never goes into a public repo in pieces. The Dec 25 pieces plan is
  superseded by the Dec 10 2026 license change below for source sharing,
  and by plain size: GitHub is not the engine's home. The engine installs
  on the GPU build machine. This repo holds the **project**, not the
  engine.

## Licensing and royalty, Epic terms exact

Checked against Epic licensing page and FAQ Jan 1 2027:

- Game developers: **free to start. 5% royalty only on lifetime gross
  revenue above the first $1,000,000 USD** directly attributable to the
  product, regardless of who collects it. No royalty on the first $1M.
  Per product, lifetime, not per year. Each game gets its own $1M.
- **Epic Games Store revenue is royalty-free** where Epic processes the
  payment. Launch Everywhere with Epic: ship on Epic Games Store before or
  at the same time as other stores and the royalty above $1M can drop
  from 5% to **3.5%** (effective Jan 1 2025 terms, confirm before relying
  on it in a business plan).
- Before distributing: submit the Release Notification Form in the
  Developer Portal. Royalty reports quarterly, payment due 45 days after
  quarter close, per product.
- Seat license ($1,850 per user per year) is for non-game commercial use
  over $1M annual revenue. It does **not** apply to Breakbones as a game
  licensed to players. No seats to buy.
- Credits line required: "[Product Name] uses Unreal Engine. Unreal is a
  trademark or registered trademark of Epic Games, Inc. in the United
  States of America and elsewhere. Unreal Engine, Copyright 1998 to
  present year, Epic Games, Inc. All rights reserved." (exact year range
  per Epic FAQ wording at ship time.)
- **Dec 10 2026 license change, new with 5.9:** if you are on UE 5.9 or
  later, or re-accepted the EULA on or after Dec 10 2026, you may share
  the engine source code, including your modifications, with anyone, as
  long as you include a copy of the Unreal Engine EULA and make clear
  recipients may only use it under the EULA. The new Unreal Engine repo
  contains versions starting with 5.9. Pre-5.9 licensed repos still
  require Epic account linkage. Royalty terms did not change.
- Copyleft limit stays: Unreal code cannot be combined with GPL, LGPL or
  CC-BY-SA code in a way that would force Unreal under other terms. This
  matters for our bases: **GPL bases already in this repo (ReSkate GPL-3,
  skate-3-rust-engine GPL-3, MirrorsEdge-PSVita GPL-3, Rigs of Rods GPL-3)
  are study and wiring reference for the Spawn/repo build. Their code does
  not get pasted into the Unreal project.** Systems get rebuilt clean in
  Chaos/C++ from the design data, which is what we were doing anyway.
  MIT, BSD and CC0 bases are fine to adapt with notices kept.

## GitHub source access, requirements exact

- Every Unreal download includes full C++ source access. Source route:
  GitHub account, sign in at unrealengine.com with the Epic account,
  Account, Linked accounts, GitHub tile, Continue, accept the EULA, sign
  in to GitHub, then **accept the email invitation to join the @EpicGames
  organization within seven days**. Until the invite is accepted the repo
  404s even though the link shows connected. Personal GitHub account
  required, Enterprise managed users cannot join outside orgs.
- 5.9 source is also in the new UnrealEngine repo under the Dec 10 2026
  EULA sharing terms. Downloading or using the source means accepting the
  EULA.
- For Breakbones we do **not** need a source build first. Precompiled
  editor install on the GPU machine, C++ project on top. Source build only
  if we need engine internals changed, named as its own gate with size
  and time stated before it starts.

## What Unreal gives Breakbones, system by system

- **Chaos physics** (default since UE 5.0, replaced PhysX): rigid bodies,
  collision, ragdolls. This is the crash test dummy core: per-bone bodies,
  joints with limits, balance/stagger/brace behaviors rebuilt on top,
  Euphoria-style reactions from our design data.
- **Chaos Destruction**: Geometry Collections pre-fractured into
  hierarchical pieces that break under strain, cached for cinematic
  destruction. Breakable arenas, props, barriers, hospital-bill scenery.
- **Chaos Vehicles**: wheeled vehicle simulation, suspension, tire and
  drivetrain models; 5.8 adds a Modular Vehicle system from components.
  Cars you can get in, crash, fly out of. Soft-body crumple is not
  Chaos's strength; crumple and occupant ejection get built from our
  node/beam design data (Rigs of Rods study) as a custom layer, honest
  label, not claimed as BeamNG code.
- **Chaos Cloth**: production-ready in 5.8. Jerseys, capes, loose gear.
  Chaos Flesh is still Experimental in 5.9, pilot only, never load
  bearing for a milestone.
- **MetaHuman**: realistic human characters, Creator plugin now on Linux
  and macOS too (5.7+), 5.9 MetaHuman updates. Use for the rider base if
  the look fits the Bannon universe; our own characters and likeness stay
  ours, MetaHuman is a base, never a replacement identity.
- **Nanite**: virtualized micropolygon geometry, dense detail without
  hand LODs, faster culling in 5.9. Arenas and city detail at Skate/GTA
  level. Static detail default.
- **Lumen**: fully dynamic global illumination, reacts to scene and light
  changes live. Lumen Lite is Beta. Hardware ray tracing needs RTX
  2000+/RX 6000+ class GPU.
- **World Partition**: standard large-world streaming, level cells stream
  around the player, One File Per Actor for team work. This is the real
  fix for pop-in at GTA scale in the native build: only the area around
  the player is full detail, streamed ahead, unloaded behind.
- **Niagara**: node-based VFX, particles to fluid sims, integrated with
  Chaos for dust, smoke, debris. Crash effects, bone-break feedback.
- **PCG framework**: production-ready in 5.7, procedural population of
  environments. City blocks, crowds of props, arena dressing.
- **Animation**: Control Rig, IK, retargeting, Unreal Animation Framework
  (Experimental in 5.9). Our decoded Skate 3 ABIN clips (3,324 clips,
  36-bone) retarget onto the Unreal skeleton; clip data transfers,
  playback code rebuilds.
- **Iris replication** (production-ready 5.8): networking for online
  scoreboards and competitive modes later. Offline first, online-ready
  schema from day one, same as the competitive design.
- **MetaSounds**: procedural audio, per-vehicle and per-impact sounds.

## Spawn/web limits, honest

- Epic removed HTML5 export in UE 4.24 (2019). UE5 had no browser export
  from Epic; the browser route was Pixel Streaming, game runs on a server
  GPU and streams video, cost grows per concurrent player.
- **5.9 brings an experimental web target back**: WebAssembly plus WebGPU,
  mobile renderer, no Nanite, no Virtual Shadow Maps, no hardware ray
  tracing. Reports conflict on project type: one summary says
  Blueprint-only projects, another says C++ project with a source build of
  the engine. Known issues include crashes above 2GB memory. **Treat web
  export as experimental pilot, not the plan.** The plan is Spawn for web
  money now, Unreal native for flagship, web target tested when the
  native build plays.
- Spawn/Savi build relation: Savi's build is a web game on Spawn's stack.
  Its code does not convert into Unreal code. What transfers is design,
  data, tuning, score model, bone pricing, mode list, arena layouts,
  advertising placements, and every proof of what players like. What
  rebuilds is engine code: physics setup, character controller, vehicles,
  rendering, UI. That rebuild is the point: Chaos, Nanite, Lumen and
  World Partition are why the flagship exists.

## Blender pipeline

- Blender is the art tool, Unreal is where it runs. FBX is the workhorse
  for skeletal meshes, characters and animation. glTF/GLB is strong for
  static props with simple PBR materials. USD for whole scenes with the
  USD Importer plugin.
- Rules that keep imports clean: model at real size, metric, unit scale
  1.0 (Unreal units are centimeters, a 2 meter door arrives as 200 units),
  apply all transforms, origin where Unreal should place the pivot,
  collision shapes named UCX_ plus mesh name (FBX only, glTF importer
  does not read UCX collision), build Nanite on detailed static meshes,
  materials rebuilt as Unreal master material plus instances, Blender
  shader graphs do not transfer 1:1.
- Our existing rigs and clean sheets feed this: character meshes and
  animations export FBX, arenas and props FBX or GLB, textures as files,
  never baked into a guess.

## Jolt, Chaos, and medical/ragdoll plugins

- Chaos is the engine physics. Jolt is what Godot uses and a strong
  open-source rigid body engine; it does not replace Chaos inside Unreal
  without a plugin integration project of its own. Decision: **Chaos
  native first.** Jolt stays a reference for solver behavior and a
  fallback if a specific Chaos gap is proven on video, named then.
- Medical/anatomy layer is ours to build from the physics/medical design
  data: bone fracture thresholds, joint dislocation, organ injury,
  hospital bill line items. No plugin does Breakbones scoring for us.
  Marketplace/Fab ragdoll and injury plugins get researched per milestone
  with license and price named before any purchase, owner money word
  required. Free and open bases first, per standing law.
- Euphoria-style behavior (balance, stagger, brace, windmill, grab,
  writhe) is a behavior layer on Chaos ragdolls, rebuilt from our wired
  design data, not copied from GTA code. GTA VI has no public decomp and
  no GTA6 code is held. Named plain, every time.

## Route and milestones, playable proof first

Hardware gate before milestone 1: a GPU build machine with 32GB RAM,
RTX 2080 class or better, 250GB+ NVMe, Ubuntu 22.04 or Windows. Routes in
order: Oracle cloud GPU limit check already in motion for renders,
Kaggle free, Modal, rented GPU. Paid route needs owner money word on the
exact thing. This VM authors project files, data and docs; the GPU
machine compiles, cooks and films.

1. **M1, dummy drop proof.** UE 5.9 project in this repo (project files,
   Config, Source, Content references; engine itself never in repo).
   One arena, one ragdoll rider, launch, Chaos ragdoll, per-bone hospital
   bill on screen, Marsnetwork and Bannon universe in frame. Proof film
   30 to 60 seconds, no burned-in labels. Gate: bill prices every bone,
   ragdoll settles clean, no clipping through floor.
2. **M2, skate plus bail.** Push, ollie, kickflip, shove-it, bail into
   ragdoll, wipeout taxonomy from our Skate design data, scoreboard entry
   written offline. Gate: tricks land or bail honest, score posts.
3. **M3, vehicle crash.** Chaos Vehicle, get in, drive, crash, windshield
   ejection, crumple layer v1, bone bill. Gate: ejection route scores,
   car deforms, dummy settles.
4. **M4, free roam slice.** World Partition city slice, on-foot walk/run,
   parkour vault/wall-run/roll, jump off anything, get in vehicles,
   streaming smooth on film with no one-at-a-time pop-in. Gate: traversal
   loop start to finish on video.
5. **M5, modes and umbrella scoreboard.** Missions, per-arena/per-mode/
   per-mission boards plus overall umbrella board showing arena, mode,
   vehicle, style. Achievements and ranking tiers. Offline complete,
   online schema ready. Gate: number one chase works end to end.
6. **M6, story/RPG slice and moon mission.** Story mission GTA-style,
   stats (bone strength, pain tolerance, style, vehicle skill), gravity
   presets Earth 9.81, Moon 1.62, Mars 3.71, zero-g, moon arena. Gate:
   same drop Earth vs Moon, velocity and time correct on film.
7. **Ship gate.** Release Notification Form to Epic before distribution,
   credits line in, Epic Games Store launch considered for the 3.5%
   royalty and royalty-free store revenue, Steam and Spawn cross-promo.
   Royalty only above $1M lifetime gross. Nothing owed before that.

Each milestone: proof film shown to owner, Spawn build keeps upgrading in
parallel, shared data updated once and fed to both builds, repo landed
main verified, zero deletions.

## What transfers, what rebuilds

Transfers from Spawn/repo work: game design bible, score and hospital
bill model, bone pricing, wipeout taxonomy, Euphoria behavior design,
soft-body crash design data, competitive scoreboard schema, achievements,
ranking tiers, physics/medical data (gravity, velocity, fracture
thresholds, bill line items), decoded Skate 3 animation clips for
retarget, arena layouts, advertising placements, promo voice and titles.

Rebuilds in Unreal: all engine code, Chaos physics setup, character and
vehicle controllers, rendering and lighting, World Partition world, UI
and HUD, audio implementation, networking. GPL base code never pasted
in; systems rebuilt clean from design data.

## Gaps, named plain

- No GPU build machine confirmed yet. That is the first gate, before any
  engine download. Engine zip about 42GB, unpacked about 81.4GiB, source
  build 350 to 400GB. None of it lands on this VM or in this repo.
- Owner Epic account linkage state for GitHub source access is not
  verified in this lane. Verify on the GPU machine setup, agent clicks
  through sign-in itself, owner only for passkey or code gates if they
  appear.
- 5.9 web export is Experimental with conflicting project-type reports.
  Pilot later, never promised as the Spawn replacement.
- Chaos Flesh Experimental. Soft-body crumple is a custom layer, not
  BeamNG code, not Chaos stock. Honest label on every proof.
- MetaHuman fit for the rider look is unproven until M1 film. Our
  characters stay ours either way.
- No plugin purchases researched yet. Fab/Marketplace ragdoll, medical or
  vehicle plugins get named with price and license before any buy.

## Sources, checked Jan 1 2027

- Unreal Engine feed, 5.9 Dec 10 2026: https://www.unrealengine.com/feed?tags=unreal-engine
- Unreal Engine 5.7 available: https://www.unrealengine.com/news/unreal-engine-5-7-is-now-available
- Licensing options: https://www.unrealengine.com:443/license-5.8
- FAQ, royalty and credits: https://www.unrealengine.com:443/faq
- Source code access on GitHub: https://www.unrealengine.com/ue-on-github
- EpicGames GitHub org, 5.9 repo note: https://github.com/epicgames
- Download and system requirements: https://www.unrealengine.com/download
- Chaos, Nanite, Lumen, Niagara features: https://www.unrealengine.com/nextgen
- UE 5.9 feature radar: https://mythiclemon.com/radar/engine-radar-2026-3/
- UE 5.9 Linux requirements summary: https://ludusengine.com/blog/unreal-engine-linux
- HTML5 export history: https://www.summerengine.com/make-great-games/unreal-engine-html5-export
- 5.9 web export report: https://menews.org/news/unreal-engine-5-9-releases-with-browser-export-and-ai-features/
- Blender to Unreal 5.9 pipeline: https://blendedboris.com/our-blog/tpost/blender-to-unreal-engine

Signed Muse Fringe.
