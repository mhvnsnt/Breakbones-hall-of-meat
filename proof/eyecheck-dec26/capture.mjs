// Breakbones eye-check capture via CDP headless Chromium (Muse Fringe).
// Serves nothing itself: expects dist served at BASE. Screencast frames -> frames/
import { spawn } from 'node:child_process';
import { mkdirSync, writeFileSync } from 'node:fs';
const OUT = new URL('.', import.meta.url).pathname;
const BASE = process.env.BASE || 'http://127.0.0.1:4173/';
mkdirSync(OUT + 'frames', { recursive: true });
mkdirSync(OUT + 'stills', { recursive: true });
const chrome = spawn(OUT + 'browsers/chrome-headless-shell/linux-159.0.8154.112/chrome-headless-shell-linux64/chrome-headless-shell', [
  '--no-sandbox', '--disable-dev-shm-usage',
  '--use-angle=swiftshader', '--enable-unsafe-swiftshader',
  '--remote-debugging-port=9333', '--window-size=854,480',
  '--autoplay-policy=no-user-gesture-required', 'about:blank',
], { stdio: ['ignore', 'pipe', 'pipe'] });
let cerr = ''; chrome.stderr.on('data', d => cerr += d);
const sleep = ms => new Promise(r => setTimeout(r, ms));
let wsUrl;
for (let i = 0; i < 50; i++) {
  try { const j = await (await fetch('http://127.0.0.1:9333/json/list')).json();
    wsUrl = j.find(t => t.type === 'page')?.webSocketDebuggerUrl; if (wsUrl) break; } catch {}
  await sleep(300);
}
if (!wsUrl) { console.error('no CDP', cerr.slice(-2000)); process.exit(1); }
const ws = new WebSocket(wsUrl); await new Promise(r => ws.onopen = r);
let id = 0; const pending = new Map(); const events = [];
const frames = []; let frameN = 0; const t0 = Date.now();
ws.onmessage = m => { const j = JSON.parse(m.data);
  if (j.id && pending.has(j.id)) { pending.get(j.id)(j); pending.delete(j.id); }
  else if (j.method === 'Page.screencastFrame') {
    const f = `${OUT}frames/f${String(frameN++).padStart(5, '0')}.jpg`;
    writeFileSync(f, Buffer.from(j.params.data, 'base64'));
    frames.push({ f, t: (Date.now() - t0) / 1000 });
    send('Page.screencastFrameAck', { sessionId: j.params.sessionId });
  } else if (j.method) events.push(j);
};
const send = (method, params = {}) => new Promise(res => { const i = ++id; pending.set(i, res); ws.send(JSON.stringify({ id: i, method, params })); });
const ev = async expr => { const r = await send('Runtime.evaluate', { expression: expr, returnByValue: true, awaitPromise: true });
  if (r.result?.exceptionDetails) return 'ERR:' + JSON.stringify(r.result.exceptionDetails).slice(0, 300);
  return r.result?.result?.value; };
import { copyFileSync } from 'node:fs';
const shot = async name => { await sleep(600); const last = frames.at(-1);
  if (last) { copyFileSync(last.f, `${OUT}stills/${name}.jpg`); console.log('still', name, 'frame', frameN); }
  else console.log('still FAILED no frame', name); };
const key = async (code, type = 'keyDown') => send('Input.dispatchKeyEvent',
  { type, code, key: code.replace('Key', '').toLowerCase(), windowsVirtualKeyCode: code.charCodeAt(3) || 0 });
const tap = async code => { await key(code); await sleep(90); await key(code, 'keyUp'); };
const hold = async (code, ms) => { await key(code); await sleep(ms); await key(code, 'keyUp'); };
const state = async label => { const s = await ev(`(()=>{const r=window.__bb?.ragdoll; if(!r) return 'no-ragdoll';
  return JSON.stringify({vehicle:r.vehicle,bailed:r.isBailed,pos:[r.characterPos.x,r.characterPos.y,r.characterPos.z].map(n=>+n.toFixed(2)),
  vel:[r.characterVel.x,r.characterVel.y,r.characterVel.z].map(n=>+n.toFixed(2)),grounded:r.isGrounded,
  pedal:r.unicycle?.pedal?.toFixed?.(2),uniSpeed:r.unicycle?.speed?.toFixed?.(2),balance:r.unicycle?.balance?.toFixed?.(3),
  pogoComp:r.pogo?.compression?.toFixed?.(3),bounces:r.pogo?.bounces,bill:r.totalHospitalBill,score:r.bailScore})})()`);
  console.log(label, s); return s; };

await send('Page.enable'); await send('Runtime.enable');
await send('Emulation.setDeviceMetricsOverride', { width: 854, height: 480, deviceScaleFactor: 0.5, mobile: false });
await send('Page.navigate', { url: BASE });
await sleep(6000);
console.log('title', await ev('document.title'));
console.log('webgl', await ev(`(()=>{const c=document.createElement('canvas');const g=c.getContext('webgl2')||c.getContext('webgl');
  return g?g.getParameter(g.VERSION)+' | '+g.getParameter(g.RENDERER):'NONE'})()`));
console.log('canvas', await ev(`document.querySelectorAll('canvas').length + ' ' + [...document.querySelectorAll('canvas')].map(c=>c.width+'x'+c.height).join(',')`));
await send('Page.startScreencast', { format: 'jpeg', quality: 85, maxWidth: 854, maxHeight: 480, everyNthFrame: 1 });
await sleep(2500);
await shot('01-menu-hall-of-meat');
// pick Downtown Street Plaza, then DROP IN
console.log('spot', await ev(`(()=>{const b=[...document.querySelectorAll('button')].find(b=>b.textContent.includes('Downtown Street Plaza')); if(b){b.scrollIntoView();b.click();return 'clicked'} return 'not found: '+[...document.querySelectorAll('button')].map(b=>b.textContent.trim().slice(0,30)).join('|')})()`));
await sleep(1500);
console.log('spot-active', await ev(`[...document.querySelectorAll('button')].find(b=>b.textContent.includes('Downtown Street Plaza'))?.className.includes('border-amber')`));
console.log('dropin', await ev(`(()=>{const b=[...document.querySelectorAll('button')].find(b=>b.textContent.includes('DROP IN')); if(b){b.click();return 'clicked'} return 'not found'})()`));
for (let i = 0; i < 20; i++) { await sleep(3000);
  const z = await ev('window.__bb?.ragdoll?.characterPos?.z');
  console.log('spawn-wait', i, 'z', z); if (z > 20) break; }
await state('spawn');
// Capture-only SwiftShader relief (not a game change): 2048 shadow map +
// transmission glass at ~0.1fps on shared CPU starves React/physics.
// Real device keeps full shadows. Scene reached via __bb driver parent.
for (let i=0;i<15;i++){ const p=await ev('!!window.__bb?.driver?.group?.parent'); console.log('scene-wait',i,p); if(p) break; await sleep(3000); }
console.log('relief', await ev(`(()=>{const sc=window.__bb?.driver?.group?.parent; if(!sc) return 'no-scene';
  let meshes=0,tris=0,lights=0; sc.traverse(o=>{ if(o.isLight){lights++; o.castShadow=false;}
    if(o.isMesh){meshes++; o.castShadow=false; o.receiveShadow=false;
      const g=o.geometry; tris+=((g.index?g.index.count:g.attributes.position.count)/3)|0;
      const ms=Array.isArray(o.material)?o.material:[o.material];
      ms.forEach(m=>{ if(m&&'transmission' in m){m.transmission=0;m.needsUpdate=true;} });}});
  window.__fps=0; const tick=()=>{window.__fps++; requestAnimationFrame(tick)}; requestAnimationFrame(tick);
  return JSON.stringify({meshes,tris,lights})})()`));
console.log('character-probe', await ev(`(()=>{const d=window.__bb?.driver; if(!d) return 'no-driver';
  let skinned=0,meshes=0,culled=0,invis=0; const wp=[];
  d.group.traverse(o=>{ if(o.isSkinnedMesh)skinned++; if(o.isMesh){meshes++; if(o.frustumCulled)culled++; if(!o.visible)invis++;
    const v=o.getWorldPosition(o.position.clone()); if(wp.length<4)wp.push([o.name||o.type,Math.round(v.x*10)/10,Math.round(v.y*10)/10,Math.round(v.z*10)/10]);}});
  return JSON.stringify({ready:d.ready,failed:d.failed,groupScale:d.group.scale.x,groupPos:d.group.position.toArray(),
    skinned,meshes,culled,invis,meshWorldPos:wp,bones:d.debugBones()})})()`));
await sleep(8000);
console.log('fps-8s-window', await ev('window.__fps'));
await shot('02-hud-spawn');
// skate push
await hold('KeyW', 7000); await state('skate-push'); await shot('03-skate-push');
// ollie: Space
await key('Space'); await sleep(420); await shot('04-skate-ollie-air'); await state('ollie');
await key('Space', 'keyUp'); await sleep(900);
// push again then bail + spread eagle flail
await hold('KeyW', 5000);
await tap('KeyB'); await sleep(250); await tap('Digit2'); await sleep(650);
await shot('05-bail-flail'); await state('bail');
await sleep(6000); await shot('06-bail-settled-meat'); await state('settled');
// respawn, pogo
await tap('KeyR'); await sleep(700); await tap('KeyP'); await sleep(500);
await hold('KeyW', 7000); await shot('07-pogo'); await state('pogo');
// unicycle
await tap('KeyR'); await sleep(700); await tap('KeyU'); await sleep(400);
await hold('KeyW', 8000); await shot('08-unicycle-pedal'); await state('unicycle');
await sleep(700); await shot('09-unicycle-pedal-2'); await state('unicycle2');
// props: teleport near chair/cage/pins (street_plaza layout), face them
for (const [name, x, z, h] of [['10-prop-chair', 5.5, 15.5, Math.PI], ['11-prop-cage', -6.5, 12.5, Math.PI], ['12-prop-pins', 11, 23.5, Math.PI]]) {
  await ev(`(()=>{const r=window.__bb.ragdoll; const p=r.characterPos.clone(); p.set(${x},0.2,${z}); r.resetTo(p,${h}); return 'tp'})()`);
  await sleep(1100); await shot(name); await state(name);
}
await send('Page.stopScreencast');
const errs = events.filter(e => e.method === 'Runtime.consoleAPICalled' && e.params.type === 'error')
  .map(e => e.params.args?.map(a => a.value || a.description || '').join(' ').slice(0, 200));
console.log('console-errors', JSON.stringify(errs.slice(0, 8)));
console.log('frames', frameN, 'span-s', frames.length ? (frames.at(-1).t - frames[0].t).toFixed(2) : 0);
writeFileSync(OUT + 'frames.json', JSON.stringify(frames, null, 1));
ws.close(); chrome.kill();
