# Savi direction wave 2 — loading/render smoothness — Muse Fringe
Owner saw one-at-a-time pop-in. Wire src/streaming/streaming.mjs into the game:
1. StuntWorld: register each zone build (terrain/spillway/skyscraper/El Toro/quarry/plaza/dressing) with StreamingManager instead of synchronous constructor builds; preload ring 160m, reveal 120m, 4ms/frame budget, velocity lookahead. Loading screen masks first ring + renderer.compile shader warmup, then reveal whole.
2. Renderer: pixelRatio cap 1.5 (was 2), shadow map 1024 + shadow camera 60m half-extent following player (was 2048/100m), keep ACES.
3. Instancing: repeated props (rails, cones, crates, lamps, windows, clouds) via InstancedMesh per key; LOD tiers 60/140/500 with impostors far city; frustum cull by sphere.
4. Character: preload model during loading screen, no 250ms poll pop-in; dummy swap behind mask.
5. Textures: atlas canvas textures where repeated; imported textures KTX2/Basis. Animation data: load per ride, not all chunks up front.
Zero deletions, keep v96 identity/controls/modes/Marsnetwork, public untouched until owner publish call. Proof film: cold boot loading -> title -> launch -> crash, no pop-in, no burned labels. Report version + exact changes + film.
