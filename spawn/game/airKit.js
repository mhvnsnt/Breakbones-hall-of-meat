import {poseSector} from './partials.js'
import {compass} from './thumb.js'
import {holdRail} from "./contactRig.js"
import {stripHud} from './pad.js'
import {motion,play,stop,pose} from 'lib/motion'
import {PERSON} from 'lib/avatar/motion'
import {box} from 'lib/boxes/fit'
import {cue} from './crack.js'
// Targets relative to hips in decimetres. Out, up, forward. Negative out crosses centre.
const A={wing:[8,4,0],high:[6,9,0],up:[2,11,0],down:[2,-1,0],back:[3,0,-5],punch:[2,5,6],hook:[5,5,4],grab:[2,0,4],face:[1,7,2],hip:[2,1,1],flex:[5,8,1],cross:[-2,4,2],low:[6,0,0],reach:[3,2,5],belt:[.5,2,2],ear:[3,6,0],nose:[1,-1,3],tail:[3,-1,-2]},L={line:[1,-8,0],split:[5,-6,0],wide:[7,-4,0],kick:[1,0,8],fold:[1,-2,2],heel:[2,-4,-5],knee:[2,-1,0],step:[2,-7,3],side:[6,1,3],trail:[1,-7,-4],curl:[2,-3,-2],seat:[2,-4,5]}
const rows=`Spread Eagle|wing wing split split -1.2
Superman|up back line heel -1.48
Cannonball|grab grab fold fold -.8
Judo Roll|face cross knee curl -.6 .65
Stick|down down line line 0
Skydiver Arch|hook hook heel heel -1.4
Back Layout|up up line line 1.55
Front Layout|up up line line -1.55
Star|high high wide wide 0
Pike|reach reach kick kick .25
Seated Fall|low low seat seat 0
Reclined Lounge|ear ear kick knee 1
Fetal Tuck|face face fold fold .35 1.3
Windmill|wing wing step trail 0
Panic Flail|high hook heel step -.2
Calm Freefall|low low line line -.85
Indy|grab wing fold seat -.42
Melon|high tail curl fold -.32 .4
Nose Grab|nose back seat knee -.55
Tail Grab|wing tail fold curl .3
Method|tail high heel heel -.8 .9
Rocket Air|nose nose fold kick .5
Tweak|back hook side fold 0 -.7
Board Off|high low wide knee .37
Japan Air|face tail heel knee -.8 -.55
Christ Air|wing wing kick trail .62
Clothesline|wing back step trail -.28
Lariat|back wing trail knee -.5 .4
Dropkick|back back kick kick .88
Flying Elbow|face high knee line .5 .9
Leg Drop|up low kick curl .18
Spear|reach reach trail heel -1.28
Crossbody|high low split line -.48 1.53
Moonsault|up ear curl curl .7
Suplex Arch|hook hook split split 1.25
Knee Strike|cross back knee trail -.25
Flex|flex flex line line 0
Point & Laugh|punch belt line line 0
Bow|belt back line line 0
Shrug|hook hook line line 0
Title Belt|belt belt line line 0
Crowd Call|wing wing line line 0
Finger Guns|punch punch line line 0
Slow Clap|cross cross line line 0
Beckon|hook hip line line 0
Shuffle|low high line line 0
Victory V|high high line line 0
Facepalm|face down line line 0
Thumbs Down|reach hip line line 0
Salute|ear back line line 0
Heart Beat|cross down line line 0
Listen Up|ear wing line line 0`.split('\n').map(x=>{let [name,s]=x.split('|');return {name,k:s.split(' ')}})
import {POSES,TAUNTS,ikTargets,airReaction,airDragAccel} from './posesTaunts.js'
// two arm lanes, two leg lanes, trunk pitch (tenths), optional rotation axis
const shapes=`ggff-6 wwss-12 ddll-30 wbkt3 ubll-15 wbst-3 bwtf-4y bbkk9 fhfl5 hhff-13
uecc6x uuff-5X whcc-12y ggff-12X wwll12 bbff12 ulkc2 ffkl-3 rrtt-13 bwst-11
wlss-4z wwkk-3 ggss-24x fhfc-6 ggff-29 ccSS2 phlt-2 ccff-31 fhkk7 hbSf4
hhff-8 bgkf1 ggtt-7 bbcc10 hhcc7 cclt-2 chfs-3 hgkk3z cgkf6 fgff-5 hcsk5 gbkf-3
hhss-14 ffcc-12 bbll-11 ddll-31 llSS0 wwss14 ddss0 wbll-8 wwtt-12 lltt-14
wwll-14y hhff5x ggcc-4X wlst-8z hhcc0 rrss-11 wwss-16 rrff-6 ccff-8
gwfS-4 hafc-3 ahhh-8 waSc-4 wafc2 nbfk-6 cgfS-4 facf-8 ggsf-5 agcf-3 ngSk-6 ghfc-5 wahk-5 wwkt-2 nwht-5 wwkt6 nnfk5 awfh-5 gwsK2
fhss-1 cbll0 wwll0 hhll0 hhss2 uull-30 ggkk-5 rrkk3 ggff-3 wwll-16 bbtt-17 rrll4 llWW1 wwkt0 uhkh2 hhkh0 bgkf1 wwWW1 hwkW0 ccWK2`.split(/\s+/)
const gestures='pd hd pp pb hi rr uu ii FF Fi pi Ff ci uh wb hh pi cc ib eb ef fr ii gi bg fd ew nd wg hh lh ph rr ba pw hh ff cc ii fc'.split(' ')
const arms={w:'wing',h:'high',u:'up',b:'back',g:'grab',r:'reach',f:'face',e:'ear',p:'punch',c:'cross',a:'tail',n:'nose',d:'down',l:'low',i:'hip',F:'flex'},legs={l:'line',s:'split',k:'kick',K:'knee',S:'seat',t:'trail',f:'fold',c:'curl',h:'heel',W:'wide'}
for(let [i,m] of [...POSES,...TAUNTS].entries()){let code=i<100?shapes[i]:gestures[i-100]+'ll0', [a,b,c,d]=code;rows.push({name:m.name,k:[arms[a],arms[b],legs[c],legs[d],parseInt(code.slice(4))/10],axis:code.slice(-1),m})}

const clips=rows.map(({k,m,axis},i)=>motion(PERSON,'airKit'+i,m?.duration||1.45,(p,t)=>{
 let a=t*6.283185,b=Math.sin(a),c=Math.cos(a),ta=i>=36&&i<52||i>=152,spin=i===3?-a:i===33||axis==="x"?a:axis==="X"?-a:0
 p.turn('root',+k[4]+spin,i===27||axis==="y"||i===186?a:0,axis==="z"?1.35:+(k[5]||0));p.turn('hips',0,0,0);p.move('hips',0,i===45?-.06*b*b:0,0)
 p.turn('spine',i===38||i===170?-.55+.46*c:[2,3,12].includes(i)?-.65:i===37?-.18+.13*b:-.08,i===27?.55*b:i===45?.4*b:0,i===45?.34*c:i===37?.16:0);p.turn('neck',i===47?-.42:.08,0,0)
 for(let j=0;j<2;j++){
 let d=j?1:-1,n=j?'right':'left',[x,y,z]=A[k[j]],[u,v,w]=L[k[j+2]]
 if(i===13){x=4;y=4+5*b*d;z=5*c*d}if(i===14){y+=2*b*d;z+=3*c*d;v+=1.5*b*d}if(i===43){x=2+2*c;y=5;z=4}if(i===44&&!j){z+=2*c;y+=2*b}if(i===45){y+=3*b*d;z=3*c*d}if(i===39)y+=1.4*b;if(i===42)y+=Math.max(0,b);if(i===50&&!j)x+=c
 if(m&&!ta){let base=ikTargets(m.id),H=base[j?'handR':'handL'],F=base[j?'footR':'footL'],q=i<60?.37:.13;x+=(Math.abs(H[2])*10-x)*q;y+=(10*H[1]-y)*q;z+=(10*H[0]-z)*q;u+=(Math.abs(F[2])*10-u)*q;v+=(10*F[1]-v)*q;w+=(10*F[0]-w)*q}
 if(i>=152){let g=i-152;if([1,4,5,12,14,21,27,28,29,31,39].includes(g)){x+=2*c;y+=2*b*d;z+=b*2}if([10,11,20,23,24,26,30,33,35].includes(g))y+=1.5*b;if(g===17||g===22||g===36){x=.6+(g===17?2*(1+c):0);y=g===36?5:4;z=3}if(g===32)p.turn('root',-1.45+.35*b,0,0);if(g===30||g===33)p.turn('hips',0,.45*b,.22*c)}
 p.ik(n+'Hand',x*d/18,(y+.18*b*d)/18,-z/18);p.pole(n+'Hand',d*.32,i===29?.45:-.08,.13);p.turn(n+'Hand',i===48?-1.3:i===42?.6:0,0,0)
 p.ik(n+'Foot',u*d/18,ta?-.455:v/18,-w/18);p.pole(n+'Foot',.18*d,-.15,-.55)
 }
},{loop:true,keys:20}))
const core=[52,56,55,59,53,61,54,57],taunt=[152,160,153,155]
const isTaunt=i=>i>=152||i>=36&&i<52
let ui=[],keys=['1','2','3','4','5','6','7','8'],banks=['SKY','STRIKE','BOARD','SHOW','FALL','HYPE','EXTRA'],defaults=[0,26,16,36,8,44,24].map((a,j)=>Array.from({length:8},(_,k)=>j===6?[24,25,34,35,3,12,13,14][k]:a+k))
export function kit(t,dt){let w=t.walk,s=t.street,h=t.airKit??={id:-1,age:0,score:0,miss:0},u=h.store??=w.kitData?JSON.parse(w.kitData):{bank:0,hold:false,slots:defaults.map(a=>a.slice())},r=0
 for(let b of ui)b.style='display:none'
 function btn(label,x,y,width,height,hot=false){let o=ui[r++]??=box('',true);o.text=label;o.style=`position:absolute;left:${x}%;top:${y}%;width:${width}%;height:${height}%;display:grid;place-items:center;text-align:center;background:${hot?'#efff39':'#131524ed'};color:${hot?'#111123':'white'};border-radius:5px;border-bottom:2px solid #ff572e;font:italic 900 clamp(9px,1vw,16px) Arial;z-index:9100;&:hover{background:#f45728}`;return o.press}
 let menu=w.screen===0||w.screen===2,live=w.screen===1&&!s?.menu&&!t.lensKit&&!t.lesson&&t.rec!==2&&!t.consoleFocus,air=live&&(w.phase===1||w.phase===2)&&(!s||s.flight?.air),ground=live&&!w.phase&&(!s||!s.drive&&!s.down&&!s.attack&&!s.trans&&!s.pair),save=()=>w.kitData=JSON.stringify(u)
 if(!menu)h.open=false
 if(h.open){let bg=ui[r++]??=box('',true);stripHud();bg.text='';bg.style='position:absolute;inset:0;z-index:9098;background:linear-gradient(90deg,#090b1d 50%,transparent 65%,transparent 82%,#090b1d 84%)'}
 if(menu&&(w.kitKey.pressed||btn(h.open?'CLOSE ×':'/  POSE KIT',canvas.width<canvas.height?3:39,93,21,5).pressed)){h.open=!h.open;h.pick=0;h.page=0}
 if(menu&&w.screen===0)h.score=0
 u.pad??=taunt.slice();if(!u.core){u.core=core.slice();u.slots.push(u.core);u.bank=7}if(!banks[7])banks.push('COMPASS')
 let id=h.id
 if(!air&&!ground)id=-1
 if(h.open||live){if(t.touch13?.cycle||w.num9.pressed||btn('9   '+banks[u.bank]+'  ›',3,h.open?13:28,15,5,true).pressed){u.bank=(u.bank+1)%8;save();id=-1;cue('tap')}
 if(h.open){btn('BANNON    /    SELECT SLOT → PICK MOVE     •     9 NEXT SET',19,13,51,7);if(btn(u.hold?'HOLD':'TOGGLE',71,13,21,7).pressed){u.hold=!u.hold;save()}
 if(btn('‹',5,33,7,6).pressed)h.page=(h.page+14)%15;if(btn('›',42,33,7,6).pressed)h.page=(h.page+1)%15
 for(let j=0;j<13;j++){let i=h.page*13+j;if(!rows[i])continue;let list=h.pick>=8?u.pad:u.slots[u.bank],slot=h.pick%8;if(btn(rows[i].name,5+j%2*23,41+Math.floor(j/2)*7,22,6,h.preview===i).pressed){h.preview=i;if(!list.includes(i)&&(h.pick<8||isTaunt(i))){list[slot]=i;save();cue('tap')}}}}
 for(let j=0;j<8;j++){let i=u.slots[u.bank][j],b=h.open?btn(keys[j]+'  '+rows[i].name,4+j%4*12,20+Math.floor(j/4)*6,11,5,h.pick===j):btn(keys[j],19+j*4,28,3.7,5,id===i),key=w['num'+keys[j]]
 if(h.open){if(key.pressed||b.pressed){h.pick=j;h.preview=i}continue}
 if(key.pressed)h["early"+j]=time.now+.22;if(air&&key.held&&u.bank===7&&(key.pressed||time.now<h["early"+j]||h.age<.12||id<0))id=i;else if((air||ground&&isTaunt(i))&&(u.hold?key.held||b.held:key.pressed||b.pressed))id=u.hold?i:id===i?-1:i
 else if(u.hold&&id===i&&!key.held&&!b.held)id=-1
 }
 }
 let stick=w.flick;stick.locked=false
 let x=stick.turn,y=stick.tilt;stick.turn=stick.tilt=0
 let forced=air&&t.touch13?.slot!=null?u.slots[u.bank][t.touch13.slot]:-1
 h.direction=air&&!pointer.dx&&!pointer.dy?poseSector(-x*16,-y*16,h.direction):null;if(h.direction)forced=u.slots[u.bank][compass.indexOf(h.direction)]
 for(let j=0;j<4;j++){if(h.open&&btn(['↑','→','↓','←'][j]+' '+rows[u.pad[j]].name,51+j*12,81,12,6,h.pick===8+j).pressed){h.pick=8+j;h.preview=u.pad[j]}if((ground||air)&&(t.touch13?.cheer===j||w['cheer'+j].held))forced=u.pad[j]}
 if(air&&u.bank===7&&w.num1.held)forced=u.slots[7][0];if(forced>=0&&forced!==h.pending){h.pending=forced;h.since=time.now}if(forced<0)h.pending=-1;else if(time.now-h.since<.055)forced=h.forced?h.id:-1;if(forced>=0)id=forced;else if(h.forced)id=-1;h.forced=forced>=0
 if(ground&&!isTaunt(id)||air&&id>=152&&!rows[id].m.contexts.includes('air'))id=-1
 if(h.open){stripHud();let i=h.preview??u.slots[u.bank][0];btn('PAGE '+(h.page+1)+' / 15',13,33,28,6);btn(rows[i].name+'   /   '+(isTaunt(i)?'TAUNT':'AIR'),55,72,39,6,true);if(!h.model)h.model=spawn({at:[1,0,0,0],rotation:[0,0,0],avatar:{person:me.person,wears:['kit.json']},size:[.6,1.8,.6],passable:true});if(h.show!==i){if(h.show!=null)stop(h.model,clips[h.show],.18);play(h.model,clips[i],{fade:.18});h.show=i}}
 else if(h.model){destroy(h.model);h.model=null;h.show=null}
 if(!air){h.peak=0;h.spring=false;h.hit=false}else {h.peak=Math.max(h.peak||0,t.at.y);let m=rows[id]?.m
 if(m?.dragArea&&w.up<0)w.up+=dt*airDragAccel(m.id,w.up)
 if(id===52&&!h.spring&&w.up< -4&&t.at.y<10){w.up+=3.8;h.spring=true;h.response="SPRING";cue('bounce')}
 if(id===55&&!h.hit)for(let o of near(t,2)){if(o!==t&&o!==w.ride&&(o.avatar||o.gear)&&Math.hypot(t.at.x-o.at.x,t.at.y-o.at.y,t.at.z-.65-o.at.z)<1.25){h.hit=true;t.shake=time.now;cue('smash');h.score=Math.min(1500,h.score+80);break}}
 if(id<0&&w.phase===2&&!w.styled){let reaction=airReaction({fallM:h.peak-t.at.y,vy:w.up,nearGrab:Math.abs(t.at.x)>6.5||!!t.traffic&&Math.hypot(t.at.z-t.traffic.at.z,t.at.y-t.traffic.at.y)<2});for(let side of ['left','right'])pose(t,side+'UpperArm',reaction==='HighFall'?Math.sin(time.now*12)*(side==='left'?1:-1)*2:reaction==='Grab'?1.5:.8,0,0,.7);h.free=reaction}}
 
 if(id!==h.id){if(h.id>=0&&w.phase!==3)pose(t,"chest",0,0,0,0);if(h.id>=0)stop(t,clips[h.id],w.phase===3?0:.2);if(id>=0){play(t,clips[id],{fade:.2});cue('tap')}h.id=id;h.age=0;h.response=''}
 if(id>=0){h.age+=dt;let speed=Math.min(1,Math.hypot(w.up,w.speed)/24),strike=id>=26&&id<36||id>=57&&id<94||id===55
 if(air&&strike&&h.age>.34&&!h.response){let dist=9;for(let o of near(t,2,'avatar'))if(o!==t)dist=Math.min(dist,Math.hypot(o.at.x-t.at.x,o.at.y-t.at.y,o.at.z-t.at.z));h.response=dist<1.05?'GUARD':dist<1.8?'FLINCH':'WHIFF';if(dist>=1.8){h.miss++;cue('cdn/sfx-whoosh.mp3')}}
 let a=Math.max(0,Math.min(1,(h.age-.34)/.63)),wave=Math.sin(a*3.14),miss=h.response==='WHIFF'
 for(let side of ['left','right'])for(let limb of ['UpperArm','LowerArm','UpperLeg','LowerLeg','Foot','Hand'])pose(t,side+limb,0,0,0,0)
 for(let n of ['hips','spine','chest','neck','head'])pose(t,n,0,0,0,0)
 pose(t,'chest',wave*(miss?-.52:.45),miss?wave*(.65+speed):0,.17*speed*Math.sin(h.age*14),air?.85:0)
 if(air&&wave>0){for(let side of ['left','right'])pose(t,side+'UpperArm',miss?Math.sin(a*8)*1.6:-1.6,0,(side==='left'?1:-1)*.7,wave*.85)}
 if(air)h.score=Math.min(1500,h.score+dt*(rows[id].m?.stylePerSec|| (strike?210:125)))
 btn(rows[id].name+'   '+(h.response||'')+'   /   STYLE '+Math.floor(h.score),52,28,35,5)
 }else if(live)btn('1–8   '+(h.free&&air?h.free:ground?'SHOW / HYPE FOR TAUNTS':'AIR POSES')+'   •   / KIT AT PAUSE',52,28,35,5)
 holdRail(t,h,id,dt);if(t.mobile?.touch&&live)for(let o of ui)o.style="display:none";return !!h.open
}
