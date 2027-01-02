import {X as gx,Z as gz,cell,surface,road} from './grid.js'
import {solveTwoBone,gripGate} from './partials.js'
import {handToHandleIK,footPlantIK} from './nextWave.js'
import {pose} from 'lib/motion'
const limit=x=>Math.max(-1,Math.min(1,x)),sin=Math.sin,cos=Math.cos
// Two-link solve in the turning body's frame. Retain stance anchors in world metres.
export function plant(t,s,ground){let p=t.at,y=t.rotation.y,v=Math.hypot(s.x,s.z),stride=Math.min(.29,v*.14)
 for(let i of [-1,1]){let side=i<0?'left':'right',a=(s.travel/(4*Math.max(.1,stride))+(i>0?.5:0))%1,h=s[side],x=p.x+i*.12*cos(y),z=p.z-i*.12*sin(y)
 if(!h||Math.hypot(x-h.x,z-h.z)>.43||a<.5&&h.swing||v<.07&&h.swing)h=s[side]={x:x-sin(y)*stride,z:z-cos(y)*stride}
 let u=(a-.5)*2,lift=0;if(a>=.5&&v>.07){h.swing=true;let d=stride*(2*u-1);h.x=x-sin(y)*d;h.z=z-cos(y)*d;lift=.115*sin(u*Math.PI)}
 let leg=footPlantIK([x,p.y-.1,z],[h.x,ground(h.z,h.x)+lift,h.z],.43,.43);if(!h.swing&&h.last)s.slide=Math.max(s.slide||0,1000*Math.hypot(leg.end[0]-h.last[0],leg.end[2]-h.last[2]));h.last=h.swing?null:leg.end;
 let f=-(h.z-z)*cos(y)-(h.x-x)*sin(y),down=p.y-ground(h.z,h.x)-.109-lift-Math.min(.09,leg.pelvisDropM),bend=Math.acos(limit(Math.hypot(f,down)/.85));pose(t,side+'UpperLeg',Math.atan2(f,down)+bend-t.rotation.x,0,Math.asin(limit(((h.x-x)*cos(y)-(h.z-z)*sin(y))/.84))-t.rotation.z);pose(t,side+'LowerLeg',-2*bend,0,0);pose(t,side+'Foot',bend-Math.atan2(f,down)+Math.atan((ground(h.z-.09,h.x)-ground(h.z+.09,h.x))/.18)*cos(y),0,0)
 }}
export function grip(t,i,x,y,z){let side=i<0?'left':'right',a=t.rotation.y,X=x-t.at.x,Z=z-t.at.z,r=X*cos(a)-Z*sin(a)-i*.19,f=-Z*cos(a)-X*sin(a),d=t.at.y+.41-y,arm=handToHandleIK([0,0,0],[r,-d,-f],.35,.34),b=Math.acos(limit(Math.hypot(...arm.end)/.69));if(t.airKit&&t.walk?.thrust.held){let u=Math.hypot(r,f),sol=solveTwoBone({x:0,y:0},{x:u,y:d},.35,.34),l=t.airKit.fit??=[];l.push(1000*Math.hypot(sol.hand.x-u,sol.hand.y-d));if(l.length>60)l.shift();t.airKit.gate=gripGate(l);b=Math.atan2(sol.elbow.y,sol.elbow.x)-Math.atan2(d,u)}if(t.street?.pair)t.street.grips.push(arm.errorM*1000);pose(t,side+'UpperArm',Math.atan2(f,d)-b,-Math.atan2(r,Math.hypot(f,d)),i*(-.785)+Math.asin(limit(r/.69)),1,true);pose(t,side+'LowerArm',2*b,0,-i*.24,1,true)}
export function wheel(t,q,y){for(let i of [-1,1])grip(t,i,q.x+i*.19*cos(y)-.42*sin(y),q.y+1.07,q.z-i*.19*sin(y)-.42*cos(y))}
export function holdRail(t,h,id,dt){let w=t.walk,p=t.at,b=w.ride||t.loose,deck=b?.gear?.kind===0&&id>=0&&(id>=16&&id<=23||id>=113&&id<132)&&w.phase<3,bar=t.street&&!t.street.drive&&!t.street.flight&&w.thrust.held?t.street.board:null
function glove(i,x,y,z,bar){let k='mit'+i,o=h[k];if(!o||o.cuff.bar!==bar){if(o)destroy(o);o=h[k]=spawn({cuff:{side:i,bar},at:[1,x,y,z],rotation:[0,0,0],passable:true})}o.at=[1,x,y,z];o.rotation.y=t.rotation.y;w.clasp=true}
if(bar&&cell(p)&&Math.abs(p.z-gz(cell(p)))<1.25&&Math.abs(Math.abs(p.x-gx(cell(p)))-6)<.49){let cx=gx(cell(p)),sign=Math.sign(p.x-cx);t.rotation.y=-sign*1.57;p.x=cx+sign*5.79;for(let i of [-1,1]){glove(i,cx+6*sign,19.04,p.z+.22*i*sign,true);grip(t,i,cx+6*sign,19.04,p.z+.22*i*sign);pose(t,(i<0?"left":"right")+"Hand",-.38,0,0)}h.lock='rail';return}
if(deck||bar){let o=deck?b:bar,y=t.rotation.y,x=p.x-.39*sin(y),z=p.z-.39*cos(y),v=p.y-.04;o.at=[1,x,v,z];o.rotation=[0,y+1.57,0];for(let i of [-1,1]){glove(i,x+i*.21*cos(y),v,z-i*.21*sin(y),false);grip(t,i,x+i*.21*cos(y),v,z-i*.21*sin(y));pose(t,(i<0?'left':'right')+'Hand',.72,0,0)}h.lock=true}else if(h.lock){h.lock=false;w.clasp=false;for(let i of [-1,1]){destroy(h["mit"+i]);h["mit"+i]=null}for(let side of ['left','right'])for(let n of ['Hand','UpperArm','LowerArm'])pose(t,side+n,0,0,0,0)}}
