import {radar} from "./radar.js"
import {ward,reset as cleanWard} from "./ward.js"
import {focus} from './focus.js'
import {clearCity} from './tourCity.js'
import {street,hide,sit,latch,handle} from './foot.js'
import {shutter} from "./shutter.js"
import {rise,enter} from "./rise.js"
import {shop} from "./shop.js"
import {mass as massKg,gravity as fieldG,cabin,exit,examine} from './medic.js'
import {garage,take} from './garage.js'
import {league,settle} from './league.js'
import {inputs,bindings,direct} from './director.js'
export {buffers} from './fabric.js'
import {props} from './field.js'
import {contour,gearHit,supports} from './contour.js'
import {panel} from './studio.js'
import {motionSample,tier} from './tour.js'
import {cycles} from './transfer.js'
import {fitRider} from './contact.js'
const baseFit13=fitRider.replace("fn avatarAt(","fn kitAt13(")
import {pose,freezeBike} from './poses.js'
import {mix,cue,fracture} from './crack.js'
import {fall,tumble,release,obstacles} from './anatomy.js'
import {hud} from './pad.js'
import {resetCard,scoreCard,crash,trauma} from './pack.js'
export const schema={clasp:"bool",skinActive:"u8",morph13:"vec4f[18]",thrust:"button",survey:"text",fabric:"u8",gore:"u8",wrecks:"u32",prosthesis:"bool",...inputs,flick:"aim",cheer0:"button",cheer1:"button",cheer2:"button",cheer3:"button",kitData:"text",kitKey:"button",focusKey:'button',softFocus:'bool',holdFocus:'bool',districts:'text',mapBtn:'button',triangle:"button",shutter:"button",frameKit:"text",lead:"text",saga:"text",roster:"text",rain:"bool",riderKey:"button",closet:"text",shopKey:"button",chartStart:"time",chart:"text",airSec:"f32",selection:"u8",inventory:"text",wallet:"u32",garageKey:"button",jack:"button",ownsCoupe:"bool",borrowed:"bool",career:"text",packet:"text",pop:"text",comp:"u32",stars:"u8",orbit:"u8",orbitKey:"button",severity:"text",motionV:"f32",rankKey:"button",items:"text",submit:"u32",sent:"u32",queryId:"u8",queryNo:"u32",asked:"u32",response:"text",personal:"text",standings:"text",rankRoom:"text",prize:"text",bonus:"u32",combo:'text',points:'text',buckets:'text',beams:'u8',peakG:'f32',belt:'bool',high:'bool',beltKey:'button',camKey:'button',gesture:'button',reflex:"text",cause:"text",honors:"u16",paidHonors:"u16",flip:'u8',course:'u8',consoleKey:"button",song:'u8',onTake:'u32',offTake:'u32',energy:'u32',guard:'vec4f',padFace:'vec4f',move:'stick',a:'button',b:'button',x:'button',y:'button',reset:'button',pause:'button',home:'button',help:'button',screen:'u8',mode:'u8',phase:'u8',speed:'f32',height:'f32',up:'f32',rest:'f32',bill:'u32',total:'u32',best:'u32',left:'f32',bones:'u8',sum:'u16',trick:'u8',direct:'bool',styled:'bool',ride:'thing',level:'u16',record:'u16',champion:'bool',peakHit:'u16',goal:'u32',attempt:'u8',done:'bool',won:'bool',hits:'text',surface:'text'}
export const starts={...bindings,thrust:["PadRT","Numpad0"],cheer0:"PadUp",cheer1:"PadRight",cheer2:"PadDown",cheer3:"PadLeft",kitKey:"Slash",holdFocus:true,focusKey:'KeyE',mapBtn:'KeyT',triangle:"PadY",shutter:"KeyO",riderKey:"KeyI",shopKey:"KeyU",garageKey:"KeyV",jack:"KeyJ",orbitKey:"KeyN",rankKey:"KeyK",beltKey:'KeyL',camKey:'KeyC',gesture:'KeyG',consoleKey:'Backquote',a:['Space','PadA'],b:['KeyB','PadB'],x:['KeyX','PadX'],y:['KeyY','PadY'],reset:'KeyR',pause:['KeyP','PadStart'],home:'KeyM',help:'KeyH',left:120,level:1,attempt:1,goal:85000,record:1}
const off=[.16,0,.34,.06,.43,.21,-.19],limits=[17,13,19,23,13.5,14,15],clamp=(x,a,b)=>Math.max(a,Math.min(b,x)),deck=z=>18+clamp(-10-z,0,6)*.3
function equipment(t){let w=t.walk,p=t.at,m=w.mode,rot=t.rotation;if(m===1||w.phase>=2)return;let dy=.9+off[m],at=[1,p.x,p.y-Math.cos(rot.x)*dy,p.z-Math.sin(rot.x)*dy];if(!w.ride){w.ride=spawn({gear:{kind:m,rover:w.orbit===1},at,rotation:[rot.x,0,rot.z],passable:true});let shade=spawn({shadePatch:true,at,passable:true});shade.host=w.ride}else{w.ride.at=at;let lean=0;if(m===4)w.ride.gear.squash=t.pressure||0;if(m===2&&w.phase===0){let g=w.ride.gear;lean=.32*g.sprint*(.07*Math.sin(g.crank)*(1-g.sprint)+.30*Math.sin(g.crank+Math.PI/2)*g.sprint);t.frameLean=lean}let f=m===0&&w.flip?Math.min(1,t.flipTime/.49):0,turn=6.283185*f*f*(3-2*f)
 w.ride.rotation=[rot.x+(m===0&&w.phase===1?.31*Math.sin(Math.min(1,t.airtime/.39)*Math.PI):0),w.flip===2?turn:0,rot.z+lean+(w.flip===1?turn:0)]
 if(f)w.ride.at.y-=.14*Math.sin(Math.PI*f)}}
// Suspension spans the seam so neither axle drives through the takeoff ramp.
function rideDeck(z,mode){let r=[.37,.01,.55,1.28,.04,.17,.3][mode],a=deck(z+r),b=deck(z-r);if(z-r<=-16)b=18+.30*(-10-z+r);return [(a+b)/2,Math.atan2(b-a,2*r)]}
function free(t){let w=t.walk,g=w.ride;if(g){g.ends=time.now+5.8;g.spinRate=1;g.flight=[w.speed*1.06,w.up-.5,(t.at.x>0?-1:1)*3.4];t.loose=g;w.ride=null}}
function cleanup(t){if(t.passenger){destroy(t.passenger);t.passenger=null}t.pullTime=0;t.stole=t.strike=false;if(t.extra?.avatar)destroy(t.extra);t.extra=null;if(t.parked?.gear)destroy(t.parked);t.parked=null;t.walk.borrowed=false;if(t.traffic?.gear)destroy(t.traffic);if(t.carry?.gear)destroy(t.carry);t.carry=null;t.traffic=null;t.passed=false;t.walk.cause='';t.walk.reflex='';if(t.loose?.gear)t.loose.ends=time.now+.001;t.loose=null;if(t.walk.ride){destroy(t.walk.ride);t.walk.ride=null}release(t);pose(t,-1)}
function start(t,screen=1,fresh=true){if(!screen)t.visit=0;cleanWard(t);if(t.focusState)t.focusState.reset=true;let w=t.walk;cleanup(t);w.chart="";w.airSec=0;t.styles=[];t.air=t.highPoint=t.top=t.bailTime=0;w.comp=0;w.pop="";if(fresh)w.stars=0;w.severity="";t.sev=0;t.departed=false;w.prize="";w.bonus=0;resetCard(t);t.strapped=false;t.practice=false;if(screen===1&&w.mode<2){t.sequences??=[-1,-1];t.sequences[w.mode]=w.mode===0?w.onTake++:w.offTake++;t.sportTime=time.now}if(fresh){w.left=120;w.total=w.sum=0;w.attempt=1;w.level=clamp(w.level,1,12);w.record=clamp(Math.max(w.record,w.level),1,12);w.goal=[85000,105000,125000,140000,150000,160000][w.level-1]||160000+2500*(w.level-6)}else w.attempt++;if(w.orbit)w.goal=w.orbit===1?65000:w.orbit===3?78000:90000
 w.flip=0;t.flipTime=t.pushWait=t.kicking=0;t.whiff=false;t.popBuffer=t.caught=0;t.hop=t.spring=t.pressure=t.pump=t.rollDir=t.dive=0;w.guard=[0,0,0,0];w.padFace=[0,0,0,0];w.screen=screen;w.direct=w.styled=w.won=w.done=false;w.energy=w.peakHit=w.phase=w.trick=w.up=w.speed=w.bill=w.bones=w.rest=0;w.height=18;w.hits=w.surface='';t.shake=-1;t.vx=t.buffer=t.airtime=t.bounced=0;t.avatar.grounded=true;t.at=[1,0,18.9+off[w.mode],0];t.rotation=[0,0,0];pose(t,w.mode===6?3:w.mode>=4?w.mode+6:w.mode);equipment(t);if(screen===1)driveSound(w.mode)}
function driveSound(m){if(m===3)cue('boost',.44,.96);else cue(['sole','sole','tap','','spring','hub','hub'][m],.55)}
function switchMode(t){t.walk.selection=0;t.popBuffer=t.kicking=t.pushWait=0;let w=t.walk;if(w.ride){destroy(w.ride);w.ride=null}t.hop=t.spring=t.pressure=t.pump=0;w.mode=(w.mode+1)%7;t.at.y=deck(t.at.z)+.9+off[w.mode];pose(t,w.mode===6?3:w.mode>=4?w.mode+6:w.mode);equipment(t);cue('tap')}
const fx=(p,kind,power)=>spawn({at:[1,...p],ends:time.now+1.1,passable:true,'fx/emit':{kind,power}})
const heavyHit=s=>s==='Rail'||s==='Bumper'||s==='Wall'||s==='Hospital'
function impact(t,d,n,s,speed){let w=t.walk,force=s.speed,angle=clamp(force/(speed+.01),0,1),load=force*(.64+.36*angle)*Math.pow(4*n.im,-.16),now=d.age,point=n.p.map((x,i)=>x-[s.a,s.b,s.c][i]*(n.r-.027))
 if(!w.cause)w.cause='FALL';w.peakHit=Math.max(w.peakHit,Math.round(force*3.6));if(d.first<0){// PHYSICS_REPORT particle KE at first contact. Normalize the rig weights to 75 kg.
 let mass=0,energy=0;for(let node of d.nodes){mass+=1/node.im;energy+=.5*Math.hypot(...(node.incoming||node.v))**2/node.im}w.energy=Math.round(massKg(w)*energy/mass)
 d.first=now;d.slow=.69;cue('smash',.74,.95);haptic(42,.9,.9);fx(point,'dustpuffBurst',.94);fx(point,'sparkBurst',.86);d.echo=now;t.shake=time.now;w.surface=s.surface}
 else if(force>4&&now-d.echo>.145){cue('bounce',Math.min(.68,force*.046),1.2-force*.013);d.echo=now;fx(point,'dustpuffBurst',.5);if(heavyHit(s.surface))fx(point,'sparkBurst',Math.min(.85,force/20));t.shake=time.now-.08;if(force>8&&now-d.first>.32)haptic(21,.47,.61)}
 if(s.surface==='Cross'&&!w.direct&&force>3){w.direct=true;w.bill+=10000;w.total+=10000;w.surface='Cross';cue('target',.52);fx(point,'sparkBurst',1);page.moment('Ten grand on the cross',10,8)}else if(!w.direct&&w.surface!=='Rail'&&s.surface!=='Asphalt'&&force>4)w.surface=s.surface
 if(examine(t,d,n,s)){fracture();if(w.bones===8)page.moment('Eight breaks in one tumble',10,8)}if(!t.practice)w.best=Math.max(w.best,w.total)
}
function tally(t){let w=t.walk;w.chartStart=time.now;w.screen=4;settle(t);w.speed=w.up=0;w.done=t.practice||w.attempt>=3||w.left<=0;w.won=!t.practice&&w.done&&w.total>=w.goal;if(!t.practice){let bits=(w.bones>=8?1:0)|(w.direct?2:0)|(w.won?4:0)|(w.won&&!w.orbit&&w.level===12?8:0);w.honors=w.honors|bits}cue(w.won?'win':w.done?'fail':'receipt');if(w.won&&w.borrowed)w.ownsCoupe=true;if(w.won&&w.orbit){page.moment((w.orbit===1?"Moon landing":w.orbit===3?"Mars":"Zero G")+" • $"+w.total,10,8)}else if(w.won){if(w.level===12)w.champion=true;w.record=Math.min(12,Math.max(w.level+1,w.record));page.moment('Cleared round '+w.level+' with $'+w.total,10,8)}else if(w.done)page.moment('My final hospital bill',10,8);else if(w.styled&&!w.direct)page.moment('Double damages',10,8);page.breather()}
import {thumb} from './thumb.js'
import {kit} from './airKit.js'
export function step(t,dt){let w=t.walk;
 if(w.sent!==w.submit&&w.items&&w.items!=='[]'){let pack=JSON.parse(w.items);for(let line of pack)if([0,1,14,15,16,17,18,19,50,51].includes(line[0]))spawn({entry:{board:'bill'+line[0],value:line[1]},player:t.player});spawn({postBill:{items:w.items,nick:t.player.name},player:t.player});w.sent=w.submit}
 if(w.asked!==w.queryNo){spawn({leaders:{idx:w.queryId},player:t.player});w.asked=w.queryNo}
 if(w.honors!==w.paidHonors){let fresh=w.honors&~w.paidHonors;for(let i=0;i<9;i++)if(fresh&(1<<i))spawn({medal:{name:['eight','target','clear','crown','glass','stack','jack','chair','kick'][i],step:1},player:t.player});w.paidHonors=w.honors}
 if(t.player!==me)return;thumb(t,dt);if(!t.airKit?.open)runStep(t,dt);kit(t,dt*(t.focusState?.scale||1));ward(t);radar(t)}
function runStep(t,dt){let w=t.walk;dt=focus(t,dt);if(!t.entered){t.entered=true;start(t,0);hud(w,dt);panel(w,t);return}
 if(w.orbit===1&&!t.lunar)t.lunar=spawn({rim:true,at:[1,0,0,0],passable:true});else if(w.orbit!==1&&t.lunar){destroy(t.lunar);t.lunar=null}hide();clearCity();if(shutter(t,dt))return;if(rise(t,dt,start,switchMode))return;if(shop(t))return;if(!t.inStory&&street(t,dt,start,cleanup,impact)){if(t.street){garage(t,switchMode);league(t);panel(w,t)}return;}if(t.raceNow){t.raceNow=false;start(t);t.practice=t.freeRide;if(!t.practice){enter(t);hud(w,dt)}return}if(garage(t,switchMode)||league(t))return;let gravity=fieldG(w.orbit);w.motionV=w.phase===3?w.speed:Math.hypot(w.speed,w.up,t.vx||0); if(!w.phase&&w.beltKey.pressed)w.belt=!w.belt;if(w.camKey.pressed)w.high=!w.high;if(panel(w,t)){mix(w,0,t);return;}if(t.jumpTo!=null){let j=t.jumpTo;t.jumpTo=null;start(t);t.practice=true;t.at.z=[0,-13,-26][j];t.at.y=(j===2?23:deck(t.at.z))+.9+off[w.mode];w.speed=j?limits[w.mode]:0;w.phase=j===2?1:0;equipment(t);return}dt=direct(t,dt);if(!dt){mix(w,0,t);return;}let [a,b,x,y,p,h,r,m]=hud(w,dt);a||=t.touch13.jump;b||=t.touch13.bail;x||=t.touch13.run;if(t.touch13.mount&&!w.phase&&w.mode!==3){let old=w.mode;if(old!==1)t.lastMount=old;let next=old===1?t.lastMount??0:1;while(w.mode!==next)switchMode(t)}p=p||w.pause.pressed;h=h||w.help.pressed;r=r||w.reset.pressed;m=m||w.home.pressed;mix(w,dt,t)
 if((h&&w.screen!==4||p&&[1,2].includes(w.screen))&&w.mode===2&&w.phase<2&&w.speed>.25)freezeBike(t,h?w.screen!==3||t.back===2:w.screen!==2);if(m){start(t,0);cue('tap');return}if(r){start(t);return}if(h&&w.screen!==4){if(w.screen===3)w.screen=t.back||0;else{t.back=w.screen;w.screen=3}cue('tap');return}if(w.screen===3)return
 if(p&&(w.screen===1||w.screen===2)){w.screen=3-w.screen;if(w.phase<2&&w.mode!==2)pose(t,w.mode===6?3:w.mode>=4?w.mode+6:w.mode);cue('tap');return}if(w.screen===2)return
 if(w.screen===4){if(a){if(w.won&&!w.orbit&&w.level<12)w.level++;start(t,1,w.done)}return}
 if(w.screen===0){if(b&&w.record>1){w.level=w.level%w.record+1;start(t,0);cue('tap');return}if(y)switchMode(t);if(a||x||w.move.forward>.2){start(t);if(x)w.speed=7}return}
 if(w.mode===1&&!w.phase&&t.at.z>-10){
 if(!t.parked)t.parked=spawn({gear:{kind:3},at:[1,2.32,18,-5],rotation:[0,0,0],passable:true})
 if((w.jack.pressed||t.tapJack)&&Math.hypot(t.at.x-2.32,t.at.z+5)<3.65){let own=take(t);t.stole=!own;w.selection=3;w.borrowed=!own;w.mode=3;t.at=[1,2.32,18.96,-5];t.vx=0;w.speed=8;w.ride=t.parked;t.parked=null;cue('boost');if(!own)page.moment('Borrowed the wrong car',10,8)}
 }else if(t.parked){destroy(t.parked);t.parked=null}t.tapJack=false
 if(!t.extra&&w.phase===2&&w.styled&&w.trick===3){let hit=(w.up+Math.sqrt(w.up*w.up+19.62*Math.max(0,t.at.y-1.8)))/9.81;t.extra=spawn({avatar:{wears:['kit.json']},at:[1,0,1,Math.max(-88,t.at.z-hit*w.speed)],rotation:[0,3.14,0],passable:true})}
 if(!t.passed&&!t.traffic&&w.phase>=1){t.traffic=spawn({gear:{kind:3},at:[1,3.5,0,-94],rotation:[0,Math.PI,0],passable:true})}
 if(t.traffic?.gear){let car=t.traffic;if(!t.passenger)t.passenger=spawn({avatar:{wears:['kit.json']},at:[1,3.5,.96,-94],rotation:[0,3.14,0],size:[.6,1.8,.6],passable:true});sit(t.passenger,car.at,3.14);car.at.z=Math.min(-18,car.at.z+dt*16);car.gear.spin+=dt*42;if(car.at.z>=-18){destroy(car);destroy(t.passenger);t.passenger=null;t.traffic=null;t.passed=true}}
 if(pointer.down&&!t.swipe)t.swipe=[pointer.x,pointer.y,time.now];if(!pointer.down&&t.swipe){let [sx,sy,when]=t.swipe;t.swipe=null;let dx=pointer.x-sx,dy=pointer.y-sy;if(time.now-when<.42&&Math.hypot(dx,dy)>32){if(dy>Math.abs(dx))b=true;else if(!w.phase){if(dy< -25)a=true;else x=true}else if(dx<0)x=true;else y=true}}
 if(w.mode===1&&w.phase<2){if(!t.carry)t.carry=spawn({gear:{kind:0},at:[1,0,0,0],rotation:[0,0,1.57],passable:true});t.carry.at=[1,t.at.x+.4,t.at.y-.04,t.at.z]}else if(t.carry){destroy(t.carry);t.carry=null}
 t.highPoint=Math.max(t.highPoint,t.at.y);if(w.phase<3)t.top=Math.max(t.top,w.motionV);if(w.phase>0&&w.phase<3)t.air+=dt;w.airSec=t.air;if(w.phase>=2)t.bailTime+=dt
 let closed=scoreCard(t,dt)
 let g=t.loose
 if(t.crashTime>0&&g?.gear){t.crashTime-=dt;g.gear.crush=t.crumple*Math.min(1,(.8-t.crashTime)*5);dt*=.42}
 if(g?.gear&&g.flight){let f=g.flight,big=g.gear.kind===3,r=big?2.28:g.gear.kind===2?1.34:g.gear.kind===4?1.46:g.gear.kind===5?1.06:.68
 g.at.z-=dt*f[0];g.at.x+=dt*f[2];g.at.y+=dt*f[1];f[1]-=dt*gravity;g.rotation.z+=dt*(big?1.45:4)*(g.spinRate??1);g.rotation.x+=dt*2*(g.spinRate??1)
 if(g.at.y<r+1.5)for(let i=0;i<props.length;i++){let [x,z,a,h,b,name]=props[i];if(Math.abs(g.at.x-x)>a+r||Math.abs(g.at.z-z)>b+r)continue;let hit=gearHit(g,i,x,z);if(!hit)continue;let [nx,ny,nz,pen]=hit;g.at.x+=pen*nx;g.at.y+=pen*ny;g.at.z+=pen*nz;let v=1.32*Math.min(0,nx*f[2]+ny*f[1]-nz*f[0]);f[2]-=v*nx;f[1]-=v*ny;f[0]+=v*nz;g.rebound=name;g.faceHit=hit}
 if(g.at.y<r+1.65||g.at.z>-16-r||Math.abs(g.at.x)>8-r||g.at.z<-95+r){let contact=supports(g,obstacles.slice(0,7),r)
 if(contact){let [nx,ny,nz,d]=contact;g.at.x+=nx*d;g.at.y+=ny*d;g.at.z+=nz*d;let v=Math.min(0,nx*f[2]+ny*f[1]-nz*f[0]);let k=v*(v< -1.3?1.29:1);f[2]-=k*nx;f[1]-=k*ny;f[0]+=k*nz
 let drag=Math.max(.72,1+v*.05);f[0]*=drag;f[2]*=drag;g.spinRate=(g.spinRate??1)*drag
 if(v< -3&&!(g.clack>time.now)){cue(['pop','sole','tap','smash','spring','hub','hub'][g.gear.kind],.24);g.clack=time.now+.24;fx([g.at.x,g.at.y,g.at.z],'dustpuffBurst',.32)}g.lastContact=contact}}
 let scale=clamp((g.ends-time.now)*3,0,1);if(scale===0){g.ends=time.now+.001;t.loose=null}else if(scale<1)g.size=[scale,scale,scale]}
 if(w.ride?.gear){let a=w.ride.gear;a.spin=(a.spin+dt*w.speed/(w.mode===2?.31:.054))%6.2831853}let q=t.at;w.left=Math.max(0,w.left-dt);w.height=Math.max(0,q.y-.9);if(w.phase===3){
 // A near miss gets a passing rush, never a phantom fracture.
 if(!t.whiff&&t.doll.first<0&&q.y<2.8){for(let [x,z,hw,h,hd,label] of obstacles){if(label!=='Bumper')continue;let gap=Math.hypot(Math.max(0,Math.abs(q.x-x)-hw),Math.max(0,Math.abs(q.z-z)-hd));if(gap>1.12&&gap<1.86){t.whiff=true;cue('rush',.77);break}}}
 if(!t.practice&&w.styled&&w.trick===3&&!(w.honors&256)&&t.doll.first<0){for(let other of near(t,3,'walk','player'))if(other!==t&&other.walk.screen===1){for(let j of [12,14]){let a=t.doll.nodes[j].p,p=other.at;if(Math.hypot(a[0]-p.x,Math.max(0,Math.abs(a[1]-p.y)-.67),a[2]-p.z)<.5){t.strike=true;w.honors|=256;t.kickUntil=time.now+3;cue('smash');fx(a,'sparkBurst',1);page.moment('Bruce Lee • flying judo kick',10,8);break}}}}
 if(w.styled&&w.trick===3&&t.extra&&!t.strike&&!t.practice){let a=t.extra.at;for(let node of t.doll.nodes.slice(11)){if(Math.hypot(node.p[0]-a.x,Math.max(0,Math.abs(node.p[1]-a.y)-.8),node.p[2]-a.z)<.65){t.strike=true;t.strike=true;w.honors|=256;t.kickUntil=time.now+3;t.extra.rotation.x=-1.45;t.extra.at.y=.35;cue('smash');fx(node.p,'sparkBurst',1);page.moment('Bruce Lee • flying judo kick',10,8);break}}}
 if(t.strapped){if(closed)tally(t);return}if(tumble(t,dt,impact)&&(closed||t.doll.age>9))tally(t);return}
 if(y&&!w.phase)switchMode(t);let mode=w.mode,dy=.9+off[mode],steer=w.move.right,brake=w.move.forward<-.38,limit=limits[mode]
 t.vx+=(steer*(w.phase?4.5:7)-t.vx)*Math.min(1,dt*(w.phase?6:11));q.x+=dt*t.vx;if(w.course<7&&q.z> -11&&q.z< -3&&q.y<21)for(let j=0;j<=w.course%3;j++){let dx=Math.abs(q.x)-(4.7-j*.34);if(Math.abs(dx)<.52&&Math.abs(q.z+4+j*3)<.59){q.x+=Math.sign(q.x)*(Math.sign(dx||1)*.53-dx);t.vx*=-.35;w.speed*=.76;cue('hit')}}let edge=mode===3&&w.phase<2?6.80:7.12;if(Math.abs(q.x)>edge){if(!w.phase&&Math.abs(t.vx)>4.9&&w.speed>8){q.x=Math.sign(q.x)*(mode===3?6.84:7.32);w.cause='RAIL CRASH';w.up=1.8;free(t);pose(t,-1);fall(t,t.vx*1.6);w.phase=3;tumble(t,0,impact);return}q.x=Math.sign(q.x)*edge;t.vx*=-.45;if(t.bounced<=time.now&&w.phase===0){cue('bounce',.45);fx([q.x,q.y-.5,q.z],'sparkBurst',.48);t.bounced=time.now+.38}w.speed*=.98}
 if(!w.phase){if(mode===0){
 if(a)t.popBuffer=.16;t.popBuffer=Math.max(0,(t.popBuffer||0)-dt);t.pushWait=Math.max(0,(t.pushWait||0)-dt);t.kicking=Math.max(0,(t.kicking||0)-dt)
 if(!t.pushWait&&(x||w.x.held||w.move.forward>.45)){t.pushWait=.32;t.kicking=.29;w.speed=Math.min(limit,w.speed+4.65);driveSound(0)}
 let slope=q.z< -10?2.8:0
 w.speed=brake?Math.max(4,w.speed-18*dt):Math.min(limit,Math.max(4.6,w.speed+dt*((w.speed<10.7?8.4:0)-.32-.002*w.speed*w.speed-slope)))
 }else if(mode===1&&brake){w.speed=3.3}else{w.speed=brake?Math.max(6,w.speed-28*dt):Math.min(limit,w.speed+18*dt+(x?7:0));if(x)driveSound(mode)}q.z-=dt*w.speed;let ramp=q.z<-10,[floor,tilt]=rideDeck(q.z,mode);t.rotation.x=tilt;t.rotation.z=-t.vx*(mode===3?.001:.008);q.y=floor+dy/Math.cos(tilt);
 if(mode===5){let sway=Math.sin(t.sportTime==null?0:(time.now-t.sportTime)*11.42);t.rotation.z+=.096*sway-.21*steer;t.vx+=sway*dt*3.4}
 if(mode===4){
 if(x)t.pump=1;else t.pump=Math.max(0,t.pump-dt*.39)
 for(let left=dt;left>0;left-=1/180){let h=Math.min(left,1/180);t.spring-=gravity*h;t.hop+=t.spring*h
 if(t.hop<0)t.spring+=(-t.hop*740-t.spring*3)*h
 if(t.hop<-.15||t.hop<-.012&&t.spring>=0){t.spring=2.85+1.02*t.pump;t.hop=0;cue('spring',.57);haptic(12,.2,.24)}}
 t.pressure=Math.min(.15,Math.max(0,-t.hop));q.y+=t.hop;t.rotation.z-=steer*.13
 }
 if(mode===1&&b){w.cause='PARKOUR';cue( Math.abs(steer)>.32?"sole":"rush",.58);t.dive=1;t.rollDir=Math.abs(steer)>.32?Math.sign(steer):0;w.speed=Math.max(w.speed,10.8);w.phase=1;t.airtime=0;w.up=t.rollDir?4.5:3.4;t.buffer=.2}
 else if(q.z<=-16||(a||mode===0&&t.popBuffer>0)&&w.speed>=4){w.phase=1;w.up=mode===4?7.3+1.65*t.pump+Math.max(0,t.spring)*.24:ramp?5.85:4.85;t.pressure=0;if(mode===0){if(!ramp)w.up=3.46;cue('pop',.91);t.popBuffer=0;w.flip=0}else driveSound(mode);t.airtime=0;q.z+=w.speed*dt}if(b&&q.z<-12)t.buffer=.28}
 if(w.phase===2&&w.styled&&w.trick===3&&!t.practice&&!(w.honors&256)){for(let o of near(t,2,'walk','player'))if(o!==t&&o.walk.screen===1&&Math.hypot(o.at.x-q.x,o.at.z-q.z+.48,o.at.y-q.y+.25)<.91){t.strike=true;w.honors|=256;t.kickUntil=time.now+3;cue('smash');fx([q.x,q.y,q.z-.48],'sparkBurst',1);page.moment('Bruce Lee • flying judo kick',10,8);break}}
 if(w.phase===1||w.phase===2){t.airtime+=dt;if(w.orbit&&!t.departed&&(q.z<=-15.9||t.airtime>.7||t.dive)){t.departed=true;w.up=w.orbit===2?-17:w.orbit===1?1.15:2.45;w.speed=Math.min(w.speed,w.orbit===1?11.6:15)}q.y+=dt*(w.up-.5*gravity*dt);w.up-=gravity*dt;if(w.orbit&&q.z< -90)w.speed=0;q.z-=w.speed*dt;if(w.phase===1){if(mode===0){
 if(!w.flip&&(x||y)&&t.airtime>dt){w.flip=x?1:2;t.flipTime=0;cue('tap',.57,1.49)}
 if(w.flip){t.flipTime+=dt;if(t.flipTime>=.49){t.caught=w.flip;w.flip=0;cue('pop',.53);haptic(14,.28,.32)}}}
 t.rotation.x*=Math.exp(-dt*4);if((b||t.buffer>0)&&q.y>3){w.cause=w.cause||'BAIL';t.take=(t.take??(w.level*31+w.mode*7))+1;w.phase=2;if(mode===6&&!t.practice&&!(w.honors&128)){w.honors|=128;t.chairUntil=time.now+3;page.moment('Happy Wheels • airborne',10,8)}w.flip=0;free(t);w.speed*=mode===1?1:.93;w.up+=t.dive?0:.72;cue(mode===3?'bail':'rush',.53);t.airtime=0;t.buffer=0}}
 else{let i=a?0:b?1:x?2:y?3:-1;if(i>=0){t.styles.push(["Spread Eagle","Cannonball","Torpedo","Judo Kick"][i]);w.trick=i;w.styled=true;cue('tap',.76,1+i*.14)}let [pitch,twist,drift]=motionSample(t);t.rotation.x+=(pitch+[-1.22,-2.45,-2.95,-.45][w.trick]-t.rotation.x)*Math.min(1,dt*14);t.rotation.y+=dt*(drift+(w.styled?Math.PI*60/cycles[w.trick]:1.78));t.rotation.z=twist+.23*Math.sin(t.airtime*4)
 if(!w.styled){let u=t.airtime;t.rotation.x+=( (t.dive?-1.68:-.76)-.38*Math.sin(3*u)-t.rotation.x)*Math.min(1,dt*22);t.rotation.y*=Math.exp(-dt*6);t.rotation.z=t.rollDir?Math.min(6.283,u*7.6)*t.rollDir:twist+.42*Math.sin(4*u)+.24*t.vx}}
 if(w.phase===1&&q.z>-16&&q.y<=deck(q.z)+dy&&w.up<0){if(mode===0&&w.flip&&t.flipTime<.38){free(t);pose(t,-1);fall(t,t.vx);w.phase=3;w.flip=0;tumble(t,0,impact);return}
 if(mode===4){t.hop=0;t.spring=w.up}q.y=deck(q.z)+dy;w.flip=0;w.up=0;w.phase=0;cue(['pop','sole','tap','bounce','spring','hub','hub'][mode],.63);t.rotation=[0,0,0]}
 else if(mode===3&&w.phase===1&&q.y<2.25&&w.up< -5&&q.z< -16){
 let eject=exit(t,crash(t));w.cause=eject?'WINDSHIELD':'SEATBELT';free(t);if(t.loose){t.loose.flight=null;t.loose.at=[1,q.x,0,q.z];t.loose.rotation=[0,0,0];t.loose.gear.broken=eject;t.loose.ends=time.now+13}
 if(!eject){w.speed=0;w.up=0;pose(t,-1);fall(t,0);w.phase=3;let d=t.doll;cabin(t,d);d.first=0;d.quiet=1;t.strapped=true;cue('smash');return}t.card.addObjectBreak('Windshield')
 cue('cdn/sfx-heavy-glass-shatter.mp3',.68);fx([q.x,q.y,q.z-.7],'sparkBurst',.7)
 for(let i=0;i<Math.ceil(24*detail*detail);i++){let a=spawn({glass:true,at:[1,q.x,q.y+.32,q.z-.72],rotation:[0,0,i],ends:time.now+.42,passable:true});a.launch=[Math.sin(i*13)*5,Math.cos(i)*4,-w.speed+Math.sin(i)*5]}
 q.z-=.84;w.up=4.8;pose(t,-1);fall(t,t.vx);w.phase=3;let d=t.doll;cabin(t,d);impact(t,d,d.nodes[5],{surface:'Glass',speed:w.speed*.59,a:0,b:0,c:1},w.speed);tumble(t,0,impact);page.moment('Through the windshield',10,8);return}
 else if(((mode===3&&w.phase===1?q.y<2:q.y<6.5)||w.phase===2&&q.z>-16&&q.y<deck(q.z)+1.48)&&w.up<0){free(t);pose(t,-1);fall(t,t.vx);w.phase=3;tumble(t,0,impact);return}}
 t.buffer-=dt;t.avatar.grounded=!w.phase;pose(t,w.phase===2?4+w.trick:mode===0?(w.phase===1?13:t.kicking>0?12:0):mode===6?3:mode>=4?mode+6:mode);equipment(t)
}

export const shader=baseFit13+`fn avatarAt(at: vec3f,k: Thing,rest: vec3f,worn:f32)->vec3f{
 var pos=kitAt13(at,k,rest,worn);if(walk_clasp(k)>.5 && abs(rest.x)>.29 && rest.y>1.){return kitAt13(at,k,rest,worn)*0.+vec3f(at_x(k),at_y(k)+.34,at_z(k));}if(walk_skinActive(k)<.5 || distance(camera.at,at)>24.*max(.5,camera.detail)){return pos;}
 let x=abs(rest.x);let y=rest.y;let side=rest.x>0.;var i=0u;
 if(y<.9){i=select(10u,13u,side)+select(0u,select(1u,2u,y<.16),y<.48);}else if(x>.21){i=select(4u,7u,side)+select(0u,select(1u,2u,x>.67),x>.46);}else if(y<1.48){i=select(3u,select(2u,17u,rest.z>0.),y>1.02);}else if(y<1.62){i=select(1u,16u,y>1.55);}
 let m=walk_morph13(k,i);let z=sin(31.*y+9.*x);let a=(.024*m.y-.043*m.x+.029*m.w*z)*(.6+.4*z)*select(1.,.35,walk_gore(k)>.5);return pos+rotate(vec3f(.012*m.z*z,a*.28,a*sign(rest.z)),k);
}`
