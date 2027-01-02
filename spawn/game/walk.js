import {inputs,bindings,direct} from './director.js'
export {buffers} from './fabric.js'
import {props} from './field.js'
import {contour,gearHit,supports} from './contour.js'
import {panel} from './studio.js'
import {motionSample,tier} from './tour.js'
import {cycles} from './transfer.js'
import {fitRider} from './contact.js'
export const shader=fitRider
import {pose,freezeBike} from './poses.js'
import {mix,cue,fracture} from './crack.js'
import {fall,tumble,release,obstacles} from './anatomy.js'
import {hud} from './pad.js'
export const schema={...inputs,flip:'u8',course:'u8',consoleKey:"button",song:'u8',onTake:'u32',offTake:'u32',energy:'u32',guard:'vec4f',padFace:'vec4f',move:'stick',a:'button',b:'button',x:'button',y:'button',reset:'button',pause:'button',home:'button',help:'button',screen:'u8',mode:'u8',phase:'u8',speed:'f32',height:'f32',up:'f32',rest:'f32',bill:'u32',total:'u32',best:'u32',left:'f32',bones:'u8',sum:'u16',trick:'u8',direct:'bool',styled:'bool',ride:'thing',level:'u16',record:'u16',champion:'bool',peakHit:'u16',goal:'u32',attempt:'u8',done:'bool',won:'bool',hits:'text',surface:'text'}
export const starts={...bindings,consoleKey:'Backquote',a:['Space','PadA'],b:['KeyB','PadB'],x:['KeyX','PadX'],y:['KeyY','PadY'],reset:'KeyR',pause:['KeyP','PadStart'],home:'KeyM',help:'KeyH',left:120,level:1,attempt:1,goal:85000,record:1}
const off=[.16,0,.34,.06,.43,.21],limits=[17,13,19,23,13.5,14],clamp=(x,a,b)=>Math.max(a,Math.min(b,x)),deck=z=>18+clamp(-10-z,0,6)*.3
function equipment(t){let w=t.walk,p=t.at,m=w.mode,rot=t.rotation;if(m===1||w.phase>=2)return;let dy=.9+off[m],at=[1,p.x,p.y-Math.cos(rot.x)*dy,p.z-Math.sin(rot.x)*dy];if(!w.ride){w.ride=spawn({gear:{kind:m},at,rotation:[rot.x,0,rot.z],passable:true});let shade=spawn({shadePatch:true,at,passable:true});shade.host=w.ride}else{w.ride.at=at;let lean=0;if(m===4)w.ride.gear.squash=t.pressure||0;if(m===2&&w.phase===0){let g=w.ride.gear;lean=.32*g.sprint*(.07*Math.sin(g.crank)*(1-g.sprint)+.30*Math.sin(g.crank+Math.PI/2)*g.sprint);t.frameLean=lean}let f=m===0&&w.flip?Math.min(1,t.flipTime/.49):0,turn=6.283185*f*f*(3-2*f)
 w.ride.rotation=[rot.x+(m===0&&w.phase===1?.31*Math.sin(Math.min(1,t.airtime/.39)*Math.PI):0),w.flip===2?turn:0,rot.z+lean+(w.flip===1?turn:0)]
 if(f)w.ride.at.y-=.14*Math.sin(Math.PI*f)}}
// Suspension spans the seam so neither axle drives through the takeoff ramp.
function rideDeck(z,mode){let r=[.37,.01,.55,1.28,.04,.17][mode],a=deck(z+r),b=deck(z-r);if(z-r<=-16)b=18+.30*(-10-z+r);return [(a+b)/2,Math.atan2(b-a,2*r)]}
function free(t){let w=t.walk,g=w.ride;if(g){g.ends=time.now+5.8;g.spinRate=1;g.flight=[w.speed*1.06,w.up-.5,(t.at.x>0?-1:1)*3.4];t.loose=g;w.ride=null}}
function cleanup(t){if(t.loose?.gear)t.loose.ends=time.now+.001;t.loose=null;if(t.walk.ride){destroy(t.walk.ride);t.walk.ride=null}release(t);pose(t,-1)}
function start(t,screen=1,fresh=true){let w=t.walk;cleanup(t);t.practice=false;if(screen===1&&w.mode<2){t.sequences??=[-1,-1];t.sequences[w.mode]=w.mode===0?w.onTake++:w.offTake++;t.sportTime=time.now}if(fresh){w.left=120;w.total=w.sum=0;w.attempt=1;w.level=clamp(w.level,1,12);w.record=clamp(Math.max(w.record,w.level),1,12);w.goal=[85000,105000,125000,140000,150000,160000][w.level-1]||160000+2500*(w.level-6)}else w.attempt++
 w.flip=0;t.flipTime=t.pushWait=t.kicking=0;t.whiff=false;t.popBuffer=t.caught=0;t.hop=t.spring=t.pressure=t.pump=t.rollDir=t.dive=0;w.guard=[0,0,0,0];w.padFace=[0,0,0,0];w.screen=screen;w.direct=w.styled=w.won=w.done=false;w.energy=w.peakHit=w.phase=w.trick=w.up=w.speed=w.bill=w.bones=w.rest=0;w.height=18;w.hits=w.surface='';t.shake=-1;t.vx=t.buffer=t.airtime=t.bounced=0;t.avatar.grounded=true;t.at=[1,0,18.9+off[w.mode],0];t.rotation=[0,0,0];pose(t,w.mode>=4?w.mode+6:w.mode);equipment(t);if(screen===1)driveSound(w.mode)}
function driveSound(m){if(m===3)cue('boost',.44,.96);else cue(['sole','sole','tap','','spring','hub'][m],.55)}
function switchMode(t){t.popBuffer=t.kicking=t.pushWait=0;let w=t.walk;if(w.ride){destroy(w.ride);w.ride=null}t.hop=t.spring=t.pressure=t.pump=0;w.mode=(w.mode+1)%6;t.at.y=deck(t.at.z)+.9+off[w.mode];pose(t,w.mode>=4?w.mode+6:w.mode);equipment(t);cue('tap')}
const fx=(p,kind,power)=>spawn({at:[1,...p],ends:time.now+1.1,passable:true,'fx/emit':{kind,power}})
const heavyHit=s=>s==='Rail'||s==='Bumper'||s==='Wall'||s==='Hospital'
function impact(t,d,n,s,speed){let w=t.walk,force=s.speed,angle=clamp(force/(speed+.01),0,1),load=force*(.64+.36*angle)*Math.pow(4*n.im,-.16),now=d.age,point=n.p.map((x,i)=>x-[s.a,s.b,s.c][i]*(n.r-.027))
 w.peakHit=Math.max(w.peakHit,Math.round(force*3.6));if(d.first<0){// PHYSICS_REPORT particle KE at first contact. Normalize the rig weights to 75 kg.
 let mass=0,energy=0;for(let node of d.nodes){mass+=1/node.im;energy+=.5*Math.hypot(...(node.incoming||node.v))**2/node.im}w.energy=Math.round(75*energy/mass)
 d.first=now;d.slow=.69;cue('smash',.74,.95);haptic(42,.9,.9);fx(point,'dustpuffBurst',.94);fx(point,'sparkBurst',.86);d.echo=now;t.shake=time.now;w.surface=s.surface}
 else if(force>4&&now-d.echo>.145){cue('bounce',Math.min(.68,force*.046),1.2-force*.013);d.echo=now;fx(point,'dustpuffBurst',.5);if(heavyHit(s.surface))fx(point,'sparkBurst',Math.min(.85,force/20));t.shake=time.now-.08;if(force>8&&now-d.first>.32)haptic(21,.47,.61)}
 if(s.surface==='Cross'&&!w.direct&&force>3){w.direct=true;w.bill+=10000;w.total+=10000;w.surface='Cross';cue('target',.52);fx(point,'sparkBurst',1);page.moment('Ten grand on the cross',10,8)}else if(!w.direct&&w.surface!=='Rail'&&s.surface!=='Asphalt'&&force>4)w.surface=s.surface
 if(load>=n.limit&&!d.touched.has(n.name)){let fee=50*Math.round((460+tier(n.name,load)+load*62+120/n.im)/50)*(w.styled?2:1);d.touched.add(n.name);d.hits.push([n.name,fee]);w.hits=JSON.stringify(d.hits);w.bones++;w.sum++;w.bill+=fee;w.total+=fee;fracture();if(w.bones===8)page.moment('Eight breaks in one tumble',10,8)}if(!t.practice)w.best=Math.max(w.best,w.total)
}
function tally(t){let w=t.walk;w.screen=4;w.speed=w.up=0;w.done=t.practice||w.attempt>=3||w.left<=0;w.won=!t.practice&&w.done&&w.total>=w.goal;cue(w.won?'win':w.done?'fail':'receipt');if(w.won){if(w.level===12)w.champion=true;w.record=Math.min(12,Math.max(w.level+1,w.record));page.moment('Cleared round '+w.level+' with $'+w.total,10,8)}else if(w.done)page.moment('My final hospital bill',10,8);else if(w.styled&&!w.direct)page.moment('Double damages',10,8);page.breather()}
export function step(t,dt){if(t.player!==me)return;let w=t.walk;if(!t.entered){t.entered=true;start(t,0);return}
 if(panel(w,t)){mix(w,0,t);return;}if(t.jumpTo!=null){let j=t.jumpTo;t.jumpTo=null;start(t);t.practice=true;t.at.z=[0,-13,-26][j];t.at.y=(j===2?23:deck(t.at.z))+.9+off[w.mode];w.speed=j?limits[w.mode]:0;w.phase=j===2?1:0;equipment(t);return}dt=direct(t,dt);if(!dt){mix(w,0,t);return;}let [a,b,x,y,p,h,r,m]=hud(w,dt);p=p||w.pause.pressed;h=h||w.help.pressed;r=r||w.reset.pressed;m=m||w.home.pressed;mix(w,dt,t)
 if((h&&w.screen!==4||p&&[1,2].includes(w.screen))&&w.mode===2&&w.phase<2&&w.speed>.25)freezeBike(t,h?w.screen!==3||t.back===2:w.screen!==2);if(m){start(t,0);cue('tap');return}if(r){start(t);return}if(h&&w.screen!==4){if(w.screen===3)w.screen=t.back||0;else{t.back=w.screen;w.screen=3}cue('tap');return}if(w.screen===3)return
 if(p&&(w.screen===1||w.screen===2)){w.screen=3-w.screen;if(w.phase<2&&w.mode!==2)pose(t,w.mode>=4?w.mode+6:w.mode);cue('tap');return}if(w.screen===2)return
 if(w.screen===4){if(a){if(w.won&&w.level<12)w.level++;start(t,1,w.done)}return}
 if(w.screen===0){if(b&&w.record>1){w.level=w.level%w.record+1;start(t,0);cue('tap');return}if(y)switchMode(t);if(a||x||w.move.forward>.2){start(t);if(x)w.speed=7}return}
 let g=t.loose
 if(g?.gear&&g.flight){let f=g.flight,big=g.gear.kind===3,r=big?2.28:g.gear.kind===2?1.34:g.gear.kind===4?1.46:g.gear.kind===5?1.06:.68
 g.at.z-=dt*f[0];g.at.x+=dt*f[2];g.at.y+=dt*f[1];f[1]-=dt*9.81;g.rotation.z+=dt*(big?1.45:4)*(g.spinRate??1);g.rotation.x+=dt*2*(g.spinRate??1)
 if(g.at.y<r+1.5)for(let i=0;i<props.length;i++){let [x,z,a,h,b,name]=props[i];if(Math.abs(g.at.x-x)>a+r||Math.abs(g.at.z-z)>b+r)continue;let hit=gearHit(g,i,x,z);if(!hit)continue;let [nx,ny,nz,pen]=hit;g.at.x+=pen*nx;g.at.y+=pen*ny;g.at.z+=pen*nz;let v=1.32*Math.min(0,nx*f[2]+ny*f[1]-nz*f[0]);f[2]-=v*nx;f[1]-=v*ny;f[0]+=v*nz;g.rebound=name;g.faceHit=hit}
 if(g.at.y<r+1.65||g.at.z>-16-r||Math.abs(g.at.x)>8-r||g.at.z<-95+r){let contact=supports(g,obstacles.slice(0,7),r)
 if(contact){let [nx,ny,nz,d]=contact;g.at.x+=nx*d;g.at.y+=ny*d;g.at.z+=nz*d;let v=Math.min(0,nx*f[2]+ny*f[1]-nz*f[0]);let k=v*(v< -1.3?1.29:1);f[2]-=k*nx;f[1]-=k*ny;f[0]+=k*nz
 let drag=Math.max(.72,1+v*.05);f[0]*=drag;f[2]*=drag;g.spinRate=(g.spinRate??1)*drag
 if(v< -3&&!(g.clack>time.now)){cue(['pop','sole','tap','smash','spring','hub'][g.gear.kind],.24);g.clack=time.now+.24;fx([g.at.x,g.at.y,g.at.z],'dustpuffBurst',.32)}g.lastContact=contact}}
 let scale=clamp((g.ends-time.now)*3,0,1);if(scale===0){g.ends=time.now+.001;t.loose=null}else if(scale<1)g.size=[scale,scale,scale]}
 if(w.ride?.gear){let a=w.ride.gear;a.spin=(a.spin+dt*w.speed/(w.mode===2?.31:.054))%6.2831853}let q=t.at;w.left=Math.max(0,w.left-dt);w.height=Math.max(0,q.y-.9);if(w.phase===3){
 // A near miss gets a passing rush, never a phantom fracture.
 if(!t.whiff&&t.doll.first<0&&q.y<2.8){for(let [x,z,hw,h,hd,label] of obstacles){if(label!=='Bumper')continue;let gap=Math.hypot(Math.max(0,Math.abs(q.x-x)-hw),Math.max(0,Math.abs(q.z-z)-hd));if(gap>1.12&&gap<1.86){t.whiff=true;cue('rush',.77);break}}}
 if(tumble(t,dt,impact))tally(t);return}
 if(y&&!w.phase)switchMode(t);let mode=w.mode,dy=.9+off[mode],steer=w.move.right,brake=w.move.forward<-.38,limit=limits[mode]
 t.vx+=(steer*(w.phase?4.5:7)-t.vx)*Math.min(1,dt*(w.phase?6:11));q.x+=dt*t.vx;let edge=mode===3&&w.phase<2?6.80:7.12;if(Math.abs(q.x)>edge){if(!w.phase&&Math.abs(t.vx)>4.9&&w.speed>8){q.x=Math.sign(q.x)*(mode===3?6.84:7.32);w.up=1.8;free(t);pose(t,-1);fall(t,t.vx*1.6);w.phase=3;tumble(t,0,impact);return}q.x=Math.sign(q.x)*edge;t.vx*=-.45;if(t.bounced<=time.now&&w.phase===0){cue('bounce',.45);fx([q.x,q.y-.5,q.z],'sparkBurst',.48);t.bounced=time.now+.38}w.speed*=.98}
 if(!w.phase){if(mode===0){
 if(a)t.popBuffer=.16;t.popBuffer=Math.max(0,(t.popBuffer||0)-dt);t.pushWait=Math.max(0,(t.pushWait||0)-dt);t.kicking=Math.max(0,(t.kicking||0)-dt)
 if(!t.pushWait&&(x||w.x.held||w.move.forward>.45)){t.pushWait=.32;t.kicking=.29;w.speed=Math.min(limit,w.speed+4.65);driveSound(0)}
 let slope=q.z< -10?2.8:0
 w.speed=brake?Math.max(4,w.speed-18*dt):Math.min(limit,Math.max(4.6,w.speed+dt*((w.speed<10.7?8.4:0)-.32-.002*w.speed*w.speed-slope)))
 }else{w.speed=brake?Math.max(6,w.speed-28*dt):Math.min(limit,w.speed+18*dt+(x?7:0));if(x)driveSound(mode)}q.z-=dt*w.speed;let ramp=q.z<-10,[floor,tilt]=rideDeck(q.z,mode);t.rotation.x=tilt;t.rotation.z=-t.vx*(mode===3?.001:.008);q.y=floor+dy/Math.cos(tilt);
 if(mode===5){let sway=Math.sin(t.sportTime==null?0:(time.now-t.sportTime)*11.42);t.rotation.z+=.096*sway-.21*steer;t.vx+=sway*dt*3.4}
 if(mode===4){
 if(x)t.pump=1;else t.pump=Math.max(0,t.pump-dt*.39)
 for(let left=dt;left>0;left-=1/180){let h=Math.min(left,1/180);t.spring-=9.81*h;t.hop+=t.spring*h
 if(t.hop<0)t.spring+=(-t.hop*740-t.spring*3)*h
 if(t.hop<-.15||t.hop<-.012&&t.spring>=0){t.spring=2.85+1.02*t.pump;t.hop=0;cue('spring',.57);haptic(12,.2,.24)}}
 t.pressure=Math.min(.15,Math.max(0,-t.hop));q.y+=t.hop;t.rotation.z-=steer*.13
 }
 if(mode===1&&b){cue( Math.abs(steer)>.32?"sole":"rush",.58);t.dive=1;t.rollDir=Math.abs(steer)>.32?Math.sign(steer):0;w.speed=Math.max(w.speed,10.8);w.phase=1;t.airtime=0;w.up=t.rollDir?4.5:3.4;t.buffer=.2}
 else if(q.z<=-16||(a||mode===0&&t.popBuffer>0)&&w.speed>=4){w.phase=1;w.up=mode===4?7.3+1.65*t.pump+Math.max(0,t.spring)*.24:ramp?5.85:4.85;t.pressure=0;if(mode===0){if(!ramp)w.up=3.46;cue('pop',.91);t.popBuffer=0;w.flip=0}else driveSound(mode);t.airtime=0;q.z+=w.speed*dt}if(b&&q.z<-12)t.buffer=.28}
 if(w.phase===1||w.phase===2){t.airtime+=dt;q.y+=dt*(w.up-4.905*dt);w.up-=9.81*dt;q.z-=w.speed*dt;if(w.phase===1){if(mode===0){
 if(!w.flip&&(x||y)&&t.airtime>dt){w.flip=x?1:2;t.flipTime=0;cue('tap',.57,1.49)}
 if(w.flip){t.flipTime+=dt;if(t.flipTime>=.49){t.caught=w.flip;w.flip=0;cue('pop',.53);haptic(14,.28,.32)}}}
 t.rotation.x*=Math.exp(-dt*4);if((b||t.buffer>0)&&q.y>3){t.take=(t.take??(w.level*31+w.mode*7))+1;w.phase=2;w.flip=0;free(t);w.speed*=mode===1?1:.93;w.up+=t.dive?0:.72;cue(mode===3?'bail':'rush',.53);t.airtime=0;t.buffer=0}}
 else{let i=a?0:b?1:x?2:y?3:-1;if(i>=0){w.trick=i;w.styled=true;cue('tap',.76,1+i*.14)}let [pitch,twist,drift]=motionSample(t);t.rotation.x+=(pitch+[-1.22,-2.45,-2.95,-.45][w.trick]-t.rotation.x)*Math.min(1,dt*14);t.rotation.y+=dt*(drift+(w.styled?Math.PI*60/cycles[w.trick]:1.78));t.rotation.z=twist+.23*Math.sin(t.airtime*4)
 if(!w.styled){let u=t.airtime;t.rotation.x+=( (t.dive?-1.68:-.76)-.38*Math.sin(3*u)-t.rotation.x)*Math.min(1,dt*22);t.rotation.y*=Math.exp(-dt*6);t.rotation.z=t.rollDir?Math.min(6.283,u*7.6)*t.rollDir:twist+.42*Math.sin(4*u)+.24*t.vx}}
 if(w.phase===1&&q.z>-16&&q.y<=deck(q.z)+dy&&w.up<0){if(mode===0&&w.flip&&t.flipTime<.38){free(t);pose(t,-1);fall(t,t.vx);w.phase=3;w.flip=0;tumble(t,0,impact);return}
 if(mode===4){t.hop=0;t.spring=w.up}q.y=deck(q.z)+dy;w.flip=0;w.up=0;w.phase=0;cue(['pop','sole','tap','bounce','spring','hub'][mode],.63);t.rotation=[0,0,0]}
 else if((q.y<6.5||w.phase===2&&q.z>-16&&q.y<deck(q.z)+1.48)&&w.up<0){free(t);pose(t,-1);fall(t,t.vx);w.phase=3;tumble(t,0,impact);return}}
 t.buffer-=dt;t.avatar.grounded=!w.phase;pose(t,w.phase===2?4+w.trick:mode===0?(w.phase===1?13:t.kicking>0?12:0):mode>=4?mode+6:mode);equipment(t)
}
