import {rebound} from './ringside.js'
// Dec 26 owner pack. Adapted to the existing constraint solver, not a Jolt runtime.
// OpenDMS physicsJolt material pairs; Cross uses mat_physics landingRestitution.
const tarmac=[2,.1],steel=[.8,.6],rubber=[2.5,.85],mat=[1.75,.25],concrete=[1.4,0]
export function response(surface){return surface==='Rail'?rebound:surface==='Ramp'?[1.4,.2]:surface==='Cross'?mat:surface==='Bumper'?rubber:surface==='Wall'?steel:surface==='Hospital'?concrete:tarmac}
// Anatomical blueprint flexion caps converted to distances by cosine rule.
export function folded(leg){let [a,b,angle]=leg?[.415,.45,2.15]:[.26,.255,2.25];return Math.sqrt(a*a+b*b+2*a*b*Math.cos(angle))}
// Throw bank timing only. Original bail motions. rotsm_576 / 608 / 716 / 600
export const cycles=[70,120,90,110]
// Whole-chain separation: project a dressed joint away from the closest
// point of each non-neighbour span. OpenDMS inverse-mass split; local tuning.
const chains=[[2,7,8],[3,9,10],[0,11,12],[1,13,14],[0,6,5],[1,6,5],[5,4]]
export function shell(nodes){
 for(let ids of chains)for(let j=1;j<ids.length;j++){
 let a=nodes[ids[j-1]],b=nodes[ids[j]],p=a.p,q=b.p,x=q[0]-p[0],y=q[1]-p[1],z=q[2]-p[2],l=x*x+y*y+z*z+.000001
 for(let i=4;i<15;i++){
 if(ids.includes(i)||i===5||i===6||i===4&&ids[0]<2&&ids[1]===6)continue
 let n=nodes[i],r=n.p,dx=r[0]-p[0],dy=r[1]-p[1],dz=r[2]-p[2],t=Math.min(1,Math.max(0,(dx*x+dy*y+dz*z)/l)),u=1-t
 dx-=t*x;dy-=t*y;dz-=t*z
 let d=dx*dx+dy*dy+dz*dz,h=.84*(n.r+u*a.r+t*b.r)
 if(d>=h*h||d<1e-10)continue
 let f=Math.min(.12,(h/Math.sqrt(d)-1)*.42)/(n.im+u*u*a.im+t*t*b.im)
 for(let k=0;k<3;k++){let v=f*(k===0?dx:k===1?dy:dz);r[k]+=v*n.im;p[k]-=v*u*a.im;q[k]-=v*t*b.im}
 }
 }
}
