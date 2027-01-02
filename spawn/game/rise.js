import {setLine,crossings,clearLine} from './spots.js'
import {chapter2Progress,sponsorChoice} from './nextWave.js'
import {paired,clear as clearBody,spar,fight,stand,swing} from './foot.js'
import {train,xp,sky} from "./growth.js"
import {hud} from "./pad.js"
import {CHAPTERS,createStory,completeMission,addBill,applyChoice,payDebt,advanceChapter,resolveEnding} from './story.js'
import {box} from 'lib/boxes/fit'
import {cue} from './crack.js'
let pool=[],used=0,K='#131223',Y='#eaff28',B='#70f6ea',R='#d83420',W='#fff8ea'
function btn(x,y,b,h,v,c=W,d=K,n=12){let [l,u,w,H]=canvas.safeArea,z=Math.min((w-48)/340,H/410,1.48),o=pool[used++]??=box('',true);o.text=v;o.style=`position:absolute;z-index:7000;left:${l+(w-46)/2+(x-170)*z}px;top:${u+(H-h*z)*(y/410)}px;width:${b*z}px;height:${h*z}px;display:flex;align-items:center;justify-content:center;text-align:center;white-space:pre-line;font:italic 900 ${n*z}px Arial;background:${d};color:${c};&:hover{filter:brightness(1.4)}`;return o.press.pressed}
function clear(){for(let i=0;i<used;i++)pool[i].style='display:none';used=0}
function tidy(t){if(t.spar){clearBody(t);t.spar=null}for(let o of t.cast||[])destroy(o);t.cast=[];t.lesson=null;t.inStory=false;clear()}
export function enter(t){let w=t.walk,a=JSON.parse(w.roster),all=JSON.parse(w.saga||'{}'),name=a.list[a.i].name,s=all[a.i]??={...createStory(name),xp:0,tree:[0,0,0]};w.lead=s.protagonist=name;t.inStory=true;t.writeStory=()=>w.saga=JSON.stringify(all);train(s);t.bio=s;t.retake=false;t.lesson='intro';t.writeStory();t.cast=[];t.manualBail=false;t.seenBill=false;t.riding=false;t.flying=0;t.grab=false;t.goneDoor=false;t.act='';t.actionTime=0
 function add(o){let a=spawn({...o,passable:true,ends:time.now+600});t.cast.push(a);return a}
 t.coach=add({avatar:{wears:['kit.json']},at:[1,1,18.95,-1],size:[.6,1.8,.6],rotation:[0,-.4,0]});t.swing=add({gear:{kind:0},at:[1,0,15,0]});t.carDemo=add({gear:{kind:3},at:[1,-2.2,18,-1]});t.hinge=add({hatch:true,at:[1,-1.22,18.28,-1.55]})}
const trees=['SPORTS','VEHICLES','THINGS'],perks=[['Snap','Big air','Orbit'],['Boot','Torque','Turbo'],['Grip','Sling','Catapult']]
export function rise(t,dt,start,switchMode){let w=t.walk;clear();if(!t.inStory)return false;let s=t.bio,save=t.writeStory,ch=CHAPTERS[t.retake?1:s.chapter-1],back=()=>{clearLine(t);tidy(t);start(t,0);w.lead=''}
 if(w.home.pressed){back();return true}
 if(w.screen===4){hud(w,dt);if(!t.seenBill){t.seenBill=true;if(ch?.n===2){for(let a of t.tape)if(a.hit&&w.bill*a.scale>=a.min&&!t.line.ch2.spots.includes(a.id)){chapter2Progress(t.line,{spot:a.id});if(a.min>25000)t.line.stats.style++}}
 if(w.bill&&!t.retake){addBill(s,w.bill);xp(s,w);s.xp+=3;if(ch&&ch.n===1){if(t.manualBail)completeMission(s,"first-bail");completeMission(s,"first-bill")}else if(ch?.n===2){let result=chapter2Progress(s,{comboScore:w.bill,photoFreeze:t.froze});for(let id in result.done)if(result.done[id])completeMission(s,id)}else if(ch)completeMission(s,ch.missions[0]);save()}}
 let ready=ch&&ch.missions.every(m=>s.completedMissions.includes(m));btn(0,0,340,31,`${w.lead}   /   DEBT $${s.debt}   •   ${s.xp} XP`,K,Y)
 if(ch?.n===2){let line=t.line;ready=t.tape.every(a=>a.hit&&w.bill*a.scale>=a.min)&&t.froze&&w.bill>=150000&&chapter2Progress(line,{comboScore:w.bill,photoFreeze:t.froze}).complete;btn(0,54,340,53,ready?`ROOF ✓   DECK ✓   YARD ×.55 ✓   •   ${w.airSec.toFixed(2)} s\n#13   They saw the tape. Pick your colors.`:'NEED 3 SPOTS   /   O IN AIR   /   $150K   /   STYLE 3',K,ready?Y:B);if(t.retake&&ready){if(btn(0,410,340,38,'REPLAY COMPLETE   /   BACK',K,B))back();return true}}
 if(ready){let opts=ch.choice.options;opts.forEach((v,j)=>{let b=340/opts.length;if(btn(j*b,410,b-2,40,ch.n===2?['LOCAL +25K\n+10 RESPECT','BRAND +90K\n+15 HEAT  -10 REP','INDIE +1 STYLE\n+20 RESPECT'][j]:v.replaceAll('-',' ').toUpperCase(),K,B)){applyChoice(s,ch.choice.id,v);if(ch.n===2)sponsorChoice(s,v);if(v==='pay-down'||ch.n===7){let p=payDebt(s,w.wallet);w.wallet-=p.paid||0}advanceChapter(s);save();page.moment(w.lead+' • '+ch.title,10,6);back()}});return true}if(btn(0,410,340,38,"RETURN TO TOUR",K,B)||w.a.pressed)back();return true}
 if(!t.lesson){if(ch?.n===2){let line=t.line;crossings(t)
 btn(0,78,340,34,`ROOF 25K / DECK 75K / YARD ×.55    ${t.tape.filter(a=>a.hit).length}/3    •    STYLE ${line.stats.style}/3\n${t.froze?'PHOTO ✓':'O  FREEZE IN AIR'}   /   B BAIL   /   $150K COMBO`,K,Y)}if(w.phase===2)t.manualBail=true;return false}
 let p=t.coach,d=t.hinge,h=t.swing;let body=t.spar??=spar();body.base=18
 if(t.lesson==='yard'&&body.pair)paired(t,body,p,dt);else if(t.lesson==='yard'){let v=w.move;t.at.x=Math.max(-1,Math.min(2,t.at.x+v.right*dt*2));t.at.z=Math.max(-2,Math.min(.7,t.at.z-v.forward*dt*2));fight(t,body,p,h,t.goneDoor?null:d,dt);if(!t.riding)stand(t,body,dt);t.rotation.z=body.miss*.4;t.at.x+=body.x*dt;t.at.z+=body.z*dt;body.x*=.9;body.z*=.9;if(body.note)t.act=body.note;if(body.steel&&body.attack?.type==='KICK OUT')t.goneDoor=true;body.steel=false;if(t.goneDoor){d.at.x-=dt*4;d.rotation.x+=dt*6;d.at.y=Math.max(17,d.at.y-dt)}}
  let top=ch?ch.n+' / '+ch.title.toUpperCase():resolveEnding(s).title;btn(0,0,340,36,w.lead+'   •   '+top,K,Y,15)
 if(t.lesson==='intro'){
 btn(0,46,340,42,ch?.n===2?'#13   Lip → bowl → rail. O in air. $150K combo. Style 3.':ch?ch.missions.join('   /   ').replaceAll('-',' '):'END OF TOUR',B,K,11)
 CHAPTERS.forEach((v,j)=>{if(btn(0,99+j*29,340,25,(j===1&&s.chapter!==2?s.chapter>2?'REPLAY':'PRACTICE':v.n<s.chapter?'✓':v.n===s.chapter?'▶':'LOCK')+'   '+v.title+'   •   '+v.missions[1],v===ch?K:W,v===ch?B:K,11)){if(j===1)t.retake=s.chapter!==2;else if(v.n===s.chapter)t.retake=false}})
 btn(0,328,340,54,`#13   /   ${s.chapter<5?'MENTOR':'RIVAL'}    •    RESPECT ${s.respect13}   HEAT ${s.heat}\n${s.chapter<5?'The trick is the landing. Hit B after the lip.':'You want my number? Beat my line.'}`,W,R)
 if(btn(0,410,340,39,ch?.n===2?'02   /   START SPONSOR LINE':s.chapter===1?'MEET #13':'TRAIN WITH #13',K,Y,15)){if(ch?.n===2){t.froze=false;t.line=t.retake?createStory(w.lead):s;chapter2Progress(t.line);setLine(t);tidy(t);start(t);t.inStory=true;t.practice=t.retake;return true}t.lesson='yard';if(ch?.n===1)completeMission(s,'meet-13');save()}return true}
 if(t.lesson==='skills'){sky(t,btn);return true}
 btn(0,47,340,32,(t.act||'SPAR WITH #13')+'    /    '+s.xp+' XP    •    BAIL WITH B',B)
 ;['PUNCH','KICK','GRAB','THROW','BOARD','BIKE','DOOR','KICK OUT'].forEach((v,j)=>{if(!btn(j%4*85,316+Math.floor(j/4)*46,83,37,v,W,j<4?K:R))return
 if(v==='BIKE'){w.mode=1;switchMode(t);t.riding=true;t.act='BMX';return}if(v==='DOOR'){t.goneDoor=false;d.at=[1,-1.22,18.28,-1.55];d.rotation=[0,0,0]}
 if(v==='THROW'||v==='GRAB'){if(!body.pair)swing(body,'GRAPPLE');return};let door=v==='KICK OUT'||v==='DOOR';t.rotation.y=door?Math.atan2(t.at.x-d.at.x,t.at.z-d.at.z-.6):Math.atan2(t.at.x-p.at.x,t.at.z-p.at.z);if(!swing(body,v))return;t.grab=v==='GRAB';t.branch=j===4?0:j>=5||t.riding?1:2;t.act=v==='KICK'&&t.riding?'BMX KICK':v;t.actionTime=.49;train(s,t.act);s.xp++;save()})
 if(btn(0,410,110,38,'SKILLS',K,B))t.lesson='skills';if(btn(112,410,228,38,'LAUNCH',K,Y,15)){let bio=t.bio,write=t.writeStory;tidy(t);start(t);t.inStory=true;t.bio=bio;t.writeStory=write}return true}
