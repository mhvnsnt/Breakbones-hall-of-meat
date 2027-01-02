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
export function grip(t,i,x,y,z){let side=i<0?'left':'right',a=t.rotation.y,X=x-t.at.x,Z=z-t.at.z,r=X*cos(a)-Z*sin(a)-i*.19,f=-Z*cos(a)-X*sin(a),d=t.at.y+.41-y,arm=handToHandleIK([0,0,0],[r,-d,-f],.35,.34),b=Math.acos(limit(Math.hypot(...arm.end)/.69));if(t.street?.pair)t.street.grips.push(arm.errorM*1000);pose(t,side+'UpperArm',Math.atan2(f,d)-b,-Math.atan2(r,Math.hypot(f,d)),i*(-.785)+Math.asin(limit(r/.69)),1,true);pose(t,side+'LowerArm',2*b,0,-i*.24,1,true)}
export function wheel(t,q,y){for(let i of [-1,1])grip(t,i,q.x+i*.19*cos(y)-.42*sin(y),q.y+1.07,q.z-i*.19*sin(y)-.42*cos(y))}
