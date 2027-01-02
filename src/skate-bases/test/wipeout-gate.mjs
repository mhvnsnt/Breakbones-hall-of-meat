import { SKATE1, WIPEOUT_TYPES, NUM_WIPEOUT_TYPES, classifyWipeout } from '../wipeout.mjs';
let fail=0; const ck=(n,c)=>{console.log(n,c?'PASS':'FAIL'); if(!c)fail++;};
ck('kUpdateTime 1/60', Math.abs(SKATE1.updateTime-1/60)<1e-6);
ck('impulse frames 21', SKATE1.maxWipeoutImpulseFrames===21);
ck('23 wipeout types, 9 named read', NUM_WIPEOUT_TYPES===23 && Object.keys(WIPEOUT_TYPES).length===9);
ck('vehicle collision type7', classifyWipeout({vehicleHit:true}).type===7);
ck('bad angle type5', classifyWipeout({landingAngleDeg:70}).type===5);
ck('clean landing null', classifyWipeout({landingAngleDeg:10,impactSpeed:5,balance:1})===null);
process.exit(fail?1:0);
