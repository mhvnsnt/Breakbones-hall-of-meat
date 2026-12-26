import {cycles} from './transfer.js'
import {fitRider} from './contact.js'
export const shader=fitRider
import {pose,freezeBike} from './poses.js'
import {mix,cue,fracture} from './crack.js'
import {fall,tumble,release,obstacles} from './anatomy.js'
import {hud} from './pad.js'
export const schema={guard:'vec4f',padFace:'vec4f',move:'stick',a:'button',b:'button',x:'button',y:'button',reset:'button',pause:'button',home:'button',help:'button',screen:'u8',mode:'u8',phase:'u8',speed:'f32',height:'f32',up:'f32',rest:'f32',bill:'u32',total:'u32',best:'u32',left:'f32',bones:'u8',sum:'u16',trick:'u8',direct:'bool',styled:'bool',ride:'thing',level:'u16',record:'u16',champion:'bool',peakHit:'u16',goal:'u32',attempt:'u8',done:'bool',won:'bool',hits:'text',surface:'text'}
export const starts={a:['Space','PadA'],b:['KeyB','PadB'],x:['KeyX','PadX'],y:['KeyY','PadY'],reset:'KeyR',pause:['KeyP','PadStart'],home:'KeyM',help:'KeyH',left:120,level:1,attempt:1,goal:85000,record:1}
const off=[.16,0,.34,.06],limits=[17,13,19,23],clamp=(x,a,b)=>Math.max(a,Math.min(b,x)),deck=z=>18+clamp(-10-z,0,6)*.3
function equipment(t){let w=t.walk,p=t.at,m=w.mode,rot=t.rotation;if(m===1||w.phase>=2)return;let dy=.9+off[m],at=[1,p.x,p.y-Math.cos(rot.x)*dy,p.z-Math.sin(rot.x)*dy];if(!w.ride)w.ride=spawn({gear:{kind:m},at,rotation:[rot.x,0,rot.z],passable:true});else{w.ride.at=at;w.ride.rotation=[rot.x,0,rot.z]}}
// Suspension spans the seam so neither axle drives through the takeoff ramp.
function rideDeck(z,mode){let r=[.37,.01,.55,1.28][mode],a=deck(z+r),b=deck(z-r);if(z-r<=-16)b=18+.30*(-10-z+r);return [(a+b)/2,Math.atan2(b-a,2*r)]}
function free(t){let w=t.walk,g=w.ride;if(g){g.ends=time.now+2.2;g.flight=[w.speed*1.06,w.up-.5,(t.at.x>0?-1:1)*3.4];t.loose=g;w.ride=null}}
function cleanup(t){if(t.loose?.gear)t.loose.ends=time.now+.001;t.loose=null;if(t.walk.ride){destroy(t.walk.ride);t.walk.ride=null}release(t);pose(t,-1)}
function start(t,screen=1,fresh=true){let w=t.walk;cleanup(t);if(fresh){w.left=120;w.total=w.sum=0;w.attempt=1;w.level=clamp(w.level,1,12);w.record=clamp(Math.max(w.record,w.level),1,12);w.goal=[85000,105000,125000,140000,150000,160000][w.level-1]||160000+2500*(w.level-6)}else w.attempt++
 w.guard=[0,0,0,0];w.padFace=[0,0,0,0];w.screen=screen;w.direct=w.styled=w.won=w.done=false;w.peakHit=w.phase=w.trick=w.up=w.speed=w.bill=w.bones=w.rest=0;w.height=18;w.hits=w.surface='';t.shake=-1;t.vx=t.buffer=t.airtime=t.bounced=0;t.avatar.grounded=true;t.at=[1,0,18.9+off[w.mode],0];t.rotation=[0,0,0];pose(t,w.mode);equipment(t);if(screen===1)cue('boost',.42,.86+w.mode*.08)}
function switchMode(t){let w=t.walk;if(w.ride){destroy(w.ride);w.ride=null}w.mode=(w.mode+1)%4;t.at.y=deck(t.at.z)+.9+off[w.mode];pose(t,w.mode);equipment(t);cue('tap')}
const fx=(p,kind,power)=>spawn({at:[1,...p],ends:time.now+1.1,passable:true,'fx/emit':{kind,power}})
const heavyHit=s=>s==='Bumper'||s==='Wall'||s==='Hospital'
function impact(t,d,n,s,speed){let w=t.walk,force=s.speed,angle=clamp(force/(speed+.01),0,1),load=force*(.64+.36*angle)*Math.pow(4*n.im,-.16),now=d.age,point=n.p.map((x,i)=>x-[s.a,s.b,s.c][i]*(n.r-.027))
 w.peakHit=Math.max(w.peakHit,Math.round(force*3.6));if(d.first<0){d.first=now;d.slow=.69;cue('smash',.74,.95);haptic(42,.9,.9);fx(point,'dustpuffBurst',.94);fx(point,'sparkBurst',.86);d.echo=now;t.shake=time.now;w.surface=s.surface}
 else if(force>4&&now-d.echo>.145){cue('bounce',Math.min(.68,force*.046),1.2-force*.013);d.echo=now;fx(point,'dustpuffBurst',.5);if(heavyHit(s.surface))fx(point,'sparkBurst',Math.min(.85,force/20));t.shake=time.now-.08;if(force>8&&now-d.first>.32)haptic(21,.47,.61)}
 if(s.surface==='Cross'&&!w.direct&&force>3){w.direct=true;w.bill+=10000;w.total+=10000;w.surface='Cross';cue('target',.52);fx(point,'sparkBurst',1);page.moment('Ten grand on the cross',10,8)}else if(!w.direct&&s.surface!=='Asphalt'&&force>4)w.surface=s.surface
 if(load>=n.limit&&!d.touched.has(n.name)){let fee=50*Math.round((460+load*62+120/n.im)/50)*(w.styled?2:1);d.touched.add(n.name);d.hits.push([n.name,fee]);w.hits=JSON.stringify(d.hits);w.bones++;w.sum++;w.bill+=fee;w.total+=fee;fracture();if(w.bones===8)page.moment('Eight breaks in one tumble',10,8)}w.best=Math.max(w.best,w.total)
}
function tally(t){let w=t.walk;w.screen=4;w.speed=w.up=0;w.done=w.attempt>=3||w.left<=0;w.won=w.done&&w.total>=w.goal;cue(w.won?'win':w.done?'fail':'receipt');if(w.won){if(w.level===12)w.champion=true;w.record=Math.min(12,Math.max(w.level+1,w.record));page.moment('Cleared round '+w.level+' with $'+w.total,10,8)}else if(w.done)page.moment('My final hospital bill',10,8);else if(w.styled&&!w.direct)page.moment('Double damages',10,8);page.breather()}
export function step(t,dt){if(t.player!==me)return;let w=t.walk;if(!t.entered){t.entered=true;start(t,0);return}
 let [a,b,x,y,p,h,r,m]=hud(w,dt);p=p||w.pause.pressed;h=h||w.help.pressed;r=r||w.reset.pressed;m=m||w.home.pressed;mix(w,dt)
 if((h&&w.screen!==4||p&&[1,2].includes(w.screen))&&w.mode===2&&w.phase<2&&w.speed>.25)freezeBike(t,h?w.screen!==3||t.back===2:w.screen!==2);if(m){start(t,0);cue('tap');return}if(r){start(t);return}if(h&&w.screen!==4){if(w.screen===3)w.screen=t.back||0;else{t.back=w.screen;w.screen=3}cue('tap');return}if(w.screen===3)return
 if(p&&(w.screen===1||w.screen===2)){w.screen=3-w.screen;if(w.phase<2&&w.mode!==2)pose(t,w.mode);cue('tap');return}if(w.screen===2)return
 if(w.screen===4){if(a){if(w.won&&w.level<12)w.level++;start(t,1,w.done)}return}
 if(w.screen===0){if(b&&w.record>1){w.level=w.level%w.record+1;start(t,0);cue('tap');return}if(y)switchMode(t);if(a||x||w.move.forward>.2){start(t);if(x)w.speed=7}return}
 let g=t.loose
 if(g?.gear&&g.flight){let f=g.flight,big=g.gear.kind===3,r=big?2.28:g.gear.kind===2?1.34:.68
 g.at.z-=dt*f[0];g.at.x+=dt*f[2];g.at.y+=dt*f[1];f[1]-=dt*15;g.rotation.z+=dt*(big?1.45:4);g.rotation.x+=dt*2
 let unsafe=Math.abs(g.at.x)>8-r||g.at.z<-95+r||g.at.y<r+(g.at.z>-16?deck(g.at.z):0)||obstacles.some(([x,z,hw,h,hd])=>Math.abs(g.at.x-x)<hw+r&&Math.abs(g.at.z-z)<hd+r&&g.at.y<h+r)
 let scale=unsafe?0:clamp((g.ends-time.now)*3,0,1);if(scale===0){g.ends=time.now+.001;t.loose=null}else if(scale<1)g.size=[scale,scale,scale]}
 let q=t.at;w.left=Math.max(0,w.left-dt);w.height=Math.max(0,q.y-.9);if(w.phase===3){if(tumble(t,dt,impact))tally(t);return}
 if(y&&!w.phase)switchMode(t);let mode=w.mode,dy=.9+off[mode],steer=w.move.right,brake=w.move.forward<-.38,limit=limits[mode]
 t.vx+=(steer*(w.phase?4.5:7)-t.vx)*Math.min(1,dt*(w.phase?6:11));q.x+=dt*t.vx;let edge=mode===3&&w.phase<2?6.80:7.12;if(Math.abs(q.x)>edge){if(!w.phase&&Math.abs(t.vx)>4.9&&w.speed>8){q.x=Math.sign(q.x)*(mode===3?6.84:7.32);w.up=1.8;free(t);pose(t,-1);fall(t,t.vx*1.6);w.phase=3;tumble(t,0,impact);return}q.x=Math.sign(q.x)*edge;t.vx*=-.45;if(t.bounced<=time.now&&w.phase===0){cue('bounce',.45);fx([q.x,q.y-.5,q.z],'sparkBurst',.48);t.bounced=time.now+.38}w.speed*=.98}
 if(!w.phase){w.speed=brake?Math.max(6,w.speed-28*dt):Math.min(limit,w.speed+18*dt+(x?7:0));if(x)cue('boost');q.z-=dt*w.speed;let ramp=q.z<-10,[floor,tilt]=rideDeck(q.z,mode);t.rotation.x=tilt;t.rotation.z=-t.vx*(mode===3?.001:.008);q.y=floor+dy/Math.cos(tilt);if(q.z<=-16||a&&w.speed>=4){w.phase=1;w.up=ramp?7.8:5.8;cue('launch');t.airtime=0;q.z+=w.speed*dt}if(b&&q.z<-12)t.buffer=.28}
 if(w.phase===1||w.phase===2){t.airtime+=dt;w.up-=13*dt;q.y+=dt*w.up;q.z-=w.speed*dt;if(w.phase===1){t.rotation.x*=Math.exp(-dt*4);if((b||t.buffer>0)&&q.y>3){w.phase=2;free(t);w.speed*=.86;w.up+=3;cue('bail');t.airtime=0;t.buffer=0}}
 else{let i=a?0:b?1:x?2:y?3:-1;if(i>=0){w.trick=i;w.styled=true;cue('tap',.76,1+i*.14)}t.rotation.x+=([-1.22,-2.45,-2.95,-.45][w.trick]-t.rotation.x)*Math.min(1,dt*14);t.rotation.y+=dt*(w.styled?Math.PI*60/cycles[w.trick]:1.78);t.rotation.z=.23*Math.sin(t.airtime*4)}
 if(w.phase===1&&q.z>-16&&q.y<=deck(q.z)+dy&&w.up<0){q.y=deck(q.z)+dy;w.up=0;w.phase=0;cue('bounce',.42);t.rotation=[0,0,0]}
 else if((q.y<3.8||w.phase===2&&q.z>-16&&q.y<deck(q.z)+1.48)&&w.up<0){free(t);pose(t,-1);fall(t,t.vx);w.phase=3;tumble(t,0,impact);return}}
 t.buffer-=dt;t.avatar.grounded=!w.phase;pose(t,w.phase===2?4+w.trick:mode);equipment(t)
}
