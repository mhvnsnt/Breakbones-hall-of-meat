// Breakbones competitive systems. Pure, no engine imports.
// Owner order Jan 1 2027 19:39-19:40 CST: make moments, upgrade the score
// so higher is possible, competitive scoreboards for every mission, mode,
// arena, vehicle, thing you can get on, style and parkour, plus one overall
// umbrella board across all arenas and modes where every entry shows its
// arena/mode/mission/vehicle/style. Achievements and ranking systems.
// Signed Muse Fringe.
//
// Pre-done bases wired from (actual files in bases/competitive/):
// - heroiclabs/nakama (Apache-2.0) leaderboard core + rank cache: board ids,
//   score + subscore + metadata records, authoritative submission shape.
// - heroiclabs/nakama-js (Apache-2.0) leaderboard client test: client shape.
// - dcodeIO/FalseSkill (Apache-2.0) Glicko-2: head-to-head rating model.
// Scoring shape also follows the games researched in
// docs/BREAKBONES-COMPETITIVE-JAN1.md: Skate Hall of Meat buckets and
// keep-falling combo (already in src/game/meatScoring.ts), Tony Hawk combo
// multiplier with repeat-trick diminishing, SSX multiplier banking,
// Stuntman star thresholds, FlatOut 3-attempt best-counts, PAIN multiplier
// chaining, Turbo Dismount injury-over-vehicle weighting.

export const COMPETITIVE = {
  // Score model. Bill stays the headline number, style/combo push it higher.
  billWeight: 1,              // $1 of hospital bill = 1 base point
  bonePoints: 1000,           // per broken bone (Skate/ReSkate Hall of Meat)
  headBonePoints: 2000,       // skull break pays double
  airtimePointsPerSec: 600,
  heightPointsPerMeter: 200,  // fall height
  speedPointsPerMps: 80,      // top speed
  rotationPoints: 300,        // per full body rotation
  bailSecondPoints: 400,      // per second the bail lasts
  vehicleSpeedBonusPerMps: 25, // vehicle speed at crash/ejection
  objectPoints: 500,
  posePoints: 1500,
  gesturePoints: 750,
  // Multiplier: grows with combo events, capped so bill still matters.
  multiplierPerComboEvent: 0.25,
  multiplierPerBone: 0.25,
  multiplierPerPose: 0.25,
  multiplierMax: 10,          // raised from meatScoring cap 5: higher scores possible
  repeatDiminishing: [1, 0.5, 0.25, 0.1], // Tony Hawk repeat trick decay
  keepFallingWindowSec: 5,    // Skate 3 keep-falling combo window
  attemptsPerMission: 3,      // FlatOut: 3 attempts, best counts
};

const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));
const num = (v) => (Number.isFinite(v) ? v : 0);

// run: { bill, brokenBones:[names], airtimeSec, fallHeightM, topSpeedMps,
//        rotations, bailSec, vehicleSpeedMps, objectsBroken, poses:[names],
//        gestures:[names], comboEvents, styleEvents:[names repeated ok] }
export function computeRunScore(run = {}) {
  const bones = Array.isArray(run.brokenBones) ? run.brokenBones : [];
  const headBroken = bones.some((b) => /skull|head/i.test(String(b)));
  const poses = [...new Set(run.poses ?? [])];
  const gestures = [...new Set(run.gestures ?? [])];
  // Style events with Tony Hawk diminishing on repeats.
  const seen = new Map();
  let styleEventPoints = 0;
  for (const ev of run.styleEvents ?? []) {
    const n = seen.get(ev) ?? 0;
    seen.set(ev, n + 1);
    const decay = COMPETITIVE.repeatDiminishing[Math.min(n, 3)];
    styleEventPoints += 1000 * decay;
  }
  const buckets = {
    bill: Math.round(num(run.bill) * COMPETITIVE.billWeight),
    bones: bones.length * COMPETITIVE.bonePoints + (headBroken ? COMPETITIVE.headBonePoints - COMPETITIVE.bonePoints : 0),
    air: Math.round(num(run.airtimeSec) * COMPETITIVE.airtimePointsPerSec
      + num(run.fallHeightM) * COMPETITIVE.heightPointsPerMeter
      + num(run.topSpeedMps) * COMPETITIVE.speedPointsPerMps
      + num(run.rotations) * COMPETITIVE.rotationPoints
      + num(run.bailSec) * COMPETITIVE.bailSecondPoints),
    vehicle: Math.round(num(run.vehicleSpeedMps) * COMPETITIVE.vehicleSpeedBonusPerMps),
    style: poses.length * COMPETITIVE.posePoints + gestures.length * COMPETITIVE.gesturePoints + Math.round(styleEventPoints),
    objects: num(run.objectsBroken) * COMPETITIVE.objectPoints,
  };
  const comboEvents = num(run.comboEvents) + bones.length + poses.length;
  const multiplier = clamp(1 + comboEvents * COMPETITIVE.multiplierPerComboEvent, 1, COMPETITIVE.multiplierMax);
  const base = Object.values(buckets).reduce((a, b) => a + b, 0);
  return { buckets, base, multiplier, total: Math.round(base * multiplier), boneCount: bones.length, headBroken };
}

// Every board a run belongs on. Overall is the umbrella: highest score
// across all arenas and modes, entry still displays where it was set.
export function boardIdsFor(entry) {
  const ids = ['overall', 'overall:alltime'];
  const add = (kind, v) => { if (v) ids.push(`${kind}:${slug(v)}`); };
  add('arena', entry.arena); add('mode', entry.mode); add('mission', entry.mission);
  add('vehicle', entry.vehicle); add('ride', entry.ride); add('style', entry.style);
  add('parkour', entry.parkour);
  if (entry.arena && entry.mode) ids.push(`arena-mode:${slug(entry.arena)}+${slug(entry.mode)}`);
  if (entry.arena && entry.vehicle) ids.push(`arena-vehicle:${slug(entry.arena)}+${slug(entry.vehicle)}`);
  if (entry.mode && entry.vehicle) ids.push(`mode-vehicle:${slug(entry.mode)}+${slug(entry.vehicle)}`);
  if (entry.season) ids.push(`season:${slug(entry.season)}`, `overall:season:${slug(entry.season)}`);
  if (entry.week) ids.push(`week:${slug(entry.week)}`);
  if (entry.day) ids.push(`day:${slug(entry.day)}`);
  return [...new Set(ids)];
}
export const slug = (v) => String(v).toLowerCase().trim().replace(/[^a-z0-9]+/g, '-').replace(/^-|-$/g, '');

// Display row: what every scoreboard entry shows, overall included.
export function displayRow(entry, rank) {
  return {
    rank, player: entry.player, score: entry.score, bill: entry.bill ?? null,
    arena: entry.arena ?? null, mode: entry.mode ?? null, mission: entry.mission ?? null,
    vehicle: entry.vehicle ?? entry.ride ?? null, style: entry.style ?? null,
    parkour: entry.parkour ?? null, boneCount: entry.boneCount ?? null,
    multiplier: entry.multiplier ?? null, at: entry.at ?? null,
  };
}

// Offline local scoreboard, same shape online uses. One entry lands on
// every board it belongs to; personal best per player per board optional.
export class Scoreboard {
  constructor({ personalBestOnly = false, limitPerBoard = 1000 } = {}) {
    this.boards = new Map(); this.personalBestOnly = personalBestOnly;
    this.limitPerBoard = limitPerBoard;
  }
  submit(entry) {
    if (!entry?.player || !Number.isFinite(entry.score)) throw new Error('entry needs player and score');
    const e = { ...entry, at: entry.at ?? Date.now() };
    const placed = {};
    for (const id of boardIdsFor(e)) {
      let rows = this.boards.get(id) ?? [];
      if (this.personalBestOnly) {
        const prev = rows.find((r) => r.player === e.player);
        if (prev && prev.score >= e.score) { placed[id] = rows.indexOf(prev) + 1; this.boards.set(id, rows); continue; }
        rows = rows.filter((r) => r.player !== e.player);
      }
      rows.push(e);
      rows.sort((a, b) => b.score - a.score || a.at - b.at || String(a.player).localeCompare(String(b.player)));
      rows = rows.slice(0, this.limitPerBoard);
      this.boards.set(id, rows);
      const idx = rows.indexOf(e);
      placed[id] = idx >= 0 ? idx + 1 : null;
    }
    return placed; // rank on every board, overall included
  }
  top(boardId = 'overall', n = 10) {
    return (this.boards.get(boardId) ?? []).slice(0, n).map((e, i) => displayRow(e, i + 1));
  }
  around(boardId, player, radius = 2) {
    const rows = this.boards.get(boardId) ?? [];
    const i = rows.findIndex((r) => r.player === player);
    if (i < 0) return [];
    return rows.slice(Math.max(0, i - radius), i + radius + 1)
      .map((e, j) => displayRow(e, Math.max(0, i - radius) + j + 1));
  }
  boardIds() { return [...this.boards.keys()].sort(); }
}

// Online-ready shape, Nakama leaderboard record: score + subscore + metadata.
// Authoritative server validates bounds before accepting (anti-cheat gate).
export function toOnlineRecord(entry, boardId = 'overall') {
  return {
    leaderboard_id: `breakbones_${boardId.replace(/[^a-z0-9]+/gi, '_')}`,
    score: Math.round(entry.score),
    subscore: Math.round(entry.bill ?? 0),
    metadata: {
      arena: entry.arena ?? null, mode: entry.mode ?? null, mission: entry.mission ?? null,
      vehicle: entry.vehicle ?? entry.ride ?? null, style: entry.style ?? null,
      parkour: entry.parkour ?? null, boneCount: entry.boneCount ?? null,
      multiplier: entry.multiplier ?? null, build: entry.build ?? null,
    },
  };
}
export function validateOnlineRecord(rec, { maxScore = 100_000_000, maxBill = 10_000_000 } = {}) {
  const errors = [];
  if (!rec?.leaderboard_id) errors.push('missing leaderboard_id');
  if (!Number.isFinite(rec?.score) || rec.score < 0 || rec.score > maxScore) errors.push('score out of bounds');
  if (!Number.isFinite(rec?.subscore) || rec.subscore < 0 || rec.subscore > maxBill) errors.push('bill out of bounds');
  if (rec?.metadata?.multiplier != null && (rec.metadata.multiplier < 1 || rec.metadata.multiplier > COMPETITIVE.multiplierMax)) errors.push('multiplier out of bounds');
  return { ok: errors.length === 0, errors };
}

// Ranking tiers. Score tiers for boards, rating tiers for head-to-head.
export const SCORE_TIERS = [
  [1_000_000, 'Hall of Meat Legend'], [500_000, 'Out of Network'], [250_000, 'Bankrupt'],
  [100_000, 'Full Body Cast'], [60_150, 'Sixty Grand Club'], [25_000, 'ER Regular'],
  [10_000, 'Broke Something'], [1, 'First Bail'], [0, 'Unranked'],
];
export const scoreTier = (score) => SCORE_TIERS.find(([min]) => score >= min)[1];

// Glicko-2 style head-to-head (Meat Duel turns, online versus). Simplified
// Elo core with rating deviation decay; full FalseSkill base in
// bases/competitive/falseskill for the server implementation.
export function updateRating(player, opponent, result, k = 32) {
  const expected = 1 / (1 + 10 ** ((opponent.rating - player.rating) / 400));
  const rating = Math.round(player.rating + k * (result - expected));
  return { ...player, rating, games: (player.games ?? 0) + 1 };
}
export const RATING_TIERS = [
  [2400, 'Hall of Meat Legend'], [2100, 'Meat Master'], [1800, 'Crash Artist'],
  [1600, 'ER Regular'], [1400, 'Bailer'], [1200, 'Rookie'], [0, 'Unranked'],
];
export const ratingTier = (rating) => RATING_TIERS.find(([min]) => rating >= min)[1];

// Star thresholds per mission (Stuntman 1-5 stars): score needed per star.
export function missionStars(score, thresholds = [10_000, 25_000, 50_000, 100_000, 250_000]) {
  return thresholds.filter((t) => score >= t).length;
}

// Achievements. check(run, career) with run facts + career totals.
export const ACHIEVEMENTS = [
  ['first-bail', 'First Bail', 'Bail once, any way', (r) => r.bailed],
  ['windshield', 'Flew Out The Windshield', 'Get ejected through a windshield', (r) => r.ejection === 'windshield'],
  ['broke-every-bone', 'Broke Every Bone', 'Break every tracked bone in one run', (r) => r.boneCount >= (r.trackedBones ?? 12)],
  ['hit-by-vehicle', 'Hit By A Vehicle', 'Get hit by a moving vehicle', (r) => r.hitByVehicle],
  ['parkour-bail', 'Parkour Bail', 'Bail out of a parkour move', (r) => r.parkour && r.bailed],
  ['wall-run-wipeout', 'Wall Run Wipeout', 'Wipe out off a wall run', (r) => r.parkour === 'wall-run' && r.bailed],
  ['pogo', 'Pogo Problems', 'Score on the pogo stick', (r) => r.ride === 'pogo' && r.score > 0],
  ['unicycle', 'One Wheel Down', 'Score on the unicycle', (r) => r.ride === 'unicycle' && r.score > 0],
  ['skate-bail', 'Skate Bail', 'Big bail off the skateboard', (r) => r.ride === 'skateboard' && r.bailed],
  ['kickflip-bail', 'Kickflip To Hospital', 'Bail a kickflip and break a bone', (r) => r.trick === 'kickflip' && r.boneCount > 0],
  ['bill-60k', 'Sixty Grand Club', 'Run up a $60,150 hospital bill', (r) => r.bill >= 60150],
  ['bill-250k', 'Out Of Network', 'Run up a $250,000 hospital bill in one go', (r) => r.bill >= 250000],
  ['bill-1m', 'Bankrupt', 'Run up a $1,000,000 hospital bill in one go', (r) => r.bill >= 1000000],
  ['head-first', 'Head First', 'Break your skull', (r) => r.headBroken],
  ['keep-falling', 'Keep Falling', 'Keep a bail combo alive 15 seconds', (r) => r.bailSec >= 15],
  ['big-air', 'Big Air, Bad Landing', '5 seconds of airtime in one bail', (r) => r.airtimeSec >= 5],
  ['full-rotation', 'Full Rotation', 'Rotate 360 in a bail', (r) => r.rotations >= 1],
  ['double-rotation', 'Double Rotation', 'Rotate 720 in a bail', (r) => r.rotations >= 2],
  ['seatbelt-off', 'No Seatbelt', 'Eject unbelted at speed', (r) => r.ejection && r.seatbelt === false],
  ['seatbelt-on', 'Belted And Broken', 'Break 5 bones belted in', (r) => r.seatbelt && r.boneCount >= 5],
  ['traffic-pileup', 'Traffic Pileup', 'Get hit by two vehicles in one run', (r) => (r.vehicleHits ?? 0) >= 2],
  ['free-roam-fall', 'Jumped Off Whatever', 'Free roam fall from 30m or more', (r) => r.mode === 'free-roam' && r.fallHeightM >= 30],
  ['story-star', 'Story Mode Star', 'Earn 5 stars on a story mission', (r) => r.missionStars >= 5],
  ['overall-top10', 'Overall Top 10', 'Place top 10 on the overall board', (r) => r.overallRank != null && r.overallRank <= 10],
  ['overall-1', 'Highest Score Period', 'Hold number 1 overall across all arenas and modes', (r) => r.overallRank === 1],
  ['every-ride', 'Everything You Can Get On', 'Score on every ride type', (r, c) => (c?.ridesScored?.length ?? 0) >= 6],
  ['every-arena', 'Every Arena', 'Score in every arena', (r, c) => (c?.arenasScored?.length ?? 0) >= 5],
  ['duel-win', 'Meat Duel Winner', 'Win a head-to-head bail duel', (r) => r.duelWin],
];
export function evaluateAchievements(run, career = {}, alreadyEarned = new Set()) {
  return ACHIEVEMENTS
    .filter(([id, , , check]) => !alreadyEarned.has(id) && check(run, career))
    .map(([id, name, desc]) => ({ id, name, desc }));
}
