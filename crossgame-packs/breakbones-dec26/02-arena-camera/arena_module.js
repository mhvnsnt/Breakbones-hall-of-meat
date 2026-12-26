// M-Endorphin arena module: actual WWE 2K26 pieces only, no procedural ring.
// Piece list + measured parameters: out/parameters.json, out/inventory.json
export const ARENA_PIECES=[
 'floor.glb','floor_mattress.glb','ring_mat.glb','led_corner_post.glb',
 'led_apron.glb x4 rotated','rope.glb x12 (3 heights x 4 sides)',
 'barricade_modern_led_lod2.glb','titantron.glb',
 'wwe2k22_announcer_desk.glb','0003_ringbell.glb','arena_chair.glb'];
export const RING={matSizeM:5.9593,matTopZM:1.0668,matHalfM:2.9797,
 ropeLineM:2.516,ropeHeightsM:[1.52,1.92,2.32],postSpanM:6.101,apronOuterM:3.1,
 barricadeHalfM:[6.213,8.679]};
export const FETCH_QUEUE=[
 'Bannon-game assets/models/2k26/arena/arena2k26_lod.glb (5.2MB, full arena)',
 'UFC octagon game extract (held mma_octagon.glb is unverified prop)',
 'full 2K arena set + crowd seating/placement data (160 audience models held, no placement)',
 'entrance stage/ramp placement data'];
export const ARENA_SYSTEMS={camera:'camera_system.js hard/ringside/closeup/replay director',
 ropes:'rope_physics.js held Rapier law glue',mat:'mat_physics.js derived dent glue',
 turnbuckles:'turnbuckle.glb+turnbuckle_cover.glb x12 rotate-origin+height',
 proof:'proof/arena-systems-camera-ropes-mat.mp4'};
