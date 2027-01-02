import {X as gx,Z as gz,cell,surface,road} from './grid.js'
import {atlas} from './atlas.js'
import {colors} from './borough.js'
import {box} from 'lib/boxes/fit'
import {dress} from './shop.js'
import {cue} from './crack.js'
const names=['PIT ROW','TIDAL DOME','THE FOUNDRY'],tasks=['Hop out of the pit • SPACE','Sprint through the dome • SHIFT + X + S','Drive a car into the ring • F then S or turn'],kits=['PODIUM 13','SURF CLUB','FOUNDRY'],ui=[]
let used=0
function button(x,y,w,h,title,color='#14142bea',lit=false,size=15){let b=ui[used++]??=box('',true);b.text=title;b.style=`position:absolute;left:${x}%;top:${y}%;width:${w}%;height:${h}%;background:linear-gradient(124deg,${color},${color} 79%,#ffffff16);color:${lit?'#11152b':'white'};font:italic 950 clamp(10px,${size/11}vw,22px) Arial;white-space:pre-line;text-align:center;display:grid;place-items:center;border-radius:10px;box-shadow:0 5px 12px #12112c44;border-left:5px solid ${lit?'#fff':'#f85'};z-index:7400;&:hover{filter:brightness(1.25);transform:translateY(-2px)}`;return b.press.pressed}
export function clearCity(){used=0;for(let b of ui)b.style='display:none'}
export function city(t,s){let w=t.walk;if(!s.blocks){s.blocks=Array.from({length:8},(_,id)=>id).map((_,id)=>spawn({borough:{id},at:[1,gx(id+1),18,gz(id+1)],passable:true}));s.blocks.push(spawn({bridges:true,at:[1,0,18,0],passable:true}));s.pick=0;s.kit=0;s.tab=0;s.track=0;s.aid=true}
 let p=t.at,key=t.book?.i||0,all=JSON.parse(w.districts||'{}'),a=all[key]??={level:0,points:0},i=s.track,z=gz(i+1),d=Math.hypot(p.x-gx(i+1),z-p.z),c=colors[i];if(w.pause.pressed||w.mapBtn.pressed)s.menu=!s.menu
 if(!s.menu&&button(2,2,18,6,'◈  CITY   /   P'))s.menu=true
 atlas(t,s,a,()=>w.districts=JSON.stringify(all),button);if(s.menu){let k=s.pick;button(3,11,32,10,'13   /   CITY TOUR',colors[k],true,21);['◈    MISSIONS','✦    KIT ROOM','⚙    OPTIONS','↳    RESUME'].forEach((v,j)=>{if(button(3,23+9*j,32,8,v,j===s.tab?colors[k]:undefined,j===s.tab)){if(j===3)s.menu=false;else s.tab=j}})
 if(!s.tab){for(let j=0;j<3;j++)if(button(3,62+j*9,32,8,(a.level>j?'✓ ':a.level<j?'🔒 ':'◆ ')+names[j],colors[j],true))s.pick=j
 if(button(38,65,53,10,names[k]+'   /   $'+(k+1)*2500+'\n'+tasks[k]+'\n'+(a.level>=k?'TRACK ROUTE →':'FINISH '+names[k-1]),colors[k],true)&&a.level>=k){s.track=k;s.finish=false;s.job=false;s.menu=false}}
 else if(s.tab===1){for(let j=0;j<3;j++)if(button(3,62+j*9,32,8,kits[j],colors[j],true)){s.kit=j;s.look=null}
 if(!s.look){let j=s.kit;s.look={...t.locker.e,outfit:j,shirt:j===1?'shirt-02':'',pants:j?'pants-01':'',jersey:'',deck:j?'deck-01':''};dress(t,s.look);s.preview??=spawn({gear:{kind:0},at:[1,p.x,p.y,p.z],rotation:[0,0,1.56],passable:true});s.preview.gear.art=j?4:0;s.preview.at=[1,p.x+.63,p.y-.26,p.z]}
 if(button(40,82,47,9,'✓   EQUIP   /   '+kits[s.kit],colors[s.kit],true)){Object.assign(t.locker.e,s.look);w.closet=JSON.stringify(t.locker);if(t.book){t.book.list[key].e=t.locker.e;w.roster=JSON.stringify(t.book)}s.menu=false}}
 else if(s.tab===2){if(button(41,11,46,9,w.holdFocus?'FOCUS • HOLD':'FOCUS • TOGGLE'))w.holdFocus=!w.holdFocus;if(button(41,22,46,9,w.softFocus?'SLOW • 60%':'SLOW • 32%'))w.softFocus=!w.softFocus;if(button(41,33,46,10,'NAVIGATION   /   '+(s.aid?'ON':'OFF')))s.aid=!s.aid;if(button(41,45,46,10,'PAVEMENT   /   '+(w.rain?'RAIN':'DRY')))w.rain=!w.rain;if(button(41,57,46,10,'TRAIN   /   '+a.points+' PT • +10% SPRINT',c,true)&&a.points){a.points--;a.power=(a.power||0)+1;w.districts=JSON.stringify(all)}}}
 if(s.look&&(!s.menu||s.tab!==1)){destroy(s.preview);s.preview=null;s.look=null;dress(t,t.locker.e)}if(s.menu)return true
 s.power=a.power||0;if(!s.finish&&!s.job&&d<2.1&&a.level>=i){s.job=true;cue('target')}
 if(s.job&&(!i&&s.y>1||i===1&&Math.hypot(s.x,s.z)>6||i===2&&d<2.2&&s.drive)){s.job=false;let first=a.level===i;if(first){a.level++;a.points++;w.wallet+=(i+1)*2500;w.districts=JSON.stringify(all)}s.win=time.now+4;s.reward=(first?'+$'+(i+1)*2500+'   /   +1 TRAINING POINT':'REPLAY CLEAR')+'   •   '+names[i];cue('win');page.moment(names[i]+' • street tour',6,4);s.track=Math.min(2,a.level);if(i===2)s.finish=true}
 if(s.finish)s.job=false
 if(t.airKit?.lock&&t.airKit.gate)button(54,68,39,7,'IK SOLVE   /   MED '+t.airKit.gate.median.toFixed(1)+'   MAX '+t.airKit.gate.worst.toFixed(1)+' mm');if(s.ik&&s.jacking)button(55,19,36,9,`WRIST ${s.ik.handMedianMm} / ${s.ik.handWorstMm} mm\nANKLE ${s.ik.footWorstMm} • SLIP ${s.ik.slideMm} mm`);if(s.aid&&(!s.receipt||s.receipt<time.now))button(2,11,35,10,s.win>time.now?s.reward:s.finish?'★   CITY TOUR COMPLETE':s.job?tasks[i]:names[i]+'   /   '+Math.round(d)+' M   '+(p.z<z?'↓ S  SOUTH':'↑ W  NORTH')+'\n'+(i===2?'BRING THE ROADSTER':'REACH THE NEON RING'),c,true,13)
 let score=(s.throwCost||0),combo=1+(a.level*.1);if(score||s.job||s.win>time.now)button(55,11,36,6,'$'+score+' INJURY   × '+combo.toFixed(1)+' TOUR   = '+Math.round(score*combo)+' STYLE')
 return false}
