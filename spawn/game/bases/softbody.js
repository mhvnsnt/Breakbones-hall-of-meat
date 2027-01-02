// Soft-body node/beam vehicle + occupant injury — Muse Fringe, Jan 1 2027.
// System shape from Rigs of Rods (BeamNG's open-source ancestor, GPL-3.0,
// vendored bases/softbody/rigs-of-rods/source/main/physics): nodes with mass,
// beams as spring-dampers with break threshold, flexbody = visual mesh bound
// to nodes. Implementation below is original Breakbones JS (no RoR code copied),
// wired for vehicle crash crumple + windshield ejection + hospital bill.
export function createSoftBody(nodes, beams) {
  return { nodes: nodes.map(n => ({ pos:[...n.pos], prev:[...n.pos], vel:[0,0,0],
      mass:n.mass??10, radius:n.radius??0.15, fixed:!!n.fixed, role:n.role??'chassis' })),
    beams: beams.map(b => ({ a:b.a, b:b.b, rest:b.rest ?? dist(nodes[b.a].pos, nodes[b.b].pos),
      spring:b.spring??40000, damp:b.damp??400, breakStrain:b.breakStrain??0.55, broken:false, strain:0 })),
    brokenBeams:0, maxStrain:0 };
}
const dist=(a,b)=>Math.hypot(a[0]-b[0],a[1]-b[1],a[2]-b[2]);
export function stepSoftBody(sb, dt, opts={}) {
  const g = opts.gravity ?? -9.81, groundY = opts.groundY ?? 0;
  const sub = Math.max(1, Math.ceil(dt/ (1/240))), h = dt/sub;
  for (let s=0;s<sub;s++) {
    for (const n of sb.nodes) { if (n.fixed) continue;
      n.vel[1]+=g*h; for(let i=0;i<3;i++) n.pos[i]+=n.vel[i]*h; }
    for (const bm of sb.beams) { if (bm.broken) continue;
      const A=sb.nodes[bm.a], B=sb.nodes[bm.b];
      const d=[B.pos[0]-A.pos[0],B.pos[1]-A.pos[1],B.pos[2]-A.pos[2]];
      const len=Math.hypot(...d)||1e-6, dir=d.map(v=>v/len);
      bm.strain=(len-bm.rest)/bm.rest; sb.maxStrain=Math.max(sb.maxStrain,Math.abs(bm.strain));
      if (Math.abs(bm.strain)>bm.breakStrain) { bm.broken=true; sb.brokenBeams++; continue; }
      const relVel=(B.vel[0]-A.vel[0])*dir[0]+(B.vel[1]-A.vel[1])*dir[1]+(B.vel[2]-A.vel[2])*dir[2];
      const f=bm.spring*(len-bm.rest)+bm.damp*relVel;
      for(let i=0;i<3;i++){ if(!A.fixed)A.vel[i]+=dir[i]*f/A.mass*h; if(!B.fixed)B.vel[i]-=dir[i]*f/B.mass*h; } }
    for (const n of sb.nodes) { if (n.fixed) continue;
      if (n.pos[1]<groundY+n.radius){ n.pos[1]=groundY+n.radius;
        if(n.vel[1]<0)n.vel[1]*=-(opts.restitution??0.15);
        n.vel[0]*=0.85; n.vel[2]*=0.85; } }
  }
  return sb;
}
// Box chassis: 8 corner nodes + edge/diagonal beams; occupant node optional.
export function createChassis({w=1.8,h=0.9,l=4.2,mass=1200,occupant=false}={}) {
  const c=[]; for(const y of [0,h])for(const z of [-l/2,l/2])for(const x of [-w/2,w/2])c.push({pos:[x,y,z],mass:mass/8});
  const beams=[]; for(let i=0;i<8;i++)for(let j=i+1;j<8;j++)beams.push({a:i,b:j});
  const sb=createSoftBody(c,beams);
  if(occupant){ sb.nodes.push({pos:[0,h*0.7,0],prev:[0,h*0.7,0],vel:[0,0,0],mass:80,radius:0.3,fixed:false,role:'occupant'});
    for(let i=0;i<8;i++)sb.beams.push({a:8,b:i,rest:dist(sb.nodes[8].pos,c[i].pos),spring:6000,damp:300,breakStrain:0.35,broken:false,strain:0}); }
  return sb;
}
// Occupant injury: peak deceleration (g) + ejection -> bone damage vs bill table.
export function occupantInjury({peakG=0, ejected=false, belted=false, bones=[]}={}) {
  const effG = belted && !ejected ? peakG*0.45 : peakG;
  const hurt = bones.filter(b => effG*2.2 >= (b.breakImpulse??99) || (ejected && effG>18 && (b.breakImpulse??99)<=16));
  return { peakG, effectiveG:effG, ejected, belted,
    brokenBones:hurt.map(b=>b.id), bill:hurt.reduce((s,b)=>s+(b.cost??0),0) };
}
export function ejectionCheck({deltaV=0, belted=false, windshieldIntact=true}={}) {
  return !belted && windshieldIntact && deltaV>11; // m/s frontal delta-v, unbelted
}
