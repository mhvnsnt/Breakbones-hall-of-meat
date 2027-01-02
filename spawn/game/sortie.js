import {planeStep} from './partials.js'
import {lost,reset} from "./ward.js"
import {AIRCRAFT,aircraftCrash,blastOutcome,severOutcome} from './mobileMount.js'
import {fall,tumble,release} from './anatomy.js'
import {examine} from './medic.js'
import {rankThrow} from './league.js'
import {sound} from 'lib/sound'
import {box} from 'lib/boxes/fit'
import {pose} from './poses.js'
let panel=box('',true)
export function banner(l='',receipt=false){panel.text=l;panel.style=l?`position:absolute;z-index:10004;left:13%;width:74%;top:${receipt?26:9}%;padding:12px 4px;background:#11152afa;border-bottom:4px solid #ff5326;color:#edff41;text-align:center;font:italic 900 ${receipt?16:12}px/1.55 Arial;white-space:pre-line`:'display:none'}
export function craft(type,x,z){return spawn({hangar:{type},at:[1,x,18,z],rotation:[0,0,0],passable:true})}
function bill(t,f,b,part){if(f.sent)return;f.sent=true;let w=t.walk,loss=part?severOutcome(part):null,totaled=!b.ranked||loss&&!loss.ranked,n=totaled?0:(b.billDollars||0)+(loss?.billDollars||0)+(f.patient?.bill||0)+f.cost
if(n)rankThrow(t,n,'City / '+f.name+' • '+b.name,68);if(totaled)w.wrecks++;if(loss&&part!=='head'&&n)w.prosthesis=true
f.result=totaled?'TOTALED   //   '+f.name+'\n'+b.name+'\nNO RANKED BILL   •   ×'+w.wrecks:'BANNON   /   TRAUMA INVOICE\n'+b.name+'   +$'+b.billDollars+'\nCrash   $'+f.cost+'   /   Landing   $'+(f.patient?.bill||0)+(part==='head'?'\nHEAD-OFF • BILL KEPT':loss?'\n'+part+' loss   $'+loss.billDollars+' • PROSTHETIC':'')+'\nRANKED   $'+n;f.amount=n;sound('cdn/sfx-bell.mp3');page.moment(totaled?'Totaled in Trauma Row':'Survived • $'+n,8,4)}
export function sortie(t,s,dt){banner();let w=t.walk,p=t.at,h=t.touch13,f=s.flight
if(!f)return false;if(f.just){f.just=false;return true}
let c=f.c,q=c?.at,k=f.name==='HELI',a=w.move.forward,r=w.move.right,push=w.thrust.held||h.run||w.shiftKey.held,go=w.triangle.pressed||h.mount||w.fps.pressed,j=h.jump||w.a.pressed,bail=h.bail||w.b.pressed,deck=z=>z< -16?0:18
if(f.result){banner(f.result+'\n↳   BACK TO ROW',true);if(panel.press.pressed||w.a.pressed||w.reset.pressed){reset(t);if(c&&!f.car){c.at=[1,k?4:-4,18,k?9:-7];c.rotation=[0,0,0]}s.flight=null;s.yaw=0;t.at=[1,0,18.92,2];w.phase=0;banner()}return true}
if(f.down){let d=t.doll,done=tumble(t,dt,(o,D,n,H)=>{if(D.first<0)D.first=D.age;examine(t,D,n,H)});if(done||d.age>3||d.first>=0&&d.age-d.first>1.6){release(t);t.patient=null;w.phase=w.up=w.speed=0;t.rotation=[0,0,0];s.get=.6;s.down=false;if(f.b)bill(t,f,f.b,f.part);else s.flight=null}return true}
function fling(v,up){f.down=true;f.patient=t.patient={orbit:0,phase:3,speed:v,up,rest:0,bones:0,sum:0,peakG:0,peakHit:0,bill:0,total:0};t.sev=0;w.phase=3;fall(t,0)}
if(f.fire!=null){f.fire-=dt;let D=Math.hypot(p.x-q.x,p.z-q.z);banner('FUEL FIRE   /   '+Math.max(0,f.fire).toFixed(1)+'s    •    '+D.toFixed(1)+' m   /   '+(f.out?'RUN':'EXIT NOW'))
if(f.fire<=0){let b=f.b=blastOutcome({distanceM:D,yieldKg:f.car?8:60,confined:!f.out,shielded:p.z>q.z+3&&Math.abs(p.x-q.x)<1});b.name='T'+b.tier+' '+b.name.toUpperCase()+' • '+b.psi+' PSI';sound('cdn/sfx-explosion.mp3');spawn({at:[1,q.x,q.y+1,q.z],color:[.8,.2,45], 'fx/emit':{fire:12,smoke:7,out:7,lasts:1},ends:time.now+1});if(!b.ranked){lost(t,null,true);bill(t,f,b,null);return true}if(b.tier===3)f.part=b.psi>=45?'head':p.x<q.x?'arm':'leg';if(f.part)lost(t,f.part,false);fling(b.throwMs*.6,b.throwMs*.76);return true}
if(!f.out&&(go||bail)){f.out=true;p.x+=2;s.yaw=0}if(f.out){p.x+=r*dt*(push?7:3);p.z-=a*dt*(push?7:3);pose(t,1)}return true}
if(f.air){let H=p.y-deck(p.z)-.92;if(f.pack&&!f.canopy&&H>=60&&(go||j)){f.canopy=craft(3,p.x,p.z);s.rack.push(f.canopy)}else if(f.canopy&&go){f.canopy.at.y=-50;f.canopy=null;f.pack=false}
w.up=f.canopy?j?-2:push?-11:-5.5:Math.max(-53,w.up-dt*9.81);p.y+=dt*w.up;p.x+=dt*r*3;p.z-=dt*(f.canopy?4:f.speed);if(f.canopy)f.canopy.at=[1,p.x,p.y,p.z];banner((f.canopy?'CHUTE':f.pack?'DEPLOY ≥60 M':'FREEFALL')+'   /   '+Math.round(H)+' M');if(H<=0){if(f.canopy)f.canopy.at.y=-50;fling(f.canopy?2:f.speed,w.up)}return true}
let H=q.y-deck(q.z);if(H<-.1){q.y=deck(q.z);f.cost=85000;ignite(f);return true}if(j||w.gesture.pressed)f.gear=!f.gear;f.speed=k?Math.min(AIRCRAFT.helicopter.cruiseKmh/3.6,Math.max(0,f.speed+dt*(push?19:-4))):planeStep({speed:f.speed,gearDown:!f.gear,altitude:H,heading:f.yaw},{throttle:push||a>.25?1:a<-.25?-.18:0,pitch:a,roll:r,yaw:r},dt).speed;let v=f.speed
if(H>=8)f.reached=true;let stall=!k&&H>2&&v<28;f.dy=!k&&H>0&&a<-.3&&v>12?-3:!k&&H>.01&&!push&&a<=.25&&!stall?-2:(push||!k&&a>.25)&&(k||v>=28)?22+a*8:H>.01?Math.max(-43,Math.min(0,f.dy)-dt*(a<-.4?20:10)):0
q.y+=f.dy*dt;f.roll=(f.roll||0)+(r-(f.roll||0))*Math.min(1,dt*5);f.yaw-=dt*f.roll;s.yaw=f.yaw;q.x-=Math.sin(f.yaw)*v*dt;q.z-=Math.cos(f.yaw)*v*dt;if(q.z< -76||q.z>206||Math.abs(q.x)>145){f.yaw=Math.atan2(q.x,q.z);q.z=Math.min(206,Math.max(-76,q.z));q.x=Math.max(-145,Math.min(145,q.x))}c.rotation=[f.dy*.009,f.yaw,-f.roll*.54];if(f.rot){f.rot.at=[1,q.x,q.y+2.4,q.z];f.rot.rotation.y+=dt*21}t.at=[1,q.x,q.y+1,q.z];t.rotation.y=f.yaw;pose(t,3);banner(f.name+'  /  '+Math.round(H)+' M   •   '+Math.round(v*3.6)+' KM/H   •   GEAR '+(f.gear?'UP':'DOWN')+'   •   '+f.dy.toFixed(1)+' M/S\n'+(stall?'STALL • GAS NOW':f.rescue&&f.landed?'RESCUE COMPLETE • EXIT':f.landed?'LANDED • F EXIT': 'G GEAR • W / SHIFT ↑    S ↓    TURN ◀ ▶    B EJECT'))
if(!k&&q.y<=deck(q.z)+.05&&f.dy<0&&f.dy>=-5&&!f.gear&&Math.abs(f.roll)<.4){q.y=deck(q.z);f.speed=f.dy=0;f.landed=true;if(f.reached&&!f.rescue){f.rescue=true;page.moment("Air rescue • safe touchdown",10,5)}return true}if(push)f.landed=false
if(!k&&q.z<28)for(let i=0;i<4;i++)for(let l=0;l<9;l++)if(Math.abs(Math.abs(q.x)-(32+24*i+Math.sin(l*31)*4))<9&&Math.abs(q.z-(20-l*22-i*4))<8&&q.y<14+i*8+(i*23+l*37+(q.x>0?34:0))%39){f.cost=120000;ignite(f);return true}
if(go||bail){if(go&&!bail&&H<1&&v<2){s.flight=null;t.at.x+=2;return true}c.at.x+=9;f.air=f.pack=true;w.phase=2;w.up=k?2:7;f.speed=6;pose(t,4);return true}
if(!k&&q.y<=deck(q.z)&&f.dy<0&&f.gear){q.y=deck(q.z);f.cost=85000;ignite(f);return true}if(q.y<=deck(q.z)&&f.dy<0){q.y=deck(q.z);let speed=Math.hypot(v,f.dy),o=aircraftCrash({type:k?'helicopter':'plane',impactKmh:speed*3.6,angleDeg:Math.atan2(-f.dy,v)*57.3,fuelPct:90});f.cost=Math.round(o.severity*120000)||0;if(!o.billCounts)bill(t,f,{name:'NOSE IN',ranked:false});else if(o.escapeWindowS)ignite(f);else{f.dy=0;f.speed=0}}return true}
export function ignite(f){f.fire=f.name==='PLANE'?6:5;let p=f.c.at;spawn({at:[1,p.x,p.y+1,p.z],'fx/emit':{fire:3,smoke:3,lasts:1},ends:time.now+f.fire});sound('cdn/sfx-hit.mp3')}
