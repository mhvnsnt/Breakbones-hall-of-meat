// Gate: drop tests Earth vs Moon, KE, ejection, bill. Muse Fringe Jan 1.
import { fallFromHeight, jumpArc, launchRange, kineticEnergy, impactG,
  terminalVelocity, dragDecel, assessImpact, hospitalBill,
  windshieldEjection, moonVsEarth, abinToBillBone, ANATOMY } from '../physicsMedical.mjs';
let fail = 0; const eq=(n,a,b,t=0.01)=>{const ok=Math.abs(a-b)<=t;console.log(`${ok?'PASS':'FAIL'} ${n}: ${a} vs ${b}`);if(!ok)fail++;};
const ok=(n,c)=>{console.log(`${c?'PASS':'FAIL'} ${n}`);if(!c)fail++;};
// 20m drop: Earth v=sqrt(2*9.81*20)=19.81 t=2.02; Moon v=8.05 t=4.97
let d=moonVsEarth(20);
eq('earth 20m v',d.earth.velocity,19.81); eq('earth 20m t',d.earth.time,2.02);
eq('moon 20m v',d.moon.velocity,8.05); eq('moon 20m t',d.moon.time,4.97);
eq('mars 20m v',d.mars.velocity,12.18); ok('zeroG no fall',d.zeroG.velocity===0);
// Same height Moon impact KE ratio = g ratio 1.62/9.81=0.165
eq('moon/earth KE ratio',kineticEnergy(75,d.moon.velocity)/kineticEnergy(75,d.earth.velocity),0.165,0.002);
// Jump 3 m/s: Earth apex .46m hang .61s; Moon apex 2.78m hang 3.70s
eq('earth jump apex',jumpArc(3,'earth').apex,0.46); eq('moon jump apex',jumpArc(3,'moon').apex,2.78);
eq('moon hang',jumpArc(3,'moon').hangTime,3.70);
// Launch 20 m/s 45deg: Earth 40.8m Moon 246.9m (no drag)
eq('earth range',launchRange(20,45,'earth'),40.77,0.05); eq('moon range',launchRange(20,45,'moon'),246.9,0.2);
eq('moon drag zero',dragDecel(30,'moon'),0); ok('earth terminal spread ~41',Math.abs(terminalVelocity('earth')-41.4)<1);
ok('earth terminal head-down ~80',Math.abs(terminalVelocity('earth',75,0.18)-81.7)<2);
ok('moon terminal none',terminalVelocity('moon')===Infinity);
// KE windshield: 75kg at 25 m/s (90kmh)=23437J; ejection exit 21.25
eq('KE 90kmh',kineticEnergy(75,25),23437.5,1);
let e=windshieldEjection(25,false); eq('eject exit',e.exitSpeed,21.3,0.1);
ok('eject fractures',e.hits.some(h=>h.severity>=2)); ok('eject bill >40k',e.bill.total>40000);
console.log('ejection bill',e.bill.total,e.hits.map(h=>`${h.boneId}:${h.type}`).join(' '));
ok('seatbelt no eject',windshieldEjection(25,true).ejected===false);
// Impact g: 10 m/s stop 0.05m = 102g
eq('impactG',impactG(10,0.05),101.9,0.5);
// Slow fall no fracture, fast femur shatters
ok('slow skull ok',assessImpact({boneId:'skull',speed:3}).severity<2);
ok('fast femur severe',assessImpact({boneId:'l_femur',speed:22,energyShare:0.35}).severity>=3);
// Bill lines carry ICD + ER line
let b=hospitalBill([assessImpact({boneId:'ribcage',speed:20,energyShare:0.4})]);
ok('bill organ line',b.lines.some(l=>l.label.includes('Pneumothorax')));
ok('anatomy 13 bones',Object.keys(ANATOMY).length===13);
ok('abin map',abinToBillBone('LeftForeArm')==='l_radius'&&abinToBillBone('Head')==='skull');
console.log(fail?`GATE FAIL ${fail}`:'GATE PASS all'); process.exit(fail?1:0);
