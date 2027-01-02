import {MAX_CUSTOM_SLOTS} from "./creator.js"
import {CHARACTERS,DEFAULT_LOADOUT} from './registry.js'
import {CATALOG} from './catalog.js'
const names=[...CHARACTERS.map(c=>c.name),'Nova Rush'],inks=['','#49dad1','#fd4953','#ffdf23','#ac63ff'],tones=['Stock','Ice','Cherry','Volt','Iris'],K='#141423',W='#fff7de',Y='#edff31',B='#64eee1',D='#292942',R='#df3926'
let openTeam=false,field=spawn({textInput:{},text:'',style:'display:none'})
export function team(t,s,tile,L,T,z,Wd,H,busy){let w=t.walk,was=openTeam
 if(!openTeam){field.style='display:none';if(!busy&&!w.screen&&(tile((Wd-50)/z-102,(H<Wd?116:H/z*.43)+34,98,31,'I   RIDERS',K,B,13,true)||w.riderKey.pressed))openTeam=true;return openTeam}
 let a=t.book??=w.roster?JSON.parse(w.roster):{i:0,list:names.map((name,i)=>({name,e:i?{...DEFAULT_LOADOUT,outfit:i,hairstyle:'hair-0'+[0,4,3,2][i],hairColor:i,number:[13,21,77,48][i]}:s.e}))},i=a.i,r=a.list[i],e=r.e=s.e,X=(Wd-42)/z/2-169,Y0=H/z/2-208
 if(typeof e.outfit==="string")e.outfit=0;function save(){w.roster=JSON.stringify(a);w.closet=JSON.stringify(s);t.dressed=false}
 function pick(j){a.i=(j+a.list.length)%a.list.length;s.e=a.list[a.i].e;field.text='';save()}
 function add(copy){if(a.list.length>=MAX_CUSTOM_SLOTS+4)return;a.list.push({name:'Rookie '+(a.list.length-3),e:copy?JSON.parse(JSON.stringify(e)):{...DEFAULT_LOADOUT,outfit:0,number:10+a.list.length}});pick(a.list.length-1)}
 let f=(x,y,b,h,v,c=W,d=D,n=12)=>tile(x+X,y+Y0,b,h,v,c,d,n,true)
 tile(-10,-10,Wd/z+20,H/z+20,'',W,'#08091af5',10,true);f(0,0,338,416,'',W,K);f(0,0,296,37,'BANNON   /   RIDER FILES     '+(i+1)+' • '+a.list.length,K,Y,16);if(f(297,0,41,37,'×',W,R,20)||w.riderKey.pressed||w.home.pressed)openTeam=false
 if(f(0,41,43,53,'‹',W,D,26))pick(i-1);f(46,41,246,53,r.name+'\n'+(i<4?'TEAM KIT':'CUSTOM')+'    /    #'+(e.number??13),W,inks[e.outfit]?'#283950':R,15);if(f(295,41,43,53,'›',W,D,26))pick(i+1)
 if(!t.fitPage&&f(0,98,108,32,'+ NEW',K,B))add(false);if(!t.fitPage&&f(111,98,111,32,'DUPLICATE',K,B))add(true);if(!t.fitPage&&f(225,98,113,32,w.rain?'WET ROAD':'DRY ROAD'))w.rain=!w.rain
 field.style=`position:absolute;z-index:6000;left:${L+X*z}px;top:${T+(Y0+134)*z}px;width:${165*z}px;height:${31*z}px;color:black;background:white;font:bold ${14*z}px Arial`
 if(!t.fitPage&&f(168,134,110,31,i<4?'JERSEY NAME':'NAME + PRINT',W,D,10)&&field.text.trim()){e.nick=field.text.trim().slice(0,12);if(i>=4)r.name=e.nick;field.text='';save()}
 if(!t.fitPage&&f(281,134,57,31,'# '+(e.number??13))){e.number=field.text.match(/^\d{1,2}$/)?+field.text:((e.number??13)+1)%100;field.text='';save()}
 if(t.fitPage){field.style='display:none';f(0,0,338,416,'',W,K);f(0,0,338,38,'PIT FIT   /   '+r.name,K,Y,16);let m=e.shape??={};['BUILD','WIDTH','MUSCLE','HEIGHT','JAW','CHIN','NOSE','BROW'].forEach((v,j)=>{let h=43+j*40,n=m[v]||0;if(f(4,h,80,36,'−'))m[v]=Math.max(-5,n-1);f(86,h,139,36,v+'  '+n+'\n'+'▰'.repeat(5+n)+'▱'.repeat(5-n),B,K,11);if(f(227,h,108,36,v+' +'))m[v]=Math.min(5,n+1);if(n!==m[v]&&m[v]!=null)save()});if(f(0,368,338,46,'SAVE',K,Y,16)){save();t.fitPage=false}return true}
 let owned=Array.from(me.owns||[])
 ;['outfit','jersey','shirt','pants','hairstyle','hairColor','skin','shoes','gloves','deck','paintJob','decal'].forEach((k,j)=>{let color=['outfit','hairColor','shoes','gloves'].includes(k),opts=CATALOG.filter(q=>q.slot===k&&(!q.priceSpoins||owned.includes(q.id.replaceAll('-','')))),v=color?tones[e[k]||0]:k==='decal'?'Pit shop ›':opts.find(q=>q.id===e[k])?.name||'Standard';if(f(j%3*113,170+44*Math.floor(j/3),111,41,k.toUpperCase()+'\n'+v,color?inks[e[k]]||Y:W,D,11)){if(k==='decal'){openTeam=false;t.wantDecal=true;return}if(color)e[k]=((e[k]||0)+1)%5;else{e[k]=opts[opts.findIndex(q=>q.id===e[k])+1]?.id||'';if(k==='shirt')e.jersey='';if(k==='jersey')e.shirt=''}save()}})
 if(f(0,345,118,24,'BODY + FACE',K,Y,11)){if(i<4)add(true);t.fitPage=true}f(119,345,219,24,a.list.length===24?'20 CUSTOM FILES FULL':'NAME OR # ABOVE • AUTO SAVE',B,K,10)
 for(let j=0;j<2;j++)if(f(j*170,371,168,45,j?'FREE PLAY':'STORY',K,j?B:Y,15)){if(!j&&i<4)add(true);t.freeRide=!!j;t.raceNow=true;openTeam=false}
 return was}
export function styleKit(k,e){let [legs,top,g,s]=k.wear;if(e.outfit&&!e.shirt&&!e.jersey?.includes('art')){top.tone=inks[e.outfit];top.panel.tone='#17182f';top.print={kind:'chevron',tone:'#291e46',size:.16}}if(e.gloves)g.tone=inks[e.gloves];if(e.shoes)s.tone=inks[e.shoes];k.marks[0].text=String(e.number??13);if(e.nick)k.marks.push({of:'Podium',side:'back',at:[0,.095],size:.07,text:e.nick,tone:W,bold:true})}
export function dye(p,e){if(e.shape){let m=e.shape;p.body={...p.body,bulk:1+.065*(m.BUILD||0),wide:1+.05*(m.WIDTH||0),muscle:.5+.1*(m.MUSCLE||0),tall:1.7+.024*(m.HEIGHT||0)};p.head={...p.head,jaw:.5+.1*(m.JAW||0),chin:.5+.1*(m.CHIN||0),nose:.6+.1*(m.NOSE||0),brow:.5+.1*(m.BROW||0)}}if(e.hairColor)p.hair={...p.hair,tone:inks[e.hairColor]};return JSON.stringify(p)}
