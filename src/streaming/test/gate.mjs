import { StreamingManager, lodTier, sphereVisible, planInstancing, RENDER_SETTINGS } from '../streaming.mjs';
let fail = 0; const ok = (c, m) => { console.log((c ? 'PASS' : 'FAIL') + ' ' + m); if (!c) fail++; };
// 8 zones ring, simulated clock: each build costs 2ms of fake time
let clock = 0; const now = () => clock;
const sm = new StreamingManager({ budgetMs: 4, preloadRadius: 160, revealRadius: 120 });
for (let i = 0; i < 8; i++)
  sm.register('z' + i, Math.cos(i) * 100, Math.sin(i) * 100, () => { clock += 2; }, 2);
let frames = 0;
while (sm.stats.revealed < 8 && frames < 60) { clock = frames * 16.7; sm.update(0, 0, 0, 0, now); frames++; }
ok(sm.stats.built === 8 && sm.stats.revealed === 8, `all 8 zones built+revealed in ${frames} frames`);
ok(sm.stats.maxFrameMs <= 6, `max frame build spend ${sm.stats.maxFrameMs}ms (budget 4 + one zone)`);
ok(lodTier(30) === 0 && lodTier(100) === 1 && lodTier(300) === 2 && lodTier(600) === 3, 'LOD tiers 60/140/500');
ok(lodTier(65, 0) === 0 && lodTier(120, 2) === 2, 'LOD hysteresis no flicker');
const planes = [[1,0,0,10],[-1,0,0,10],[0,1,0,10],[0,-1,0,10],[0,0,1,10],[0,0,-1,10]];
ok(sphereVisible(planes, 0, 0, 0, 1) && !sphereVisible(planes, 50, 0, 0, 1), 'frustum sphere cull');
const props = Array.from({length: 120}, (_, i) => ({ key: ['cone','rail','crate','lamp'][i % 4] }));
const plan = planInstancing(props);
ok(plan.drawCallsBefore === 120 && plan.drawCallsAfter === 4, `instancing draw calls 120 -> ${plan.drawCallsAfter}`);
ok(RENDER_SETTINGS.pixelRatioCap === 1.5, 'pixel ratio cap 1.5');
console.log(fail ? 'GATE FAIL' : 'GATE PASS'); process.exit(fail);
