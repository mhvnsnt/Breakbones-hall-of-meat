import {EUPHORIA,pickBehavior} from './photoEuphoria.js'
// Accelerations in m/s², paired with an opposing force on the proximal joint.
import {selectEuphoriaBehavior,BEHAVIOR_TENSION} from './bases/euphoria-behaviors.js'
export function react(t,d,h,hit){
 const n=d.nodes,w=(t.patient||t.walk),age=d.age,after=d.first<0?-1:age-d.first
 let behavior=selectEuphoriaBehavior({airborne:after<0,contact:after>=0,speed:w.speed,impact:after<.25?w.peakHit/3.6:0,broken:w.bones,conscious:!(w.bones>7&&after>.75),nearGrab:!!d.grip}),tension=BEHAVIOR_TENSION[behavior]
 let action=pickBehavior({speed:w.speed,airborne:after<0,carHit:!!d.struck,fallM:Math.max(0,n[0].p[1])}),tune=EUPHORIA[action]||EUPHORIA.balance
 function pull(i,j,x,y,z,strength){let a=n[i],b=n[j],goal=[x,y,z];for(let k=0;k<3;k++){let dv=h*tension*strength*(.86+.24*tune.strength)*(i<11?1:.94)*Math.max(-80,Math.min(80,155*(goal[k]+b.p[k]-a.p[k])-(9+4*tune.damp)*(a.v[k]-b.v[k])));a.v[k]+=dv;b.v[k]-=dv*b.im/a.im}}
 let roof=n[0].p[2]>-16&&n[0].p[1]>16,dy=n[0].p[1]-(roof?18+Math.max(0,-10-n[0].p[2])*.3:0),eta=dy/Math.max(1,-n[0].v[1]);
 let state=after<0?eta<.095?'CATCH':eta<.2?'BRACE':dy<2?'BALANCE':'WINDMILL':after<.26?'STAGGER':after<1.15?'WRITHE':'RELAX'
 for(let side=0;side<2;side++){
 let s=side*2-1,i=8+side*2,j=2+side,k=i+4,a=n[i],phase=age*13+side*3.14
 if(state==='CATCH'||state==='BRACE'){pull(i,j,s*.19,state==='CATCH'?-.45:-.31,-.23,w.styled?.37:.95);pull(k,side,s*.18,-.69,.16,.34)}
 if(state==='BALANCE'||state==='WINDMILL'){pull(i,j,s*.36,.32*Math.sin(phase),.31*Math.cos(phase),.48);pull(k,side,s*.15,-.82,-n[side].v[2]*.018,.38)}
 if(after>.32&&after<1.3&&dy<1.35){let effort=Math.min(.68,1.3-after)/(1+w.bones*.16);pull(i,j,s*.29,-.58,-.14,effort);pull(k,side,s*.23,-.52,.23,effort);pull(j,side,s*.03,.49,-.09,effort);t.recovering=age}
 if(d.struck&&after<.8)pull(i,j,s*.42,.37*Math.cos(phase),.36,.8);if(eta<.13&&after<0&&dy<1.6)pull(i,j,s*.12,.25,-.15,.38);if(state==='STAGGER')pull(k,side,s*.24,-.61,-.41*Math.cos(phase),.53)
 if(state==='WRITHE'){let f=(1.15-after)*.48;pull(i,j,-s*.15,-.31,-.15,f);pull(k,side,s*.16,-.32,.21*Math.sin(phase),f)}
 if(!d.grip&&after<.3&&Math.abs(a.p[0])>7.72&&(roof||a.p[1]<1.6))d.grip={i,p:a.p.slice(),until:age+.19}
 if(d.grip?.i===i&&age<d.grip.until){state='GRAB';for(let m=0;m<3;m++)a.v[m]+=h*Math.max(-125,Math.min(125,240*(d.grip.p[m]-a.p[m])-17*a.v[m]))}
 }
 if(behavior==='getUp')pull(4,5,0,.45,0,.25);w.reflex=behavior.toUpperCase()
 let car=t.traffic;if(car?.gear&&!d.struck){for(let a of n){let p=a.p;if(p[1]>1.43+a.r||Math.abs(p[0]-car.at.x)>1.06+a.r||Math.abs(p[2]-car.at.z)>2.05+a.r)continue;let v=16-a.v[2];if(v<3)continue;d.struck=true;w.cause='TRAFFIC';a.incoming=a.v.slice();hit(t,d,a,{surface:'Vehicle',speed:v,a:0,b:0,c:1},Math.hypot(...a.v));for(let b of n){b.v[2]+=v*.59;b.v[1]+=4.6;b.v[0]-=3.2}break}}
}
