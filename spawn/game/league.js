import {pending} from './garage.js'
import {compete,dates} from './career.js'
const groups={"Overall": ["Single crash", "Full round"], "Mission": ["Level 1", "Level 2", "Level 3", "Level 4", "Level 5", "Level 6", "Level 7", "Level 8", "Level 9", "Level 10", "Level 11", "Level 12"], "Ride": ["Skateboard", "Parkour", "BMX", "Roadster", "Pogo", "Unicycle"], "Arena": ["Trauma Row", "Switchback", "ICU Express", "Pinball", "The Gauntlet", "Blind Side", "Split Decision", "Last Call"], "Style": ["Spread Eagle", "Cannonball", "Torpedo", "Judo Kick", "Freestyle", "Kickflip", "Shove-it"], "Gesture": ["Shaka", "Horns", "Wave", "Point", "Fist pump"], "Crash": ["Windshield", "Seatbelt", "Bail", "Rail crash", "Fall", "Parkour dive", "Shoulder roll", "Direct hit", "Traffic"]}
import {box} from 'lib/boxes/fit'
groups.Gravity=['Earth','Moon landing','Zero G']
groups.Vehicle=['Deck','On foot','BMX cycle','Car','Spring stick','One wheel'];groups.Parkour=['Run','Dive','Roll'];groups.Period=['Week','Season','All time'];groups.Profile=['My awards']
groups.Wheels=['Wheelchair']
groups.Street=['Hip throw'];const titles=Object.values(groups).flat();groups.Gravity.push('Mars');titles.splice(66,0,'Mars');groups.Street.push('Blast');titles.push('Blast');const money=n=>'$'+n.toLocaleString('en-US'),tag=n=>n>=100000?'LEGEND':n>=75000?'GOLD':n>=50000?'SILVER':n>=25000?'BRONZE':'ROOKIE'
function read(s){try{return JSON.parse(s||'{}')}catch{return {}}}
let open=false,group=0,index=0,personal=0,pool=[],last=''
export function settle(t){let w=t.walk;if(t.practice)return
 // Premium pays only the deepest injuries, plus once per caught trick or ejection.
 w.bonus=Math.max(0,w.bones-7)*4000+(w.bones>=12?15000:0)+(w.bones&&w.cause==='WINDSHIELD'?12500:0)+(w.bones&&t.caught&&w.mode===0?8000:0)
 w.bill+=w.bonus;w.total+=w.bonus;w.best=Math.max(w.total,w.best)
 let n=w.bill,final=w.attempt>=3||w.left<=0,glass=w.cause==='WINDSHIELD',fresh=0
 if(glass&&w.bones>=8)fresh|=16;if(n>=100000)fresh|=32
 if(w.bones>=8)fresh|=1;if(w.direct)fresh|=2
 let first=fresh&~w.honors;w.honors|=fresh
 last=fresh&32?'SIX FIGURES':fresh&16?'AIR MAIL':fresh&2?'DIRECT HIT':fresh?'CRACK ATTACK':''
 w.prize=last?'★ '+last+'   /   '+tag(n):tag(n)+'   /   '+money(n)
 if(glass||n>=75000||first)page.moment((glass?'Flew out the windshield, ':groups.Ride[w.mode]+' • ')+(w.bones===14?'broke every bone':'broke '+w.bones+' bones')+' • '+money(n),10,8)
 let [week,season,pk]=compete(t,groups);let items=[],desc=groups.Arena[w.course]+' / '+(w.orbit?['','Moon','0G','Mars'][w.orbit]:'L'+w.level)+' / '+['Skate','Parkour','Bike','Motor','Bounce','Balance','Adaptive'][w.mode]+': '+['Deck','Foot','BMX','Car','Pogo','Uni','Chair'][w.mode]+' / '+groups.Style[w.styled?w.trick:4]
 desc=(t.focusState?.q?.usedThisRun?'FOCUS • ':'')+(w.lead?w.lead+' • ':'')+desc;desc+=' • '+w.comp+' pts';let a=read(w.personal),b=w.rankRoom===room.name?read(w.standings):{};w.rankRoom=room.name
 function post(i,v){let row=(a[i]||[]).filter(Array.isArray);row.push([v,desc]);a[i]=row.sort((x,y)=>y[0]-x[0]).slice(0,5);if(!b[i]?.[0]||v>b[i][0])b[i]=[v,desc];items.push([i,v,desc])}
 post(w.mode===6?65:52+w.mode,n);if(pk)post(58+['run','dive','roll'].indexOf(pk),n);post(10000+week,n);post(50000+season,n);post(w.orbit===3?66:49+w.orbit,n);post(0,n);if(!w.orbit)post(1+w.level,n);if(final){post(1,w.total);}if(w.mode!==6)post(14+w.mode,n);post(20+w.course,n);post(28+(w.styled?w.trick:4),n);if(w.mode===0&&t.caught)post(32+t.caught,n);if(t.gestureIndex)post(35+(t.gestureIndex-1)%5,n)
 let cause=['WINDSHIELD','SEATBELT','BAIL','RAIL CRASH','FALL','PARKOUR'].indexOf(w.cause);post(cause<0?48:40+cause+(cause===5&&t.rollDir?1:0),n);if(w.direct)post(47,n)
 w.items=JSON.stringify(items);w.submit++;w.personal=JSON.stringify(a);w.standings=JSON.stringify(b);group=index=0;personal=0
}
export function league(t){let w=t.walk,[x,y,W,H]=canvas.safeArea,s=Math.min((W<H?W-54:W)/354,H/340,1.65),n=0
 function tile(l,h,u,v,str,color='#fff6e3',bg='#232335',sz=13,btn=false){let e=pool[n++]??=box('',true);e.style=`position:absolute;z-index:${240+n};left:${x+W/2-(W<H&&open?25:0)+l*s}px;top:${y+H/2+h*s}px;width:${u*s}px;height:${v*s}px;display:flex;align-items:center;justify-content:center;font:900 ${sz*s}px Arial;color:${color};background:${bg};white-space:pre;${btn?'&:hover{filter:brightness(1.4)}':'pointer-events:none'}`;e.text=str;return btn&&e.press.pressed}
 let a='#efff39',c='#80fff2',d='#101019',o='#ff5026',allowed=w.screen===0||w.screen===4
 if(w.screen===1&&w.mode===1&&!w.phase&&t.at.z>-10)t.tapJack=tile(-100,42,200,37,w.ownsCoupe?'J  •  MY ROADSTER':'J  •  JACK STUNT CAR',d,a,14,true)
 if(w.screen===1&&(t.chairUntil>time.now||t.kickUntil>time.now))tile(-110,70,220,31,t.kickUntil>time.now?'★ BRUCE LEE':'★ HAPPY WHEELS',d,a,16)
 if(w.screen===1&&t.jackUntil>time.now)tile(-125,42,250,35,'★  GRAND THEFT AUTO',d,a,16)
 if(w.screen===4&&w.borrowed)tile(-110,-H/s/2+4,220,21,w.ownsCoupe?'GARAGE  /  ROADSTER CLAIMED':'WIN ON THIS RIDE TO KEEP IT',d,c,10)
 if(!allowed)open=false
 if(!open&&w.screen===0&&(tile(W/s/2-(W<H?161:115),-H/s/2+(W<H?253:78),101,30,['N  EARTH','N  MOON','N  ZERO G','N  MARS'][w.orbit],d,c,12,true)||w.orbitKey.pressed)){w.orbit=(w.orbit+1)%4;w.goal=w.orbit===1?65000:w.orbit===2?90000:w.orbit===3?78000:[85000,105000,125000,140000,150000,160000][w.level-1]||160000+2500*(w.level-6)}
 if(allowed&&!open){let end=w.screen===4;if(tile(end?-W/s/2+6:W/s/2-(W<H?161:115),end?-H/s/2+3:-H/s/2+(W<H?218:43),101,end?23:30,'K   RANKS  ›',d,a,12,true)||w.rankKey.pressed){open=true;if(w.orbit===1){group=Object.keys(groups).indexOf("Gravity");index=1}w.rankKey.quiet=1;t.seeking=-1}}
 else if(open){tile(-W/s,-H/s,W*2/s,H*2/s,'',a,'#070815de',10,true);tile(-171,-166,342,332,'',a,d);tile(-164,-158,278,32,w.orbit===1?'EARTHRISE   /   BILL RANKS':'HALL OF MEAT    /    BILL RANKS',d,a,17);if(tile(118,-158,46,32,'×',d,o,21,true)||w.rankKey.pressed||w.home.pressed)open=false
 const keys=Object.keys(groups),cat=keys[group],opts=groups[cat],base=titles.indexOf(opts[index]),id=base===61?10000+dates()[0]:base===62?50000+dates()[1]:base===63?0:base;let next=(r,k)=>tile(r,k,40,30,r<0?'‹':'›',c,'#303045',21,true)
 tile(-119,-121,238,30,cat.toUpperCase()+'   /   '+(group+1)+' OF '+keys.length,c);tile(-119,-87,238,30,opts[index].toUpperCase(),a,d,18)
 for(let r of [-1,1]){if(next(r<0?-164:124,-121)){group=(group+r+keys.length)%keys.length;index=0}if(next(r<0?-164:124,-87))index=(index+r+opts.length)%opts.length}
 if(cat==='Profile'){let profile=read(w.career),earned=[...(profile.earned||[]),...pending],pages=Math.max(1,Math.ceil(earned.length/6));t.pg=(t.pg||0)%pages;tile(-164,-53,328,26,(profile.tier||'Unranked')+'   /   RATING: '+(profile.rating||'Rookie'),d,c);earned.slice(t.pg*6,t.pg*6+6).forEach((e,k)=>tile(-160,-24+k*25,320,23,'★  '+e.name,a,d));if(tile(-164,132,328,28,(profile.earned||[]).length+' / 53   •   NEXT PAGE ›',d,a,13,true))t.pg=(t.pg+1)%pages}
 else{ for(let i=0;i<3;i++)if(tile(-164+i*110,-53,108,25,['ROOM','MY BEST','WORLD'][i],personal===i?d:c,personal===i?c:'#292938',12,true))personal=i;t.seeking=personal===2?t.seeking:-1
 let rows=[];if(personal===2){if(t.seeking!==id){w.queryId=id;w.response='';w.queryNo++;t.seeking=id}
 let list=read(w.response);if(Array.isArray(list))rows=list.map(r=>[r.nick,r.bill,r.details]);if(!rows.length)tile(-159,-22,318,34,w.response==='error'?'OFFLINE • TRY MY BEST':!w.response?'LOADING':'NO QUALIFYING BILLS',a,d)}else if(personal===1)rows=(read(w.personal)[id]||[]).filter(Array.isArray).map(v=>['YOU',...v]);else for(let p of having('walk','player')){let v=read(p.walk.standings)[id];if(v?.[0])rows.push([p.player===me?'YOU':p.player.name.slice(0,12),...v])}rows.sort((a,b)=>b[1]-a[1]);let rank=0
 for(let i=0;i<5;i++){let item=rows[i],y=-24+i*32;if(!item)continue;if(!i||item[1]!==rows[i-1][1])rank=i+1;let col=item[0]===me.name||item[0]==='YOU'?a:'#fff7e1',bg=i%2?d:'#202032';tile(-164,y,38,17,'#'+rank,col,bg);tile(-126,y,110,17,String(item[0]).slice(0,12),col,bg);tile(-16,y,76,17,tag(item[1]),c,bg,10);tile(60,y,104,17,money(item[1]),col,bg,15);tile(-164,y+17,328,14,item[2],c,bg,9)}
 tile(-164,137,328,24,w.screen===4&&last?'★  '+last+'   /   '+money(w.bill):'BRONZE 25K    SILVER 50K    GOLD 75K    LEGEND 100K',d,a,11)
 }
 }for(let i=n;i<pool.length;i++)pool[i].style='display:none';return open||n>2
}

export function rankThrow(t,n,desc,index=67){if(t.focusState?.q?.usedThisRun)desc="FOCUS • "+desc;let w=t.walk,a=read(w.personal),b=w.rankRoom===room.name?read(w.standings):{},items=[];for(let i of [0,index]){a[i]=[...(a[i]||[]),[n,desc]].sort((x,y)=>y[0]-x[0]).slice(0,5);if(!b[i]||b[i][0]<n)b[i]=[n,desc];items.push([i,n,desc])}w.rankRoom=room.name;w.personal=JSON.stringify(a);w.standings=JSON.stringify(b);w.items=JSON.stringify(items);w.submit++}
