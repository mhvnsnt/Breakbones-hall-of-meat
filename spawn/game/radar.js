import {X as gx,Z as gz,cell,surface,road} from './grid.js'
import {minimapBlip} from './partials.js'
import {DISTRICTS as D} from './openWorld.js'
import {box} from 'lib/boxes/fit'
import {CHAPTERS} from './story.js'
let hud=box('',true),dot=box('▲'),pins=[],venue=box('',true)
export function radar(t){let s=t.street,p=t.at,w=t.walk;for(let o of [hud,dot,venue,...pins])o.style='display:none';if(!s||s.menu||!s.blocks||s.flight?.result||t.lensKit)return
let j=s.currentDistrict=cell(p),u=s.disc??=JSON.parse(w.survey||'[]');if(!u.includes(j)){u.push(j);w.survey=JSON.stringify(u)}
if(!s.signs){s.signs=D.map((a,i)=>spawn({at:[1,gx(i)-5,21,gz(i)],text:'0'+(i+1)+'   /   '+a.name.toUpperCase()+(i>0&&i<8?'   ◆   '+CHAPTERS[i-1].title:''),style:'background:#151a32;color:#edff43;border-bottom:5px solid #ff5932;padding:16px;font:italic 900 28px Arial'}));s.blocks.push(...s.signs)}
if(hud.press.pressed)s.big=!s.big;let big=s.big,H=big?Math.min(400,canvas.width*.85,canvas.height*.67):120,W=big?H:120,X=pointer.touch?canvas.width-W-12:9,Y=canvas.height*(pointer.touch?.27:.41)-(big?H*.36:0),cy=big?96:p.z,k=big?H/230:1.1
let base=`position:absolute;z-index:10003;pointer-events:none;text-align:center;font:900 11px Arial;`;hud.text='N   /   '+D[j].name;hud.style=base.replace('none','auto')+`left:${X}px;top:${Y}px;width:${W}px;height:${H}px;background:repeating-linear-gradient(0deg,transparent 0 ${H/3-2}px,#53758c ${H/3}px),linear-gradient(90deg,#101628df 46%,#435470ef 46% 54%,#101628df 61%);border:1px solid #849db3;color:white;border-radius:9px`
let n=0,ang=big?0:-(s.flight?.yaw??(s.drive?s.car.rotation.y:t.rotation.y)),origin=big?{x:48,z:48}:p
function mark(target,label,c){let v=minimapBlip(origin,target,ang,big?92:64),o=pins[n++]??=box('');o.text=label;o.style=base+`top:${Y+H*.53+v.y*H*.39-6}px;left:${X+W*.5+v.x*W*.42}px;transform:translateX(-50%);color:${c}`}
for(let i=0;i<9;i++)mark({x:gx(i),z:gz(i)},u.includes(i)?big?D[i].name:'0'+(i+1):'?',i===j?'#ecff26':'#b9d5ef');for(let a of s.pins||[])if(a.beacon)mark(a.at,'◆','#ff8744');for(let a of [s.jet,s.heli,s.car])if(a)mark(a.at,'✚','#45ffd3');mark(p,'▲','#efff2a');pins[n-1].style+=`;font-size:17px;transform:translateX(-50%) rotate(${big?-t.rotation.y:0}rad)`
if(j&&j<8&&!s.flight&&!s.drive&&Math.hypot(p.x-gx(j),p.z-gz(j))<5){venue.text='◆   '+CHAPTERS[j-1].title+'   /   RIDE ›';venue.style='position:absolute;left:35%;top:36%;background:#edff31;color:#131832;padding:10px;font:italic 900 14px Arial;z-index:10004';if(venue.press.pressed)t.visit=j}}
