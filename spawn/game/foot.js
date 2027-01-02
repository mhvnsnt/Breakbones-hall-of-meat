import {take} from './garage.js'
import {GAITS,turnToward,stepSpeed,footPlants,WHIFF,whiffState,pickReaction,REACTIONS,doorSequence,sequenceMs} from './locomotion.js'
import {pose as bone,motion,play,stop} from 'lib/motion'
import {PERSON} from 'lib/avatar/motion'
import {fall,tumble,release,obstacles} from './anatomy.js'
import {pose} from './poses.js'
import {cue} from './crack.js'
import {stripHud} from './pad.js'
import {box} from 'lib/boxes/fit'
const clamp=(x,a=0,b=1)=>Math.min(b,Math.max(a,x)),sin=Math.sin,cos=Math.cos,parts=['hips','spine','neck','leftUpperArm','rightUpperArm','leftLowerArm','rightLowerArm','leftUpperLeg','rightUpperLeg','leftLowerLeg','rightLowerLeg'],idle=motion(PERSON,'street',1,p=>{for(let n of parts)p.turn(n,0,0,0)},{loop:true})
export function clear(t){if(!t.standing)return;for(let k of parts)bone(t,k,0,0,0,0);stop(t,idle,0);t.standing=false}
export function stand(t,s,dt){if(!t.standing){play(t,idle,{fade:.09});t.standing=true}let v=Math.hypot(s.x,s.z),a=s.step+=dt*Math.PI*(v>.1?GAITS[s.gait||"walk"].cadenceHz:0),u=sin(a)*Math.min(1,v*.46),p=s.attack,f=p?sin(Math.PI*clamp(p.age/.53)):0,k=p?.type.includes('KICK')?f:0,r=s.react||0,h=s.hand||0,l=s.leg||0,m=s.miss||0,g=s.get||0,b=sin(time.now*3)*.026
 bone(t,'hips',0,-u*.12,.06*u+l*.14);bone(t,'spine',b-v*.04-g*.94-r*.66-m*.48-(s.ribs||0)*.4,u*.19-f*.85-m*.8,.16*f+.39*k+.33*m);bone(t,'neck',.2*g-b,.4*f+.2*m,-.12*l)
 for(let i of [-1,1]){let n=i<0?'left':'right',j=i>0?1:0,q=h*j,guard=r+q,arm=f-k
 bone(t,n+'UpperArm',-.51*u*i+1.8*j*arm+guard*1.25+.56*m+.24*g,guard*i*.5,-i*(.59-.51*m-.7*arm*j-.36*k)+q*.28*sin(time.now*32));bone(t,n+'LowerArm',.17+1.2*guard+.65*m+.4*k,0,-i*.16);let plant=footPlants(a/6.283,s.gait||'walk')[n];bone(t,n+'UpperLeg',-plant.forwardM*Math.min(1,v)+plant.liftM*Math.min(1,v)+j*(1.48*k+.46*m+.3*l)+g*.88+.19*r,0,i*.08);bone(t,n+'LowerLeg',-.09-.5*Math.max(0,i*cos(a))*Math.min(1,v*.5)-.93*g-j*.4*l-.25*r,0,0)}
}
function state(){return {step:0,x:0,z:0,y:0,yaw:0,balance:1,leg:0,ribs:0,hand:0,miss:0,react:0,get:0,shake:0,lock:0}}
export function spar(){let s=state();s.target=state();return s}
export function swing(s,type){if(s.lock>0)return false;let impl=type==='BOARD'?'skateboard':type.includes('KICK')?'flyingKick':'fist';s.note="";s.attack={age:0,type,impl};s.lock=WHIFF[impl].swingMs*.001+.12;return true}
export function fight(t,s,n,board,door,dt){for(let k of ['leg','ribs','hand','get','miss','lock','shake'])s[k]=Math.max(0,s[k]-dt*(['leg','ribs','hand'].includes(k)?.24:k==='miss'?1.55:1));s.balance=clamp(s.balance+dt*.36);let a=s.attack,p=t.at,y=t.rotation.y,b=s.target
 if(a){a.age+=dt;let kick=a.type.includes('KICK'),reach=a.type==='BOARD'?1.47:kick?1.11:.86,dx=-sin(y),dz=-cos(y),x=p.x+dx*reach,z=p.z+dz*reach
 if(a.type==='BOARD'){board.at=[1,p.x+dx*.94+cos(y)*(.94-a.age*2.45),p.y+.42,p.z+dz*.97];board.rotation=[.19,y+a.age*3,1.56]}
 if(a.age>=.2&&!a.test){a.test=true;let gap=(o)=>{let X=o.x-p.x,Z=o.z-p.z,D=clamp(dx*X+dz*Z,0,reach);return Math.hypot(X-dx*D,Z-dz*D,o.y-p.y)},d=gap(n.at),hit=d<.46,metal=door&&gap({x:door.at.x+.62*sin(door.rotation.y),y:door.at.y+.61,z:door.at.z+.62*cos(door.rotation.y)})<.5||Math.abs(x)>7.75||z< -95
 if(hit||metal){cue('bounce');s.shake=.16;if(metal){s.hand=kick?0:1;if(kick)s.leg=1;s.note=kick?'SHIN • STEEL':'HAND • SHAKE IT OFF';s.steel=true;s.balance=clamp(s.balance-.34)}else{let r=pickReaction({impulse:kick?83:a.type==='BOARD'?55:28,region:kick?'torso':'head'});n.rotation.x=.68;s.note=(kick?'RIBS':'HEAD')+' / '+r.toUpperCase();b.react=1.37;b.rate=1.37/REACTIONS[r].ms*1000;b.x=dx*2;b.z=dz*2}}
 else{cue('cdn/sfx-whoosh.mp3',.76);let miss=whiffState(a.impl,false);s.miss=miss.overshootDeg/84;s.shake=.13;s.balance=clamp(s.balance-.67);s.lock=miss.recoverMs*.001+.22;s.x+=dx*1.9;s.z+=dz*1.9;s.note=d<1.24?'WHIFF   /   DUCK':'WHIFF   /   OPEN';if(d<1.24){b.react=1;b.z=dz*1.65;b.x=dx*1.65}}}
 if(a.age>.55){s.attack=null;board.at.y=-10}}
 b.react=Math.max(0,b.react-dt*(b.rate||1.34));n.at.x+=b.x*dt;n.at.z+=b.z*dt;b.x*=Math.exp(-4*dt);b.z*=Math.exp(-4*dt);n.rotation.x=-b.react*.67;n.rotation.z=.24*b.react;n.at.y=s.base+.92-.24*b.react;stand(n,b,dt)
}
let buttons=[];export function hide(){for(let b of buttons)if(b)b.style='display:none'}
function key(i,text,hot=false){let b=buttons[i]??=box('',true),phone=canvas.width<710,col=phone?3:6;b.text=text;b.style=`position:absolute;z-index:7200;${i===0?'top:2%;left:22%;width:56%':i===9?(phone?'top:62%;right:14%;width:29%':'top:81%;right:14%;width:25%'):`bottom:${3+Math.floor((i-1)/col)*6.5}%;left:${5+(i-1)%col*89/col}%;width:${87/col}%`};height:5.7%;display:grid;place-items:center;background:${hot?'#eeff37':'#141425ed'};color:${hot?'#101023':'#fff6da'};border-bottom:3px solid #ff5126;transform:skew(-7deg);font:italic 900 clamp(10px,1.12vw,20px) Arial;text-align:center`;return b.press.pressed}
const floor=z=>z< -16?0:18+.3*clamp(-10-z,0,6)
function latch(s,c,a){let p=c.at,y=c.rotation.y;s.door.at=[1,p.x-.91*cos(y)-.64*sin(y),p.y+.26,p.z+.91*sin(y)-.64*cos(y)];s.door.rotation=[c.rotation.x,y-a,0]}
export function street(t,dt,start,cleanup,impact){let w=t.walk,s=t.street,p=t.at
 if(!s){let door=w.screen===1&&w.mode===3&&w.phase<2,can=!w.screen||w.screen===4||w.screen===1&&!w.phase&&w.speed<3;if(!door&&!can)return false
 if(!(key(9,door?'Q  DOOR   /   B  TOP':'Z   /   WALK',true)||(door?w.upKey:w.downKey).pressed))return false
 let after=w.screen===4,x=door||after?p.x:0,z=door||after?p.z:2,y=floor(z),hurt=t.doll?.nodes.filter(n=>n.limp).map(n=>n.name).join()||'',speed=w.speed,car=door?w.ride:null;if(door)w.ride=null;cleanup(t);stripHud();s=t.street=spar();s.mode=w.mode;s.after=after;s.base=y;s.get=after?1:0;s.leg=+(/femur|tibia/.test(hurt));s.hand=+(/radius|humerus/.test(hurt));s.ribs=+hurt.includes('Ribs');w.screen=1;w.phase=w.speed=w.rest=0;t.at=[1,x,y+.92,z];t.rotation=[0,0,0];let add=o=>spawn({...o,passable:true,rotation:[0,0,0]});s.car=car||add({gear:{kind:3},at:[1,clamp(x+2,-4,5),y,z-6]});if(s.car.gear)s.car.gear.hinged=true;s.door=add({hatch:true,at:[1,x,y,z]});s.board=add({gear:{kind:0},at:[1,0,-10,0]});s.n=add({avatar:{wears:['kit.json']},at:[1,x-.37,y+.92,z-3.55],size:[.6,1.8,.6]});s.n.rotation.y=3.14;s.drive=door;s.v=door?speed:0;s.auto=door;s.owned=door;s.angle=0;s.yaw=0;return true}
 stripHud();let c=s.car,q=c.at,y=c.rotation.y,dx=-sin(y),dz=-cos(y),dist=Math.hypot(p.x-q.x,p.z-q.z),near=dist<3.25&&Math.abs(p.y-q.y)<2.7,dr=s.drive,from=s.from
 if(key(6,'M  MENU')||w.home.pressed||w.reset.pressed||w.downKey.pressed){clear(t);for(let a of [c,s.n,s.board,s.door])destroy(a);w.mode=s.mode;t.street=null;start(t,w.reset.pressed?1:0);return true}
 if(w.pause.pressed)s.pause=!s.pause;if(s.pause){key(0,'P   /   RESUME');return true}
 dt=Math.min(dt,.05);if(pointer.down&&!dr)s.yaw-=pointer.dx*.006
 let seat=key(1,dr?'F   EXIT':near?'F   GET IN':'F   FIND CAR',near)||w.fps.pressed||w.triangle.pressed,side=dr&&(key(2,'Q   DOOR BAIL',true)||w.upKey.pressed||s.auto),top=dr&&(key(3,'B   TOP BAIL')||w.b.pressed);s.auto=false
 if(!dr&&!s.down&&!s.trans){if(key(2,'X   PUNCH')||w.x.pressed&&!w.shiftKey.held)swing(s,'PUNCH');if(key(3,'Y   BOARD')||w.y.pressed&&!w.triangle.pressed)swing(s,'BOARD');if(key(4,'SPACE   HOP')||w.a.pressed){if(s.ground)s.y=4.5}if(key(5,'B   KICK')||w.b.pressed)swing(s,'KICK')}
 if(!s.down&&!s.trans&&(side||top||seat&&near)){if(!dr&&!s.owned){s.owned=true;if(!take(t)){if(!(w.honors&64)){w.honors|=64;s.jack=time.now+1.65}cue('tap')}}s.trans=side?'DOOR':top?'TOP':dr?'EXIT':'ENTER';if(dr&&s.v>1.6&&!top)s.trans='DOOR';s.seq=doorSequence({action:!dr?'enter':s.trans==='EXIT'?'exit':'bail',convertible:top,speedKmh:s.v*3.6});s.age=0;s.from=[p.x,p.y,p.z];cue('tap');if(!dr)clear(t)}
 let forward=w.move.forward,right=w.move.right
 if(dr&&!s.trans){s.v=clamp(s.v+dt*(forward*10-(forward?0:Math.min(1,s.v*3))),0,19);c.rotation.y-=right*dt*1.64*Math.min(1,s.v);s.yaw=c.rotation.y-.8}
 if(dr||s.v>0){q.x=clamp(q.x+dx*s.v*dt,-6,6);q.z=clamp(q.z+dz*s.v*dt,-93,12);q.y=q.z< -16?Math.max(0,q.y-(s.drop=(s.drop||0)+dt*9.81)*dt):floor(q.z);c.rotation.x=q.z<-10&&q.z>=-16?.29:0;c.gear.spin+=dt*s.v/.38;if(!dr)s.v=Math.max(0,s.v-dt*2.3);if(q.z< -16&&p.y>16&&dr&&!s.trans){s.trans='TOP';s.age=0;s.from=[p.x,p.y,p.z]}}
 if(s.trans){s.yaw=y-.8;from=s.from;let exit=s.trans!=='ENTER',bail=exit&&s.trans!=='EXIT',u=clamp((s.age+=dt)/(s.seq?sequenceMs(s.seq)*.001:.42)),f=clamp((u-.2)/.56);s.angle=s.trans==='TOP'?0:1.46*Math.min(1,u*4,bail?1:(1-u)*4);let gap=exit?1.93:0,up=s.trans==='TOP';if(up)gap=0
 t.at=[1,exit?q.x+dz*gap*f:from[0]*(1-f)+q.x*f,q.y+.96+sin(f*3.14)*.26+(up?1.7:bail?.51:0)*f,exit?q.z-dx*gap*f:from[2]*(1-f)+q.z*f];t.rotation=[0,y,(bail?-.95:0)*f];pose(t,bail&&f>.48?4:3)
 if(u===1){s.trans=null;s.drive=!exit;s.x=s.z=0;if(exit){pose(t,-1);if(bail&&(s.v>1.6||up)){s.down=true;s.roll=!up;w.speed=-dz*s.v*.77+dx*gap;w.up=up?4:1.8;fall(t,dx*s.v*.77+dz*(up?2.8:gap));w.phase=3;cue('bail');page.moment(up?'Out over the roll bar':'Wrong way out of the roadster',6,6)}else{s.v=0;s.get=.36}}else cue('boost')}}
 else if(dr){t.at=[1,q.x,q.y+.96,q.z];t.rotation=[c.rotation.x,y,0];pose(t,3)}
 else if(s.down){s.angle=s.roll?1.16+.36*sin(time.now*7):0;let done=tumble(t,dt,(o,d,n,h)=>{if(d.first<0){d.first=d.age;cue('bounce');s.shake=.16}if(h.speed>2){if(/tibia|femur/.test(n.name))s.leg=1;else if(/radius|humerus/.test(n.name))s.hand=1;else s.ribs=1}});if(done||t.doll.first>=0&&t.doll.age-t.doll.first>1.85){release(t);w.guard=w.padFace=[0,0,0,0];w.phase=w.rest=w.speed=w.up=0;s.down=false;s.get=1;s.balance=.61;s.y=0;s.angle=0;t.rotation=[0,s.yaw,0]}}
 else{fight(t,s,s.n,s.board,s.door,dt);let run=w.shiftKey.held||pointer.touch&&Math.hypot(right,forward)>.86,gait=s.gait=run?(w.x.held?'sprint':w.shiftKey.time>1.1?'run':'jog'):'walk',g=GAITS[gait],v=g.speed*(1-.44*s.leg)*(1-s.get)*(1-.9*s.miss),a=s.yaw,mag=Math.min(1,Math.hypot(right,forward)),speed=stepSpeed(Math.hypot(s.x,s.z),v*mag,dt,gait),old=t.rotation.y,turn=mag>.1?turnToward(old,a+Math.atan2(-right,forward),dt,gait):old
 t.rotation.y=turn;s.x=-sin(turn)*speed;s.z=-cos(turn)*speed;s.skid=!mag&&speed>2
  let X=clamp(p.x+s.x*dt,-7.65,7.65),Z=clamp(p.z+s.z*dt,-94.6,12),Y=floor(Z);if(Y>p.y+.1)Z=p.z;Y=floor(Z);for(let [cx,cz,r,h,b] of Y<1?obstacles:[[6.6,-7,1,2,1],[-6.6,-7,1,2,1],[6.6,3,1,4,1],[-6.6,3,1,4,1]])if(Math.abs(X-cx)<r+.29&&Math.abs(Z-cz)<b+.29&&p.y<Y+h+.88){if(h<.35)Y+=h;else{X=p.x;Z=p.z}}
 if(Math.abs((X-q.x)*dz-(Z-q.z)*dx)<1.37&&Math.abs((X-q.x)*dx+(Z-q.z)*dz)<2.29&&Math.abs(q.y-p.y)<2){X=p.x;Z=p.z}
 if(Y-p.y+.92>.019&&run&&s.ground){s.balance-=dt*.8;s.ribs=Math.max(.25,s.ribs)}s.y-=9.81*dt;p.x=X;p.z=Z;p.y+=dt*s.y;s.ground=p.y<=Y+.92;if(s.ground){if(s.y< -6||s.balance<.08){clear(t);w.up=s.y;w.speed=-s.z;fall(t,s.x);s.down=true;w.phase=3;return true}p.y=Y+.92;s.y=0}
 t.rotation.z=clamp((turn-old)*5,-.24,.24)+s.miss*.25;t.rotation.x=-s.get*.61-(s.skid?-.24:g.leanDeg*.017*speed/g.speed);stand(t,s,dt);if(s.get&&s.ground)p.y-=s.get*.28}
 latch(s,c,s.angle);key(0,s.jack>time.now?'★  FIRST JACK   /   ROADSTER':s.trans|| (s.down?'IMPACT   /   ROLL':s.drive?'ROADSTER    /    '+Math.round(s.v*3.6)+' KM/H    •    W DRIVE   S BRAKE':(s.get?'GETTING UP':s.lock?s.note||'SWING':s.hand?'GUARD ARM':s.leg?'LIMP':s.ribs?'BRACE RIBS':s.skid?'SKID':s.gait.toUpperCase()+' / WASD  SHIFT JOG  +X SPRINT')+'    •    BAL '+Math.round(s.balance*100)),!!s.lock);return true}
