# Breakbones upgrade board — Jan 1 2027 wave 2 — Muse Fringe
Owner: renders slow, things render in one at a time; upgrade everything.

## Diagnosis (exact, from repo code at main 0f29a143)
Stack: three.js 0.186 + React/Vite (package.json). Spawn tree 394 files /
110,889,944 B, of which 376 JS data chunks = 110,175,746 B, 0 image/audio/model
files — animation data ships as JS, parsed synchronously.
Pop-in causes, file-cited:
1. GameCanvas.tsx:192 pixelRatio min(dpr,2); :193-194 PCFSoft shadows;
   camera far 500 (:181). StuntWorld shadow map 2048 over 200m box
   (stuntWorld.ts:290-297) — huge fill cost on phone GPU.
2. StuntWorld constructor builds ALL 7 zones synchronously
   (stuntWorld.ts:277-283: terrain, spillway, skyscraper, El Toro, quarry,
   plaza, dressing) + BuilderWorld layout, in one blocking pass. No streaming,
   no per-frame budget, no preload ring.
3. Zero InstancedMesh / THREE.LOD / mergeGeometries in stuntWorld+builderWorld
   (grep 0/0); 44 `new THREE.Mesh` sites, 35 geometry sites, 24 material
   sites, loops multiply them (rails, clouds x16, windows) — every prop its
   own draw call, repeated props never instanced.
4. 22 runtime CanvasTextures generated at boot (11x512 + 4x256 stuntWorld,
   6x256 + 1x128 builderWorld), each a separate GPU upload + shader variant;
   no atlas, no KTX2/Basis compression, no mip control stated.
5. Character model attaches via 250ms poll (GameCanvas attachTimer) — visible
   pop-in when it lands; dummy swaps out at that moment.
6. No shader warmup (renderer.compile) — first-use compile stalls read as
   one-thing-at-a-time rendering. No loading-screen mask over build.

## Bases for smoothness (actual files)
Already in repo: bases/gta-euphoria/gta4-reversed/source/Game/Streaming.cpp
(34,728 B request-queue model) + World/Pools/fiStream; bases/parkour/
MirrorsEdge-PSVita/docs/STREAMING.md + SCENE_LOD.md + perf-stream-and-draw-
budget.md; Skate 3 ArenaBuilder StreamFilePacker.cs.
New wave 2 in bases/streaming/: meshoptimizer (zeux, MIT, f098fa61) mesh
simplify/quantize/compress; glTF-Transform core+functions src (MIT, 18cd42c5)
dedup/prune/quantize/textureCompress; three.js LOD.js + InstancedMesh.js +
BufferGeometry.js (MIT, 631b2cba). Registry-only: KTX-Software
(KhronosGroup, 1b10f57f, mixed licence) + basis_universal (Apache-2.0,
b63954fc) — 334MB/667MB repos, tools route named, not vendored whole.

## Wired-proven repo-side
src/streaming/streaming.mjs + gate PASS: StreamingManager (preload ring
160m, reveal 120m, 4ms/frame build budget, velocity lookahead, pop-in
counter), lodTier 60/140/500 + hysteresis, frustum sphere cull,
planInstancing (gate: 120 props -> 4 draw calls), RENDER_SETTINGS
(pixelRatio cap 1.5 = 44% fewer pixels vs 2, shadow 1024/60m, shader
warmup behind loading screen, KTX2/atlas rule). Gate: 8 zones built+
revealed in 4 frames, max frame spend 4ms.
NOT yet wired into GameCanvas/StuntWorld live loop (Spawn stack builds via
Savi) — exact integration in Savi pack 2 direction; do not claim live.

## Ranked upgrade board (every system)
1. Rendering/loading (wave 2, this): streaming manager into StuntWorld zone
   builds, instancing repeated props, LOD/impostor far city, shadow/pixel
   settings, shader warmup, loading mask. Base: above. Proof: film no pop-in.
2. Physics/injury (wave 1 done repo, Savi wiring): Euphoria behaviors,
   soft-body crash, wipeout taxonomy. Next: flexbody visuals, suspension.
3. Animation: 36-bone ABIN proven repo; native playback in Spawn, clip
   streaming (110MB JS chunks -> binary/KTX-style packed, load per ride).
4. Camera: Skate high-cam constants wired; free-roam cam + crash cam.
5. Controls: flick-it kept; parkour wall-run/vault/roll (Mirror's Edge base).
6. Modes/free roam: GTA-style walk/vehicles/jump-off-anything (wave 3).
7. Story/RPG/stats: design bible landed; missions + progression (wave 3-4).
8. Audio: per-vehicle sounds fixed v82; verify by ear, spatial/streaming.
9. UI/HUD: Marsnetwork throughout v96; loading screen + settings (quality).
10. Plays/money: public v85 3 plays, no Creator Fund gate shown; promo loop
    Marsnetwork Shorts/TikTok, publish v96+ on owner call.
11. Networking: none; leaderboards/ghosts later, named gap.
