import {gravity} from './medic.js'
import {contour} from './contour.js'
import {props} from './field.js'
import {strip,releaseHeight} from './ringside.js'
import {folded,response,shell} from './transfer.js'
// Fixed-step position constraints in world metres. Bone endpoints also drive the avatar, not a separate scoring mannequin.
import {pose as joint,motion,play,stop} from 'lib/motion'
import {PERSON} from 'lib/avatar/motion'
const sub=(a,b)=>[a[0]-b[0],a[1]-b[1],a[2]-b[2]], dot=(a,b)=>a[0]*b[0]+a[1]*b[1]+a[2]*b[2], cross=(a,b)=>[a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]], unit=a=>{let n=Math.sqrt(dot(a,a))||1;return a.map(x=>x/n)}, mid=(a,b)=>a.map((x,i)=>(x+b[i])/2), clamp=(x,l,h)=>Math.max(l,Math.min(h,x))
const unturn=(m,v)=>m.map(a=>dot(a,v)), turn=(m,v)=>[0,1,2].map(i=>v[0]*m[0][i]+v[1]*m[1][i]+v[2]*m[2][i])
function axes(x,y,z){let c=Math.cos(x),s=Math.sin(x),d=Math.cos(y),e=Math.sin(y),f=Math.cos(z),g=Math.sin(z);return [[d*f+e*s*g,c*g,d*s*g-e*f],[e*s*f-d*g,c*f,d*s*f+e*g],[c*e,-s,d*c]]}
function euler([x,y,z]){return [Math.asin(clamp(-z[1],-1,1)),Math.atan2(z[0],z[2]),Math.atan2(x[1],y[1])]}
function align(a,b){let u=unit(b),c=dot(a,u),n=cross(a,u);if(c<-.99995)return axes(0,0,Math.PI);return [[1,0,0],[0,1,0],[0,0,1]].map(v=>{let w=cross(n,v),q=cross(n,w);return v.map((x,i)=>x+w[i]+q[i]/(1+c))})}
const locked=['root','hips','spine','chest','neck','head'];for(let s of ['left','right'])for(let j of ['UpperArm','LowerArm','Hand','UpperLeg','LowerLeg','Foot'])locked.push(s+j)
const held=motion(PERSON,'impactHold',1,p=>{for(let name of locked)p.turn(name,0,0,0)},{loop:true})
export function release(t){if(!t.doll&&!(t.patient||t.walk).rest)return;for(let bone of locked)joint(t,bone,0,0,0,0);stop(t,held,0);t.doll=null}
export function dress(t,d){let q=d.nodes.map(n=>n.p),hip=mid(q[0],q[1]),up=unit(sub(mid(q[2],q[3]),hip)),back=unit(cross(sub(q[3],q[2]),up)),right=unit(cross(up,back)),m=[right,up,back];t.rotation=euler(m);t.at=[1,...hip.map((x,i)=>x-up[i]*.058)]
 for(let bone of locked.slice(0,6))joint(t,bone,0,0,0)
 let neck=unturn(m,unit(sub(q[4],mid(q[2],q[3]))));joint(t,'neck',clamp(neck[2]*.84,-.5,.44),0,-neck[0]*.85)
 for(let [i,a,b,s,arm] of [[2,7,8,-1,true],[3,9,10,1,true],[0,11,12,-1,false],[1,13,14,1,false]]){let side=s<0?'left':'right',limb=arm?'Arm':'Leg',v=arm?[s*Math.SQRT1_2,-Math.SQRT1_2,0]:[0,-1,0],A=align(v,unturn(m,sub(q[a],q[i]))),B=align(v,unturn(A,unturn(m,sub(q[b],q[a]))));joint(t,side+'Upper'+limb,...euler(A));joint(t,side+'Lower'+limb,...euler(B));joint(t,side+(arm?'Hand':'Foot'),0,0,0)}
}
export function fall(t,vx){let w=(t.patient||t.walk),rot=axes(t.rotation.x,t.rotation.y,t.rotation.z),nodes=[],links=[],k=w.phase===2&&w.styled?w.trick:4,p=t.at,d=t.doll={nodes,links,acc:0,age:0,peak:0,slow:0,first:-1,quiet:0,hits:[],touched:new Set(),echo:-1};play(t,held,{fade:0})
 function point(x,y,z,r,m,name,limit){let a=turn(rot,[x,y+.058,z]),pos=[p.x+a[0],p.y+a[1],p.z+a[2]],spin=[-1.7,2.5,-2.6,2,-2.4][k],roll=t.rollDir*5.4-.94;nodes.push({p:pos,old:pos.slice(),v:[vx-roll*a[1],w.up-spin*a[2]+roll*a[0],-w.speed+spin*a[1]],r,im:1/m,name,limit})}
 for(let s of [-1,1])point(s*.113,0,0,.159,6,'Pelvis',8)
 for(let s of [-1,1])point(s*.16,.455,0,.123,4,s<0?'L clavicle':'R clavicle',6.7)
 point(0,.722,0,.197,5,'Skull',7.8);point(0,.31,-.059,.169,8,'Ribs',6.2);point(0,.16,.045,.16,6,'Spine',8.5)
 for(let s of [-1,1]){let L=s<0?'L ':'R ',u=[s*.16,.455,0];for(let j=0;j<2;j++){let v=unit([[s,.01,j?.1:-.07],[s*(j?-.35:.24),j?.86:-.56,-1],[s*(j?-.19:.18),1,-.1],[s*.92,s*.37,-.35],[s*.57,-.72,-.56]][k]);u=u.map((x,i)=>x+v[i]*(j?.255:.26));point(...u,j?.149:.108,1.65,L+(j?'radius':'humerus'),j?5:6)}}
 for(let s of [-1,1]){let L=s<0?'L ':'R ',u=[s*.113,0,0];for(let j=0;j<2;j++){let v=unit([[s*.63,-1,j?.29:-.18],[s*.19,j?-.86:.78,j?.86:-1], [s*.04,-1,j?.16:-.09],s<0?[s*.24,j?-.14:.2,-1]:[s*.54,-1,j?.79:-.19],[s*.23,-1,j?.3:-.16]][k]);u=u.map((x,i)=>x+v[i]*(j?.45:.415));point(...u,j?.191:.128,j?2.2:4,L+(j?'tibia':'femur'),j?6.7:8)}}
 function link(i,j,min=0,max=0){let a=nodes[i],b=nodes[j],len=Math.hypot(...sub(a.p,b.p));links.push({a,b,min:min||len,max:max||min||len})}
 for(let i=0;i<7;i++)for(let j=0;j<i;j++){
 if(i===4||j===4){let l=Math.hypot(...sub(nodes[i].p,nodes[j].p));link(i,j,l-.036,l+.026)}else link(i,j)}
 for(let [a,b,c] of [[2,7,8],[3,9,10],[0,11,12],[1,13,14]]){link(a,b);link(b,c);link(a,c,folded(a<2),a<2?.864:.512);link(b,a^1,a<2?.29:.32,1);link(c,5,.28,2);link(c,4,.29,2);link(b,6,.22,2)}
 link(11,13,.23,1.1);link(12,14,.31,1.55);link(7,9,.27,1.2);link(8,10,.205,1.65);for(let i of [8,10])for(let j of [11,12,13,14])link(i,j,.226,2)
 return d
}
import {obstacles} from './routes.js'
export {obstacles}
function push(n,a,b,c,depth,surface){if(depth<=0)return;let p=n.p;p[0]+=a*depth;p[1]+=b*depth;p[2]+=c*depth;let closing=-(a*n.v[0]+b*n.v[1]+c*n.v[2]);if(!n.hit||closing>n.hit.speed)n.hit={a,b,c,surface,speed:closing}}
// Swept limb corridors with <= 11 cm spacing, including at a bent knee or elbow.
// A hit midway down a span propagates its normal and force to the nearer bone.
function span(a,b){
 let sample={p:[0,0,0],v:[0,0,0],r:0,hit:null},count=a.r>.126?5:3
 for(let k=1;k<count;k++){let t=k/count,u=1-t;sample.r=(count===5?.113:.092)+.016;sample.hit=null
 for(let i=0;i<3;i++){sample.p[i]=a.p[i]*u+b.p[i]*t;sample.v[i]=a.v[i]*u+b.v[i]*t}contacts(sample)
 if(sample.hit){let n=k*2<count?a:b;if(!n.hit||sample.hit.speed>n.hit.speed)n.hit=sample.hit
 for(let j=0;j<3;j++){let diff=(sample.p[j]-a.p[j]*u-b.p[j]*t)/(u*u+t*t);a.p[j]+=diff*u;b.p[j]+=diff*t}}}}
function contacts(n){let p=n.p,r=n.r,x=p[0],y=p[1],z=p[2],wall=y<2&&strip(y,z)?'Rail':'Wall';if(x>8-r)push(n,-1,0,0,x+r-8,wall);if(x<r-8)push(n,1,0,0,r-8-x,wall);if(z<r-95)push(n,0,0,1,r-95-z,'Hospital');if(y<r)push(n,0,1,0,r-y,'Asphalt');if(y>17&&Math.abs(x)>5){let dx=x-Math.sign(x)*6.6,dz=z-(z<0?-7:3),dy=y-(z<0?19.46:21.45),d=Math.hypot(dx,dz);if(d<1+r&&dy<r){if(dy>d-1)push(n,0,1,0,r-dy,'Roof');else push(n,dx/(d||1),0,dz/(d||1),1+r-d,'Roof')}}if(z>=-16&&y>16){let s=z<-10?.3:0,k=1/Math.hypot(1,s);push(n,0,k,s*k,r+(18-s*(z+10)-y)*k,'Ramp')}
 if(z< -16&&z> -17&&y<19.8)push(n,0,0,-1,z+16+r,'Ramp');if(y>2)return;for(let [cx,cz,hw,h,hd,label] of obstacles){if(Math.abs(x-cx)>=hw+r||Math.abs(z-cz)>=hd+r||p[1]>=h+r)continue;if(label!=="Cross"&&label!=="Bumper"){contour(n,props.findIndex(o=>o[5]===label),cx,cz,label,push);continue}let dx=x-clamp(x,cx-hw,cx+hw),dz=z-clamp(z,cz-hd,cz+hd),dy=Math.max(0,p[1]-h),l=Math.hypot(dx,dy,dz);if(l>.000001)push(n,dx/l,dy/l,dz/l,r-l,label);else {let ax=hw-Math.abs(x-cx),az=hd-Math.abs(z-cz),ay=h-p[1];if(ay<=Math.min(ax,az))push(n,0,1,0,ay+r,label);else if(ax<az)push(n,x<cx?-1:1,0,0,ax+r,label);else push(n,0,0,z<cz?-1:1,az+r,label)}}
}
import {react} from './reflex.js'
const h=1/240
function integrate(t,d,onHit){d.age+=h;react(t,d,h,onHit)
 // Counterforces at the shoulder or hip keep limb reflexes from propelling the body.
 if(d.first<0||d.age-d.first<.44){let live=d.first<0?((t.patient||t.walk).styled?.32:1):Math.exp(-8*(d.age-d.first)),phase=(d.age+(t.airtime||0))*11
 for(let i of [8,10,12,14]){let arm=i<12,a=d.nodes[i],b=d.nodes[arm?2+(i-8)/2:(i-12)/2],s=i%4===0?-1:1,m=live*h*s*(arm?37:23)
 for(let j=0;j<3;j++){let dv=m*(j===0?.45*Math.sin(phase):j===1?Math.cos(phase):Math.sin(phase));a.v[j]+=dv;b.v[j]-=dv*b.im/a.im}}}
 for(let n of d.nodes){n.v[1]-=gravity((t.patient||t.walk).orbit)*h;n.hit=null;for(let i=0;i<3;i++){n.old[i]=n.p[i];n.p[i]+=n.v[i]*h}contacts(n)}
 // Toribash-style hold then relax: brace paired wrists and ankles until low or struck.
 if((t.patient||t.walk).styled&&d.first<0&&d.nodes[0].p[1]>releaseHeight){
 for(let i of [8,12]){let a=d.nodes[i],b=d.nodes[i+2],v=sub(a.p,b.p),len=Math.hypot(...v);if(!a.span)a.span=len
 let f=.18*(len-a.span)/(len+.0001);for(let j=0;j<3;j++){a.p[j]-=v[j]*f;b.p[j]+=v[j]*f}}
 }
 for(let k=0;k<12;k++){for(let {a,b,min,max} of d.links){if((a.limp||b.limp)&&min!==max&&k%4)continue;let p=a.p,q=b.p,x=q[0]-p[0],y=q[1]-p[1],z=q[2]-p[2],l=x*x+y*y+z*z;if(l>=min*min&&l<=max*max||l<1e-10)continue;l=Math.sqrt(l);let f=(1-clamp(l,min,max)/l)/(a.im+b.im),u=f*a.im,v=f*b.im;p[0]+=x*u;p[1]+=y*u;p[2]+=z*u;q[0]-=x*v;q[1]-=y*v;q[2]-=z*v}if(k===1||k===5||k===9)shell(d.nodes);if(k%2===0){let q=d.nodes;for(let j of [0,1]){span(q[j],q[11+2*j]);span(q[11+2*j],q[12+2*j]);span(q[2+j],q[7+2*j]);span(q[7+2*j],q[8+2*j])}}for(let n of d.nodes)contacts(n)}
 if(d.first<0)for(let n of d.nodes)n.incoming=n.v.slice()
 let peak=0,center=[0,0,0];for(let n of d.nodes){let v=n.v,s=n.hit,pre=Math.hypot(...v);for(let i=0;i<3;i++)v[i]=(n.p[i]-n.old[i])/h
 if(s){let {a,b,c,speed,surface}=s,[mu,rebound]=response(surface),normal=a*v[0]+b*v[1]+c*v[2],bounce=speed>1.4?speed*(n.limp?.35:1)*rebound*(n.im>.4?.9:.72):0,drag=Math.min(1,(Math.max(.055,speed)*(.215*mu))/(Math.sqrt(Math.max(0,dot(v,v)-normal*normal))+.01));if(speed>1.4)onHit(t,d,n,s,pre);let f=Math.max(bounce,Math.min(normal,bounce+.42))-normal*(1-drag);v[0]=v[0]*(1-drag)+f*a;v[1]=v[1]*(1-drag)+f*b;v[2]=v[2]*(1-drag)+f*c}
 let len=Math.sqrt(dot(v,v)),cap=Math.min((t.patient||t.walk).orbit===1||(t.patient||t.walk).orbit===2?1:.9993,37/(len+.001));for(let i=0;i<3;i++){v[i]*=cap;center[i]+=v[i]/15}peak=Math.max(peak,len*cap)}
 for(let n of d.nodes)for(let i=0;i<3;i++)n.v[i]+=(center[i]-n.v[i])*(d.first<0?.0015:.004)
 d.peak=Math.max(d.peak,peak);d.quiet=peak<.64?d.quiet+h:0;(t.patient||t.walk).speed=Math.hypot(...center);(t.patient||t.walk).up=center[1]
}
// One outward support plane per nearby solid, chosen from the contact manifold.
// All corners of every triangle stay in the same free half-space, even on a
// diagonal across a bumper edge. Choose the least displacement for these limbs.
function clearance(t,d){let p=t.at,w=(t.patient||t.walk);w.guard=[0,0,0,0];w.padFace=[0,0,0,0]
 if(p.y>3.8)return
 for(let [x,z,a,h,b,what] of obstacles){if(Math.abs(x-p.x)>a+2||Math.abs(z-p.z)>b+2||p.y>h+2)continue
 let best=Infinity,plane,s=p.x<x?-1:1,u=p.z<z?-1:1,px=x+s*a,pz=z+u*b
 for(let [i,j,k] of normals){let nx=s*i,nz=u*k,offset=nx*px+j*h+nz*pz+.014,cost=0
 for(let n of d.nodes){let q=n.p,depth=Math.max(0,offset+n.r-(nx*q[0]+j*q[1]+nz*q[2]));cost+=depth*depth/n.im;if(cost>=best)break}
 if(cost<best){best=cost;plane=[nx,j,nz,offset];if(!best)break}}
 if(what==='Bumper')w.guard=plane;else if(what==='Cross')w.padFace=plane
 }}
const normals=[[0,1,0],[1,0,0],[0,0,1]]
for(let i=0;i<=6;i++)for(let j=0;j<=6-i;j++){let k=6-i-j;if(Math.max(i,j,k)<6)normals.push(unit([i,j,k]))}
export function tumble(t,dt,hit){let d=t.doll;d.acc+=Math.min(dt,.1)*(d.slow>0?.35:1);d.slow=Math.max(0,d.slow-dt);while(d.acc>=h){integrate(t,d,hit);d.acc-=h}dress(t,d);clearance(t,d);(t.patient||t.walk).rest=d.age;return d.age>9||d.first>=0&&((d.age-d.first>1.25&&d.quiet>.24)||d.age-d.first>4.4&&t.at.y<1.4||d.age>7)}
