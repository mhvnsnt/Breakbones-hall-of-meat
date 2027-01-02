// Breakbones stats + combat. Skyrim way: skills level by USE, skill-ups
// raise character level, each level = 1 perk point + Body/Stamina/Style +10.
// Trees are Breakbones canon: sports, vehicles, body, medical, combat.
// Combat moves are PAIRED units (snowball method): attacker+receiver locked,
// contact gate numbers must pass before a move is shown. — Muse Fringe

export const SKILL_MIN = 15, SKILL_MAX = 100; // Skyrim start/cap
export const TREES = {
  skate:   { name:'Skate',    xpBy:['ollie','kickflip','shoveit','grind','manual','bail-recover'], perks:[
    ['push-power','Push Power',20,null,3,'+10% push speed per rank'],
    ['pop','Pop',30,'push-power',3,'+8% ollie height per rank'],
    ['board-control','Board Control',40,'pop',2,'flip tricks land cleaner, less sketch'],
    ['hall-of-meat','Hall of Meat',60,'board-control',1,'bail combo keeps falling longer'],
    ['thirteen','Thirteen',100,'hall-of-meat',1,'Spawn Rider #13 style: style multiplier cap +2']]},
  parkour: { name:'Parkour',  xpBy:['vault','wallrun','roll','climb','precision','drop'], perks:[
    ['soft-landing','Soft Landing',20,null,3,'-8% fall injury per rank'],
    ['wall-runner','Wall Runner',35,'soft-landing',2,'longer wall runs'],
    ['cat-grab','Cat Grab',50,'wall-runner',1,'catch ledges mid-fall'],
    ['rooftop','Rooftop',70,'cat-grab',1,'rooftop routes marked, faster climb'],
    ['mirrors-edge','Mirror\'s Edge',100,'rooftop',1,'flow state: parkour chain never breaks on roll']]},
  vehicles:{ name:'Vehicles', xpBy:['drive','drift','jump-vehicle','near-miss','eject-survive','jack'], perks:[
    ['driver','Driver',20,null,3,'+handling per rank'],
    ['drift','Drift',35,'driver',2,'drift score and control up'],
    ['seatbelt-sense','Seatbelt Sense',45,'drift',1,'belt warning, ejection injury down when belted'],
    ['stunt-driver','Stunt Driver',65,'seatbelt-sense',2,'vehicle air control, landing gear'],
    ['grand-theft','Grand Theft',90,'stunt-driver',1,'jack any car fast, cops/heat slower']]},
  body:    { name:'Body',     xpBy:['take-hit','fall','sprint','bail','get-up'], perks:[
    ['bone-density','Bone Density',25,null,3,'+6% fracture threshold per rank'],
    ['pain-tolerance','Pain Tolerance',40,'bone-density',3,'stay conscious at higher g'],
    ['get-up','Get Up',55,'pain-tolerance',2,'faster recovery from ragdoll'],
    ['iron-ribs','Iron Ribs',75,'get-up',1,'rib fractures need 25% more force'],
    ['unbreakable','Unbreakable',100,'iron-ribs',1,'first fracture each run becomes a bruise']]},
  medical: { name:'Medical',  xpBy:['read-bill','treat','hospital-visit','diagnose'], perks:[
    ['first-aid','First Aid',20,null,2,'treat minor injury in free roam'],
    ['bill-reader','Bill Reader',35,'first-aid',1,'see exact bone prices before results'],
    ['insurance','Insurance',55,'bill-reader',3,'-5% career debt per rank, score bill unchanged'],
    ['surgeon','Surgeon',80,'insurance',1,'dislocations reset in field'],
    ['frequent-patient','Frequent Patient',100,'surgeon',1,'hospital fast travel, debt interest zero']]},
  combat:  { name:'Combat',   xpBy:['punch','kick','grapple','board-hit','vehicle-melee','throw'], perks:[
    ['hands','Hands',20,null,3,'+10% strike force per rank'],
    ['board-weapon','Board Weapon',35,'hands',2,'skateboard swing unlocks combos'],
    ['grappler','Grappler',50,'board-weapon',2,'wrestling grapples and throws'],
    ['vehicle-fighter','Vehicle Fighter',65,'grappler',1,'kick from scooter/bike/motorcycle, door hits'],
    ['bruce-lee','Bruce Lee',90,'vehicle-fighter',1,'flying judo kick pose, one-hit stagger']]},
  style:   { name:'Style',    xpBy:['trick','pose','outfit','decal','card'], perks:[
    ['fresh','Fresh',20,null,2,'outfit style score up'],
    ['pose','Pose',40,'fresh',2,'bail poses score'],
    ['crowd','Crowd Favorite',60,'pose',2,'respect gains up'],
    ['icon','Icon',85,'crowd',1,'your decals sell for more in shop'],
    ['legend-look','Legend Look',100,'icon',1,'legendary outfit slot']]},
  garage:  { name:'Garage',   xpBy:['repair','paint','buy-vehicle','tune','sell'], perks:[
    ['wrench','Wrench',20,null,3,'repair cost down per rank'],
    ['paint','Paint',35,'wrench',2,'custom paint jobs unlock'],
    ['tuner','Tuner',55,'paint',2,'engine/suspension tuning'],
    ['collector','Collector',75,'tuner',1,'garage holds every vehicle'],
    ['full-garage','Full Garage',100,'collector',1,'own everything, showroom board']]},
};
export const PERKS = {};
for (const [tree,t] of Object.entries(TREES))
  for (const [id,name,req,prereq,ranks,effect] of t.perks)
    PERKS[id] = {id,name,tree,req,prereq,ranks,effect};

export function newCharacter(name='Custom'){
  const skills={}; for (const k of Object.keys(TREES)) skills[k]={level:SKILL_MIN,xp:0,legendary:0};
  return {name,level:1,perkPoints:0,skills,perks:{},attrs:{body:100,stamina:100,style:100}};
}
export const xpForSkillUp = lvl => Math.round(20*Math.pow(lvl/15,1.6)); // higher skill, more use
export function gainUse(c, tree, action, amount=10){
  const t=TREES[tree]; if(!t) throw new Error('unknown tree '+tree);
  if(!t.xpBy.includes(action)) throw new Error(`${action} does not train ${tree}`);
  const s=c.skills[tree]; let ups=0;
  if(s.level>=SKILL_MAX) return {ups:0,levelUps:0};
  s.xp+=amount;
  while(s.level<SKILL_MAX && s.xp>=xpForSkillUp(s.level)){ s.xp-=xpForSkillUp(s.level); s.level++; ups++; }
  // character level: every 5 skill-ups across all skills = 1 level (Skyrim-like)
  c._skillUps=(c._skillUps||0)+ups; let levelUps=0;
  while(c._skillUps>=5){ c._skillUps-=5; c.level++; c.perkPoints++; levelUps++; }
  return {ups,levelUps,skill:s.level,charLevel:c.level,perkPoints:c.perkPoints};
}
export function levelUpChoice(c, attr){ if(!['body','stamina','style'].includes(attr)) throw new Error('attr'); c.attrs[attr]+=10; return c.attrs[attr]; }
export function canTakePerk(c,id){
  const p=PERKS[id]; if(!p) return {ok:false,why:'unknown perk'};
  if(c.skills[p.tree].level<p.req) return {ok:false,why:`needs ${p.tree} ${p.req}, has ${c.skills[p.tree].level}`};
  if(p.prereq && !c.perks[p.prereq]) return {ok:false,why:'needs perk '+p.prereq};
  if((c.perks[id]||0)>=p.ranks) return {ok:false,why:'max rank'};
  if(c.perkPoints<1) return {ok:false,why:'no perk points'};
  return {ok:true};
}
export function takePerk(c,id){ const r=canTakePerk(c,id); if(!r.ok) throw new Error(r.why); c.perkPoints--; c.perks[id]=(c.perks[id]||0)+1; return c.perks[id]; }
export function makeLegendary(c,tree){ const s=c.skills[tree]; if(s.level<SKILL_MAX) throw new Error('needs 100');
  let refund=0; for(const p of Object.values(PERKS)) if(p.tree===tree&&c.perks[p.id]){refund+=c.perks[p.id]; delete c.perks[p.id];}
  s.level=SKILL_MIN; s.xp=0; s.legendary++; c.perkPoints+=refund; return {refund,legendary:s.legendary}; }

// ---- Combat: paired moves, frame data, vehicle melee ----
export const MOVES = {
  punch:        {name:'Punch',tree:'combat',startup:6,active:4,recovery:10,forceN:1800,paired:false,receiver:'stagger'},
  flyingJudoKick:{name:'Flying Judo Kick',tree:'combat',startup:14,active:6,recovery:22,forceN:4200,paired:true,receiver:'knockdown',achievement:'Bruce Lee',pose:'judo-kick'},
  skateboardSwing:{name:'Skateboard Swing',tree:'combat',startup:10,active:5,recovery:16,forceN:2600,paired:false,receiver:'stagger',needs:'skateboard-in-hand'},
  grappleThrow: {name:'Grapple Throw',tree:'combat',startup:12,active:30,recovery:18,forceN:3000,paired:true,receiver:'thrown-ragdoll',wrestling:true},
  scooterKick:  {name:'Scooter Kick',tree:'combat',startup:8,active:5,recovery:12,forceN:2200,paired:false,receiver:'knockdown',vehicle:'scooter',side:true},
  bikeKick:     {name:'Bike Kick',tree:'combat',startup:8,active:5,recovery:12,forceN:2400,paired:false,receiver:'knockdown',vehicle:'bicycle',side:true},
  motorcycleKick:{name:'Motorcycle Kick',tree:'combat',startup:8,active:5,recovery:14,forceN:3200,paired:false,receiver:'knockdown',vehicle:'motorcycle',side:true},
  carDoorHit:   {name:'Car Door Hit',tree:'combat',startup:9,active:6,recovery:15,forceN:3800,paired:false,receiver:'knockdown',vehicle:'car',door:'open-swing'},
  kickDoorOut:  {name:'Kick Door Out',tree:'combat',startup:11,active:6,recovery:18,forceN:3600,paired:false,receiver:'knockdown',vehicle:'car',door:'none-or-open',note:'kick out through where door is missing/open'},
  doorSlam:     {name:'Door Slam',tree:'combat',startup:7,active:4,recovery:12,forceN:3000,paired:true,receiver:'crushed-stagger',vehicle:'car',door:'slam'},
};
// Snowball paired gate: numbers a move must pass in-engine before showing.
export const PAIRED_GATE = {handMedianMm:30,handWorstMm:60,penetrationFramesOver10mm:0,
  facingDotMin:0.98,footSlideMm:10,endSyncMm:20,endSyncDeg:3};
export function pairedGatePass(m){ return m.handMedianMm<=PAIRED_GATE.handMedianMm &&
  m.handWorstMm<=PAIRED_GATE.handWorstMm && m.penetrationFramesOver10mm===0 &&
  m.facingDot>=PAIRED_GATE.facingDotMin && m.footSlideMm<=PAIRED_GATE.footSlideMm &&
  m.endSyncMm<=PAIRED_GATE.endSyncMm && m.endSyncDeg<=PAIRED_GATE.endSyncDeg; }

export function resolveHit(c, moveId, ctx={}){
  const m=MOVES[moveId]; if(!m) throw new Error('unknown move '+moveId);
  if(m.vehicle && ctx.vehicle!==m.vehicle) return {hit:false,why:`needs ${m.vehicle}`};
  if(m.door==='open-swing' && ctx.door!=='open') return {hit:false,why:'door must be open to swing it into somebody'};
  if(m.door==='none-or-open' && !(ctx.door==='none'||ctx.door==='open')) return {hit:false,why:'kick out needs door missing or open'};
  if(m.door==='slam' && ctx.door!=='open') return {hit:false,why:'slam needs open door'};
  if(m.needs && ctx.held!==m.needs) return {hit:false,why:'needs '+m.needs};
  if(ctx.speedKmh!=null && m.vehicle && ctx.speedKmh>80) return {hit:false,why:'too fast to kick/hit clean, becomes crash'};
  const hands=c.perks['hands']||0;
  const forceN=Math.round(m.forceN*(1+0.10*hands)*(1+(ctx.speedKmh||0)/200));
  const billAdd=Math.round(forceN*2.2); // injury priced into hospital bill, receiver side
  const xp=gainUse(c,'combat', m.vehicle?'vehicle-melee':(moveId==='grappleThrow'?'grapple':moveId==='skateboardSwing'?'board-hit':'kick'), 12);
  return {hit:true,move:m.name,forceN,billAdd,receiver:m.receiver,paired:m.paired,
    achievement:(m.achievement&&ctx.target&&ctx.target!=='wall')?m.achievement:null,xp};
}
