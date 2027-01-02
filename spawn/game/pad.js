import {moonVsEarth,kineticEnergy} from './physicsMedical.js'
const globalTime=()=>time.now
import {box,art} from 'lib/boxes/fit'
import {ADVERTISING as ad} from './bases/advertising.js'
const face='cdn/value.a4ba3a92350ebb031da0cb47630ac49eb265082ca1bc0450442f4a83ab947cab.ttf',logo=art('cdn/value.56c17581d4c56214cce516c3dbd8879d1ad89e58ae4d6e1cb546b3ab6c8b3b68.png')
const ink='#101019',paper='#fff7df',hot='#ff4822',acid='#efff39',ice='#80fff2',dark='#101019ed',slant='transform:skew(-10deg);',stripe=`background:repeating-linear-gradient(-60deg,${hot} 0 6px,transparent 6px 10px);`
const cash=v=>'$'+(v||0).toLocaleString('en-US'),two=v=>String(v).padStart(2,'0'),ride=['SKATEBOARD','PARKOUR','BIKES / BMX','VEHICLE','POGO STICK','UNICYCLE','WHEELCHAIR'],pose=['SPREAD EAGLE','CANNONBALL','TORPEDO','JUDO KICK']
const jacket=box(),pool=[],btn=['a','b','x','y','pause','help','reset','home'].map(()=>box('',true))
let last='',idle=0,raw='',bones=[],shown=0,next=0
export function hud(w,dt){
 const s=w.screen??(w.speed||w.phase?1:0),p=w.phase,touch=pointer.touch
 const input=['a','b','x','y','pause','help','reset','home'].map((name,i)=>!!(w[name]?.pressed||btn[i].press.pressed))
 if(w.hits!==raw){raw=w.hits;try{bones=JSON.parse(raw||'[]')}catch{bones=[]}}
 if(p!==3){shown=0;next=0}else if(s===1){next-=dt;if(shown<bones.length&&next<=0){shown++;next=.091}}
 if(s===1&&w.speed&&idle>3)haptic(20,.45,.3); idle=s===1&&!w.speed?idle+dt:0
 let [l,t,a,b]=canvas.safeArea
 for(const [x,y,u,v] of canvas.cutouts)if(x>l&&x+u>=l+a&&v>0&&y<t+b)a=x-l
 const wide=a>b*1.19,desk=a>870, form=s>=2,scale=form?Math.min(1.45,a/(wide?670:352),b/(wide?319:575)):Math.min(desk?1.42:1.1,a/360,b/348,desk?b/570:2)
 let W=a/scale,H=b/scale,n=0,used=0
 const time=Math.max(0,Math.ceil(w.left)),clock=Math.floor(time/60)+':'+two(time%60),mode=w.mode,lvl=w.orbit?(w.orbit===1?'MOON':w.orbit===3?'MARS':'ZERO G'):'LV '+two(w.level||1),tries=`RUN ${w.attempt||1}/3`,score=cash(w.total),goal=cash(w.goal),speed=Math.floor(w.speed*3.6),alt=Math.round(w.height||0)
 let rows=JSON.parse(w.chart||"[]");if(w.cause&&s===4)rows.push(["+",w.cause+" • included",0]);if(w.direct)rows.push(["+","Hospital cross",10000]);if(w.bonus)rows.push(["+","Crash premium",w.bonus]);let pages=Math.max(1,Math.ceil(rows.length/7)),pg=s===4?Math.floor((globalTime()-w.chartStart)/3.6)%pages:0;const id=[pg,Math.round(w.airSec*10),w.chart,w.comp,w.pop,w.orbit,Math.round(w.motionV),w.severity,w.prize,w.bonus,w.belt,w.high,w.combo,w.points,w.cause,w.reflex,s,p,touch,l,t,a,b,clock,mode,w.flip,lvl,tries,score,goal,speed,alt,w.best,w.record,w.peakHit,w.champion,w.done,shown,w.won,w.styled,w.direct,w.bones,w.sum,w.bill,w.trick,w.surface,raw,Math.min(10,Math.floor(idle*2))].join('/')
 if(last===id)return input;last=id
 function draw(x,y,u,v,text='',size=16,color=paper,bg='',extra='',i=-1,plain=false){
 let el=i<0?(pool[n]??=box()):btn[i];if(i<0)n++;else used|=1<<i
 const css=`position:absolute;z-index:${i<0?n+5:4};left:${l+x*scale}px;top:${t+y*scale}px;width:${u*scale}px;height:${v*scale}px;display:flex;align-items:center;justify-content:center;color:${color};font:${plain?'900 ':' '}${size*scale}px ${plain?'Arial':`'${face}'`},sans-serif;white-space:pre;line-height:1;${bg?'background:'+bg+';':''}${i<0?'pointer-events:none;':'&:hover{opacity:.89;}&:active{opacity:.7;}'}${extra}`
 if(el.style!==css)el.style=css;if(el.text!==text)el.text=text
 }
 const small=(x,y,u,v,txt,c=paper,bg='',sz=11,extra='')=>draw(x,y,u,v,txt,sz,c,bg,extra,-1,true)
 const key=(i,k)=>touch?'':k+'   '
 function action(i,x,y,u,h,txt,primary=false){draw(x,y,u,h,txt,primary?Math.min(29,h*.51):Math.min(18,h*.39),primary?ink:paper,primary?acid:ink,slant+`box-shadow:0 ${primary?5:3}px 0 ${primary?hot:'#fff4'};`,i)}
 jacket.style=s===0?jacketCSS(wide):'display:none'
 if(s===0){
 let u=wide?Math.min(W*.434,H*.9,525):Math.min(W*.94,H*.53),x=wide?W*.026:(W-u)/2,y=wide?(H-u/2-164)*.47:9
 let ribbon=Math.min(358,u*.93);small(x+(u-ribbon)/2,wide?Math.max(2,y-24):y+u/2+6,ribbon,23,ad.lines.title+'  /  YouTube '+ad.handle,paper,ink,Math.min(11,ribbon/28),slant+'border-left:6px solid #ff4422;')
 if(w.orbit){let f=moonVsEarth(20);small(wide?W-315:W/2-150,wide?H-42:H*.55,300,28,`20 m DROP   /   EARTH ${f.earth.velocity.toFixed(2)}   •   MOON ${f.moon.velocity.toFixed(2)} m/s`,ice,ink,11,slant)}
 draw(x,y,u,u/2,'',1,ink,'',logo)
 if(touch&&!wide){
 const width=Math.min(W*.49,245),xx=W-width-11,j=H-163
 small(xx,j-22,width,22,lvl+'    /    TARGET '+goal,ice,dark,11,slant)
 if(w.record>1)action(1,xx,j-64,width,38,(w.champion?'★  ':'')+'LEVEL   ›   '+two(w.level))
 action(0,xx,j+3,width,50,'LAUNCH   »',true)
 action(3,xx,j+62,width,44,(w.orbit===1&&mode===3?"LUNAR ROVER":ride[mode])+'  ›');action(5,xx,j+111,width,44,'HOW TO PLAY')
 }else{
 let r=wide?Math.min(370,u*.86):Math.min(360,W-38),left=touch?Math.max(164,x+(u-r)/2):x+(u-r)/2,j=wide?y+u/2+4:H-159
 small(left+5,j,r-4,25,`${lvl}    /    TARGET  ${goal}     •     BEST  ${cash(w.best)}`,ice,dark,r<268?10:12,slant)
 if(w.record>1)action(1,left+r+8,j+30,91,56,key(1,'B')+(w.champion?'★ ':'LV ')+two(w.level)+' ›')
 action(0,left,j+30,r,56,key(0,'SPACE')+'LAUNCH   »',true)
 action(3,left-4,j+98,r*.57,46,key(3,'Y')+(w.orbit===1&&mode===3?"LUNAR ROVER":ride[mode])+'  ›');action(5,left+r*.57+3,j+98,r*.43-7,46,key(5,'H')+'HOW TO')
 }}else if(s===1){
 if(p>=2)small(W/2-118,H-82,236,22,w.points+'   '+w.combo+'   G GESTURE',acid,ink,11,slant)
 if(mode===3&&p<2)small(W/2-85,W>535?52:176,170,22,'L  BELT '+(w.belt?'ON':'OFF')+'   C  HIGH CAM',ice,ink,11,slant)
 if(p===3)small(W/2-86,H-41,172,22,(w.cause||'FALL')+'   /   '+(w.reflex||'FLAIL'),acid,dark,11,slant);if(idle>1)draw(-l/scale,-t/scale,canvas.width/scale,canvas.height/scale,'',1,ink,'',`box-shadow:inset 0 0 ${Math.min(50,Math.floor(idle*2)*5)}px #bbfaff66`)
 let x=13,y=12,u=W>640?213:167
 draw(x,y,u,60,'',1,ink,dark,slant);small(x,y,u,20,lvl+'   /   '+tries+'   /   '+(w.sum||0)+' BONES',ice,'',10)
 draw(x,y+18,u*.51,37,score,score.length>7?17:21,acid,'',slant);draw(x+u*.51,y+21,u*.49,34,'/ '+goal,16,paper,'',slant)
 draw(x-5,y+57,u*Math.min(1,w.total/(w.goal||1)),4,'',1,ink,hot,slant)
 draw(W-145,y,77,46,clock,26,ink,time<15?hot:paper,slant);draw(W-63,y,49,46,touch?'II':'II  P',18,paper,ink,slant,4,true)
 small(x-3,y+66,Math.min(308,W-25),22,`${w.motionV.toFixed(1)} m/s   ${Math.round(w.motionV*3.6)} km/h   ${alt} m   ${w.airSec.toFixed(1)} s   ${Math.round(w.peakG)}g   ${((p===3?w.energy:kineticEnergy(w.orbit===1?130:75,w.motionV))/1000).toFixed(1)} kJ`,paper,ink,10,slant)
 for(let i=0;i<10;i++)draw(x-5+i*14.7,y+89,13,5,'',1,ink,i*9<speed?hot:dark,slant)
 if(p===3&&w.surface){
 draw(10,119,162,32,'+'+cash(w.bill)+'   /   '+w.bones+' BROKEN',17,ink,acid,slant)
 small(10,153,162,21,(w.surface||'IMPACT').toUpperCase()+(w.direct?'  +10K':'')+(w.styled?'  ×2 STYLE':''),paper,ink)
 bones.slice(0,shown).slice(-Math.max(1,Math.min(touch&&!wide?4:6,Math.floor((H-(touch&&!wide?300:180))/26)))).reverse().forEach(([name,val],i)=>draw(10,176+i*25,154,23,name.toUpperCase()+'   +'+cash(val),14,i?paper:ink,i?dark:ice,slant))
 }else{
 const label=p===3?'IMPACT':p===1?(w.flip?['','KICKFLIP','SHOVE-IT'][w.flip]:mode===0?'OLLIE   /   B  BAIL':'B   BAIL NOW!'):p===2?(w.styled?pose[w.trick]+'  ×2':'STRIKE A POSE  ×2'):mode===1?'B  DIVE  /  ← → + B  ROLL':mode===4?'POGO   /   X  PUMP':(w.orbit===1?(mode===3?"LUNAR ROVER":"LANDER   /   EVA +55 KG"):ride[mode])
 draw(W/2-85,W>535?18:112,170,32,label,19,p?ink:paper,p?acid:dark,slant)
 if(p===3||touch){}else if(p===1){
 if(mode===0){let d=Math.min(124,(W-35)/3);['B  BAIL','X  KICKFLIP','Y  SHOVE-IT'].forEach((v,i)=>draw(W/2+(i-1.5)*d,H-62,d-5,47,v,16,ink,[hot,ice,paper][i],slant,i+1))}
 else if(touch){let bx=W-63,by=H-119;draw(bx,by,59,59,'B',27,paper,hot,'border-radius:50%;border:2px solid white;padding-bottom:13px;',1);small(bx,by+34,59,16,'BAIL',paper,'',11)}
 else draw(W/2-88,H-49,176,35,'B   EJECT',20,paper,hot,slant,1)
 }else if(touch){
 let bottom=H-65
 for(let i=0;i<4;i++){
 let c=[acid,hot,ice,paper][i],bx=W-111+[0,50,-50,0][i],by=bottom-[0,52,52,104][i]
 draw(bx,by,55,55,'ABXY'[i],23,c,dark,`border-radius:50%;border:2px solid ${c};padding-bottom:11px;`,i)
 small(bx,by+31,55,15,(p===2?['SPREAD','TUCK','DIVE','KICK']:[mode===0?'OLLIE':'JUMP',mode===1?'DIVE':'BAIL',mode===4?'PUMP':mode===0?'PUSH':'BOOST','RIDE'])[i],paper,'',9)
 }
 }else{
 const hints=p===2?['SPACE  SPREAD','B  CANNONBALL','X  TORPEDO','Y  JUDO KICK']:[mode===0?'SPACE  OLLIE':'SPACE  JUMP',mode===1?'B  DIVE':'B  BAIL',mode===4?'X  PUMP':mode===0?'X  PUSH':'X  BOOST','Y  RIDE']
 let d=Math.min(124,(W-28)/4)
 hints.forEach((txt,i)=>draw(W/2+(i-2)*d,H-49,d-5,35,txt,d*.146,ink,[acid,hot,ice,paper][i],slant,i))
 if(!p)small(W/2-120,H-77,240,22,'WASD / ARROWS    STEER + BRAKE',paper,dark,11,slant)
 }
 }
 }else{
 draw(-l/scale,-t/scale,canvas.width/scale,canvas.height/scale,'',1,ink,'#09091899','z-index:1;')
 const split=wide&&s!==2,x=(W-(split?648:324))/2,y=(H-(s===2?300:split?300:588))/2,q=split?x+324:x,v=split||s===2?y:y+288
 draw(x,y,split?648:324,s===2||split?300:588,'',1,ink,ink,'z-index:2;')
 draw(x,y,split?648:324,6,'',1,ink,'',stripe)
 small(x+12,y+14,300,23,w.pop||`BREAKBONES    /    ${lvl}    /    ${tries}    /    ${clock}`,ice)
 draw(x,y+39,324,54,s===4&&w.prize?w.prize:s===2?'PAUSED':s===3?'HOW TO PLAY':'HALL OF MEAT',s===4&&w.prize?21:43,s===4&&w.prize?acid:paper,'',slant)
 if(s===2){
 small(x,y+98,324,20,score+'   /   '+goal+'     •     '+(w.orbit===1?(mode===3?"LUNAR ROVER":"LANDER   /   EVA +55 KG"):ride[mode]),acid)
 action(4,x+20,y+133,284,47,key(4,'P')+'RESUME',true);action(5,x+20,y+192,284,42,key(5,'H')+'HOW TO PLAY')
 }else if(s===3){
 const line=(i,k,txt)=>{let xx=i<4?x:q,yy=i<4?y+105+i*36:v+15+(i-4)*36;draw(xx+15,yy,88,30,k,14,ink,i<4?ice:acid,slant);draw(xx+114,yy,194,30,txt,15,paper,'','justify-content:flex-start;')}
 line(0,touch?'STICK':'WASD / ↑↓←→','Steer • pull back to brake');line(1,'Y','Change ride on the ground');line(2,touch?'X  /  A':'X  /  SPACE',mode===0?'Push • ollie. Air: X / Y tricks':'Boost • jump off the lip');line(3,'B','Bail in flight, then pose!')
 line(4,touch?'A  /  B':'SPACE  /  B','Spread Eagle / Cannonball');line(5,'X  /  Y','Torpedo / Judo Kick');line(6,'STYLE ×2','Double every broken bone');line(7,'+ $10,000','Land on a hospital cross')
 draw(q,v+163,324,27,'Hit '+goal+' in 3 runs before time runs out.',16);small(q,v+195,324,25,touch?'TAP Ⅱ TO PAUSE':'P  PAUSE     R  RESTART     M  MENU',ice)
 action(5,q+20,v+232,284,48,key(5,'H')+'BACK',true)
 }else{
 small(x+5,y+247,314,17,(w.done?'BANNON UNIVERSE   /   FINAL':'BANNON UNIVERSE')+'   •   '+(w.cause||'FALL'),ink,acid,10,slant);small(x+5,y+265,314,22,w.done?ad.lines.endCard:ad.lines.hospitalBill,paper,ink,9,slant);draw(x+16,y+99,292,30,w.done?w.won?w.orbit?'MISSION CLEARED':w.level===12?'HALL CHAMPION':'LEVEL CLEARED':'TARGET MISSED':'CRASH REPORT   /   '+(w.surface||'').toUpperCase(),18,ink,w.done&&!w.won?hot:acid,slant)
 draw(x,y+133,324,45,score+'   /   '+goal,28,acid,'',slant)
 small(x,y+180,324,18,w.comp?('SCORE '+w.comp.toLocaleString('en-US')+'   /   BEST '+w.stars+' ★'):w.severity||w.points+'   /   '+w.sum+' BONES'+(w.peakG?'   '+w.peakG.toFixed(1)+'G  '+w.beams+' BEAMS':''),ice)
 small(x,y+203,324,17,`${w.bones} BROKEN  •  ${w.styled?pose[w.trick]+' ×2':'STYLE ×1'}  •  CROSS +${cash(w.direct?10000:0)}`,paper,'',10)
 small(x,y+224,324,17,w.bonus?"+"+cash(w.bonus)+"   /   "+w.severity:w.severity||w.buckets,ice)
 draw(q+12,v+13,300,158,'',1,ink,paper);small(q+12,v+15,300,22,(w.lead||'BILL')+'   +'+cash(w.bill)+'     /     '+w.peakHit+' KM/H   /   '+(w.energy/1000).toFixed(1)+' kJ',ink,'',10)
 rows.slice(pg*7,pg*7+7).forEach(([code,name,value],i)=>{let Y=v+39+i*16;small(q+17,Y,46,16,code,ink,i%2?'#0001':'',9);small(q+64,Y,184,16,name,ink,'',Math.min(10,342/name.length),'justify-content:flex-start;');small(q+248,Y,58,16,cash(value),ink,'',10,'justify-content:flex-end;')})
 small(q+15,v+152,294,17,`ICD-10    /    ${pg+1} OF ${pages}     •     PEAK ${w.peakG.toFixed(1)} g     •     ${w.airSec.toFixed(1)} s AIR`,paper,ink,10)
 action(0,q+20,v+182,284,51,key(0,'SPACE')+(w.done?w.won?w.orbit?'REPLAY':w.level===12?'DEFEND TITLE':'NEXT LEVEL':'RETRY':'CONTINUE')+'  »',true)
 }
 if(s!==3){action(6,q+20,v+245,140,43,key(6,'R')+'RESTART');action(7,q+166,v+245,138,43,key(7,'M')+'MENU')}
 }
 for(let i=n;i<pool.length;i++)pool[i].style='display:none'
 btn.forEach((el,i)=>{if(!(used>>i&1))el.style='display:none'})
 return input
}

function jacketCSS(wide){return `position:absolute;inset:0;z-index:1;pointer-events:none;background:linear-gradient(${wide?'100deg,#101019 26%,#101019e8 39%,transparent 60%':'180deg,#101019 7%,transparent 37%,#1010190a 62%,#101019de 94%'}),url("cdn/value.e6134fdce0eae586e452f38656ffdea07223878a04d6033f7a3ec62cf4e02341.webp") ${wide?'right center / auto 106%':'center 46% / auto 74%'} no-repeat,#101019;`}
jacket.style=jacketCSS(true)

export function stripHud(){for(let b of [jacket,...pool,...btn])b.style="display:none"}
