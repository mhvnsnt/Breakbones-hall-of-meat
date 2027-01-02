import {poseSector} from './partials.js'
export const compass=['up','upRight','right','downRight','down','downLeft','left','upLeft']
import {box} from 'lib/boxes/fit'
import {craft,banner} from './sortie.js'
import {resolveMount,stickAction,tauntInput} from './mobileMount.js'
let pool={}
export function thumb(t,dt){let w=t.walk,s=t.street,h=t.touch13={},m=t.mobile??={};for(let b of Object.values(pool))b.style='display:none';banner();if(pointer.touch)m.touch=true;if(w.screen!==1||s?.menu||t.lensKit||t.lesson)return
let f=s?.flight,air=w.phase===2||w.phase===1,car=s?.drive||!s&&w.mode===3,ride=s?.riding,nearest,label='MOUNT',flight=f&&!f.air&&!f.fire,fast=s&&(ride?Math.hypot(s.x,s.z):s.drive?Math.abs(s.v):0)>2.22
if(s&&!s.rack){s.rack=[0,2,4,5,6].map((kind,i)=>spawn({rackOnly:true,gear:{kind},at:[1,1+i,18,1.6],rotation:[0,0,0],passable:true}));s.jet=craft(0,-4,-7);s.heli=craft(1,4,9);s.rot=craft(2,4,9);s.rot.at.y=20.4;s.rack.push(s.jet,s.heli,s.rot)}
if(s&&!f&&!s.drive&&!ride&&!s.down&&!s.trans){let list=[...s.rack.slice(0,7),s.car,s.taxi].filter(Boolean).map((o,i)=>{let x=o.at.x-t.at.x,z=o.at.z-t.at.z;return {o,id:['skateboard','bmx','pogo','unicycle','wheelchair','plane','helicopter','car','car'][i],name:['BOARD','BMX','POGO','UNI','CHAIR','PLANE','HELI','ROADSTER','TRAFFIC'][i],occupied:i===8||i===7&&s.occupied,bearingDeg:Math.atan2(-x,-z)*57.3,distanceM:Math.hypot(x,z)}}),pick=resolveMount(list,t.rotation.y*57.3);nearest=list.find(q=>q.id===pick.mount&&pick.prompt.endsWith(q.name));if(nearest)label=pick.prompt.toUpperCase()}
if(car||ride||!s)label=fast?'HOLD BAIL':'EXIT '+(car?'CAR':ride?'RIDE':'DECK');if(f)label=f.fire?'ESCAPE':f.canopy?'CUT':f.air?(f.pack?'DEPLOY':'AIR'):f.c.at.y>20?'EJECT':'EXIT';m.label=label
let [x,y,W,H]=canvas.safeArea,d=Math.min(56,H/6.5,W/6),X=x+W-d*.83,Y=y+H-d*.87;m.pos={}
function b(k,l,a,v,u=1){m.pos[k]=[a,v];if(!m.touch)return {};let o=pool[k]??=box('',true);o.text=l;o.style=`position:absolute;z-index:9900;left:${a-d*u/2}px;top:${v-d*u/2}px;width:${d*u}px;height:${d*u}px;display:grid;place-items:center;text-align:center;border-radius:50%;font:italic 900 ${d*.19}px Arial;color:${o.press.held?'black':'white'};background:${o.press.held?'#ecff39':'#101324db'};border:2px solid ${k==='bail'?'#ff5035':'#dfff44'};`;return o.press}
h.jump=b('jump',f?.canopy?'FLARE':flight?'GEAR':car?'BRAKE':ride?'HOP':'JUMP',X-d*1.28,Y).pressed;h.run=b('run',f?.canopy?'DIVE':flight||car?'GAS':ride?'PUSH':'RUN',X-d*1.28,Y-d*1.12).held;h.bail=b('bail',car?'TOP':air?'FLAIL':'BAIL',X,Y-d*1.4,72/56).pressed;h.focus=b('focus','FOCUS',X,Y-d*2.68).held
let mount=b('mount',label,X,Y,72/56);m.hold=mount.held?(m.hold||0)+dt:0;if(!mount.held)m.fired=false;h.mount=mount.pressed&&!fast;if(fast&&m.hold>=.25&&!m.fired){m.fired=true;if(car)h.side=true;else h.bail=true}
if(s&&b('menu','MENU',X-1.23*d,Y-2.29*d).pressed)h.home=true
if(s&&!car&&!f){if(b('fight','HIT',X-2.45*d,Y).pressed)m.fight=!m.fight;if(m.fight)for(let i=0;i<4;i++)if(b('act'+i,['FIST','BOARD','KICK','GRAB'][i],X-d*2.55,Y-d*(1.1+i*1.06)).pressed){h.hit=i+1;m.fight=false}}
let A=x+d*1.5,B=y+H*(W>H?.495:.42),T=b('taunt','TAUNT',A,B);if(T.held){m.timer=(m.timer||0)+dt;if(m.timer>=.22){let dx=pointer.x-A,dy=pointer.y-B;m.dir=Math.hypot(dx,dy)>18?Math.abs(dx)>Math.abs(dy)?dx>0?1:3:dy>0?2:0:null;for(let i=0;i<4;i++)b('rad'+i,(i===m.dir?'★ ':'')+'↑→↓←'[i],A+[0,1,0,-1][i]*d,B+[-1,0,1,0][i]*d,.87)}}else if(m.timer){let z=tauntInput({holdMs:m.timer*1000,swipe:['up','right','down','left'][m.dir],lastTaunt:m.last??0});if(z.fire!=null){m.last=z.via==='tap-last'?z.fire:m.dir;m.until=time.now+1.3}m.timer=0;m.dir=null}
if(m.until>time.now)h.cheer=m.last
if(air){let a=w.move.right,b=w.move.forward,z=stickAction('airborne',Math.atan2(b,a)*57.3,Math.hypot(a,b));m.direction=poseSector(a,-b,m.direction);if(m.direction)h.slot=compass.indexOf(m.direction);if(h.bail){m.until=0;h.slot=h.cheer=null}}
if(!s&&pointer.down&&pointer.x>canvas.width*.38)m.yaw=(m.yaw||0)-pointer.dx*.005
if(!s)return
if(w.prosthesis){if(!s.limb){s.limb=craft(4,0,0);s.rack.push(s.limb)}s.limb.at=[1,t.at.x+.19,t.at.y-.58,t.at.z]}
if(!f&&!car&&!s.down&&!s.trans){if((h.mount||w.triangle.pressed||w.fps.pressed)&&!ride&&nearest?.o.hangar){let c=nearest.o;s.flight={just:true,name:nearest.name,c,rot:c===s.heli?s.rot:null,speed:0,dy:0,yaw:0,cost:0};h.mount=false;return}
if(h.mount&&ride){s.riding=null;h.mount=false}else if(h.mount&&nearest?.o.gear?.kind!==3){s.riding=nearest?.o;h.mount=false}
if(h.bail){s.riding=null;w.phase=2;w.up=6;s.flight={name:'DIVE',air:true,speed:4,cost:0};h.bail=false}}
if(s.riding){s.riding.at=[1,t.at.x,t.at.y-.92,t.at.z];s.riding.rotation.y=t.rotation.y;s.riding.gear.spin+=dt*10}}
