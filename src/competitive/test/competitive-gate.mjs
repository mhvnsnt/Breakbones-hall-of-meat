// Gate: node src/competitive/test/competitive-gate.mjs
import assert from 'node:assert';
import { computeRunScore, Scoreboard, boardIdsFor, toOnlineRecord, validateOnlineRecord,
  scoreTier, ratingTier, updateRating, missionStars, evaluateAchievements, ACHIEVEMENTS,
  VEHICLES, vehicleById, ownsVehicle, buyVehicle, takeVehicle }
  from '../competitive.mjs';

let n = 0; const ok = (cond, label) => { assert(cond, label); n++; console.log('ok', label); };

// Score model: windshield run from the v96 film shape.
const run = computeRunScore({ bill: 60150, brokenBones: ['skull','ribs','l-femur','r-femur','l-tibia','r-tibia','l-humerus','r-humerus','r-radius'],
  airtimeSec: 3, fallHeightM: 18, topSpeedMps: 28, rotations: 2, bailSec: 8, vehicleSpeedMps: 30,
  objectsBroken: 4, poses: ['spread'], gestures: ['horns'], comboEvents: 6, styleEvents: ['pose','pose','pose'] });
console.log(run);
ok(run.buckets.bill === 60150, 'bill bucket 60150');
ok(run.buckets.bones === 10000, 'bones 9x1000 + skull double = 10000');
ok(run.multiplier > 1 && run.multiplier <= 10, `multiplier ${run.multiplier} in cap`);
ok(run.total > run.base, 'total above base, higher score possible');
const bigger = computeRunScore({ bill: 250000, brokenBones: Array(12).fill('bone'), comboEvents: 40, airtimeSec: 6, fallHeightM: 60, rotations: 4 });
ok(bigger.multiplier === 10, 'multiplier caps at 10');
ok(bigger.total > 1000000, `mega run total ${bigger.total} over a million`);
const repeat = computeRunScore({ styleEvents: ['x','x','x','x'] });
ok(repeat.buckets.style === 1850, 'repeat diminishing 1000+500+250+100=1850');

// Boards: overall umbrella + every slice.
const ids = boardIdsFor({ arena: 'Downtown', mode: 'Free Roam', mission: 'Windshield Run', vehicle: 'Sedan', style: 'Parkour', parkour: 'Wall Run', season: 'S1', week: '2027-W01', day: '2027-01-01' });
for (const id of ['overall','arena:downtown','mode:free-roam','mission:windshield-run','vehicle:sedan','style:parkour','parkour:wall-run','arena-mode:downtown+free-roam','season:s1','week:2027-w01','day:2027-01-01'])
  ok(ids.includes(id), `board ${id}`);

const sb = new Scoreboard({ personalBestOnly: true });
const placed1 = sb.submit({ player: 'Mars', score: run.total, bill: 60150, arena: 'Downtown', mode: 'Free Roam', vehicle: 'Sedan', style: 'Windshield', boneCount: 9, multiplier: run.multiplier, at: 1 });
sb.submit({ player: 'Rival', score: run.total + 5000, bill: 70000, arena: 'Skate Park', mode: 'Hall of Meat', ride: 'skateboard', at: 2 });
sb.submit({ player: 'Mars', score: 100, arena: 'Downtown', mode: 'Free Roam', at: 3 }); // worse, PB keeps best
const overall = sb.top('overall', 10);
console.log(overall);
ok(placed1.overall === 1, 'first entry overall rank 1 at submit');
ok(overall[0].player === 'Rival' && overall[0].arena === 'Skate Park' && overall[0].mode === 'Hall of Meat', 'overall entry displays arena/mode');
ok(overall[1].player === 'Mars' && overall[1].score === run.total && overall[1].vehicle === 'Sedan' && overall[1].style === 'Windshield', 'overall row shows vehicle/style, PB kept');
ok(sb.top('arena:downtown')[0].player === 'Mars', 'per-arena board');
ok(sb.top('mode:hall-of-meat')[0].player === 'Rival', 'per-mode board');
ok(sb.around('overall', 'Mars').length === 2, 'around-me window');

// Online shape + validation.
const rec = toOnlineRecord({ score: run.total, bill: 60150, arena: 'Downtown', mode: 'Free Roam', vehicle: 'Sedan', multiplier: run.multiplier });
ok(rec.leaderboard_id === 'breakbones_overall' && rec.subscore === 60150, 'nakama record shape');
ok(validateOnlineRecord(rec).ok, 'valid record passes');
ok(!validateOnlineRecord({ leaderboard_id: 'x', score: -5, subscore: 0 }).ok, 'cheat score rejected');

// Tiers, rating, stars, achievements.
ok(scoreTier(60150) === 'Sixty Grand Club', 'score tier');
ok(ratingTier(1500) === 'Bailer', 'rating tier');
const after = updateRating({ rating: 1500 }, { rating: 1500 }, 1);
ok(after.rating === 1516, 'even match win +16');
ok(missionStars(120000) === 4, 'mission stars 4 of 5');
const earned = evaluateAchievements({ bailed: true, ejection: 'windshield', seatbelt: false, bill: 60150, boneCount: 9, headBroken: true, score: run.total, overallRank: 2 });
const earnedIds = earned.map((a) => a.id);
for (const id of ['first-bail','windshield','bill-60k','head-first','no-seatbelt'.replace('no-seatbelt','seatbelt-off'),'overall-top10'])
  ok(earnedIds.includes(id), `achievement ${id}`);
ok(ACHIEVEMENTS.length >= 25, `${ACHIEVEMENTS.length} achievements defined`);

// Owner achievements + vehicle ownership Jan 1 19:48-19:49 CST.
ok(vehicleById('wheelchair')?.name === 'Wheelchair', 'wheelchair in vehicle list');
ok(VEHICLES.length >= 9 && VEHICLES.every((v) => v.id && v.name), `${VEHICLES.length} vehicles catalogued`);
const steal1 = takeVehicle({}, 'sedan');
ok(steal1.stolen && steal1.firstSteal && steal1.career.stolenCount === 1, 'first steal flags GTA fact');
const steal2 = takeVehicle(steal1.career, 'pickup');
ok(steal2.stolen && !steal2.firstSteal, 'second steal not first');
const bought = buyVehicle({}, 'wheelchair', 5000);
ok(bought.ok && bought.moneyLeft === 3800 && ownsVehicle(bought.career, 'wheelchair'), 'buy wheelchair into garage');
ok(!buyVehicle({}, 'sports-car', 100).ok, 'cannot afford sports car rejected');
ok(takeVehicle(bought.career, 'wheelchair').stolen === false, 'owned vehicle is not a steal');
const refIds = evaluateAchievements({ firstSteal: true, pose: 'flying-judo-kick', hitTarget: 'civilian', ride: 'wheelchair', bailed: true, score: 5000 }, bought.career).map((a) => a.id);
for (const id of ['grand-theft-auto','bruce-lee','happy-wheels','wheelchair-score','first-owned'])
  ok(refIds.includes(id), `owner achievement ${id}`);
ok(!evaluateAchievements({ pose: 'flying-judo-kick', hitTarget: 'wall' }).some((a) => a.id === 'bruce-lee'), 'bruce lee needs person hit');
ok(!evaluateAchievements({ ride: 'wheelchair', bailed: false }).some((a) => a.id === 'happy-wheels'), 'happy wheels needs bail');
ok(ACHIEVEMENTS.slice(0,3).map((a)=>a[1]).join('|') === 'Grand Theft Auto|Bruce Lee|Happy Wheels', 'owner three exact first');
const sugg = evaluateAchievements({ bailed: true, objectsBroken: 4, topSpeedMps: 45, airtimeSec: 11 }, { bonesBroken: 120, careerBill: 2000000, runsFinished: 30 });
const suggOnly = sugg.filter((a) => a.suggested);
ok(suggOnly.length >= 5 && suggOnly.every((a) => a.suggested === 'muse-suggested' && a.ownerVerdict === 'pending'), 'muse-suggested set marked verdict pending');
const approved = evaluateAchievements({ ejection: 'windshield', vehicleSpeedMps: 30, parkour: 'wall-run', bailed: true, boneCount: 2, arena: 'moon', impactSurface: 'test-wall' }, { bonesBroken: 2 });
for (const id of ['flatout','mirrors-edge','hall-of-meat','moon-landing','crash-test-dummy'])
  ok(approved.some((a) => a.id === id && a.ownerVerdict === 'APPROVED'), `owner approved ${id}`);

const approved2 = [...evaluateAchievements({ ride: 'skateboard', comboEvents: 4 }), ...evaluateAchievements({ crumple: 0.458, wipeout: true, gravity: 'zero', bailed: true, hitByVehicle: true, traffic: true, bill: 100000 }, { careerBill: 100000 })];
for (const id of ['tony-hawk','beamng','wipeout','zero-gravity','traffic','big-bill'])
  ok(approved2.some((a) => a.id === id && a.ownerVerdict === 'APPROVED'), `owner approved2 ${id}`);
ok(ACHIEVEMENTS.find(([id]) => id === 'big-bill')[1] === 'Big Bill', 'Big Bill name exact');
ok(!evaluateAchievements({ bill: 99999 }).some((a) => a.id === 'big-bill'), 'big bill needs 100k');

console.log(`PASS competitive gate ${n} checks, boards=${sb.boardIds().length}, runTotal=${run.total}, megaTotal=${bigger.total}`);
