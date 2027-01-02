import assert from 'node:assert';
import { newBody, applyImpact, sever, shred, bill, impairment, decalPlan, tierFor, hospitalReset, repairWear, REGIONS } from '../physicalDamage.mjs';
let n = 0; const ok = (c, m) => { assert(c, m); n++; };

// compound fracture: hard blunt shin hit -> bone through skin
let b = newBody();
let ev = applyImpact(b, 'shinL', 13, 'blunt'); // 78 dmg
ok(tierFor('shinL', b.regions.shinL.damage).id === 'compound', 'compound tier');
ok(ev[0].visuals.includes('boneProtrusion'), 'bone protrusion visual');
ok(bill(b).total === 118000 && bill(b).ranked, 'compound bill ranked');

// head dent
b = newBody(); applyImpact(b, 'head', 10, 'blunt'); // 60
ok(tierFor('head', b.regions.head.damage).id === 'dent', 'head dent tier');
ok(decalPlan(b).some(d => d.visual === 'dentMorph' && d.kind === 'morph'), 'dent morph planned');

// bruise/cut/swelling progression + limp
b = newBody(); applyImpact(b, 'thighR', 2, 'blunt');
ok(tierFor('thighR', b.regions.thighR.damage).id === 'bruise', 'bruise first');
applyImpact(b, 'thighR', 6, 'blunt');
ok(impairment(b).limp > 0.4 && impairment(b).speedMul < 1, 'limp slows walk');

// sever by cut, amputation bill + stump visuals
b = newBody(); applyImpact(b, 'forearmL', 10, 'cut');
ok(b.regions.forearmL.severed, 'cut severs');
ok(bill(b).lines[0].amount === 148000, 'arm amputation bill');

// head off ranked (owner Jan 1 22:57), shredded Totaled unranked
b = newBody(); sever(b, 'head');
ok(b.headOff && bill(b).ranked && bill(b).total === 250000, 'head off ranked $250k');
b = newBody(); applyImpact(b, 'torso', 15, 'blast'); shred(b);
ok(bill(b).total === 0 && !bill(b).ranked, 'shredded totaled unranked');

// gore settings
b = newBody(); applyImpact(b, 'shinR', 13, 'blunt');
ok(decalPlan(b, 'off').length === 0, 'gore off = no decals');
ok(!decalPlan(b, 'reduced').some(d => d.visual === 'boneProtrusion'), 'reduced hides protrusion');
ok(decalPlan(b, 'full').length > decalPlan(b, 'reduced').length, 'full shows more');

// wear persists through hospital, repair costs
b = newBody(); applyImpact(b, 'torso', 8, 'blunt');
const wearBefore = b.regions.torso.wear; hospitalReset(b);
ok(b.regions.torso.damage === 0 && b.regions.torso.wear === wearBefore, 'wear persists');
ok(repairWear(b, 100) === wearBefore * 12 && b.regions.torso.wear === 0, 'repair wear cost');

// all regions bill lines sum, decal pool cap
b = newBody(); for (const r of REGIONS) applyImpact(b, r, 16, 'blunt');
ok(decalPlan(b).length <= 96, 'decal pool capped');
ok(bill(b).total === bill(b).lines.reduce((s, l) => s + l.amount, 0), 'bill sums lines');
ok(impairment(b).guardArm, 'arm guard at fracture+');

console.log('PASS', n, 'checks');
