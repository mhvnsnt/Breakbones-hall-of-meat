import {X as gx,Z as gz,cell,surface,road} from './grid.js'
import {DISTRICTS as D,MISSION_MARKERS as M,createWorldState,startMission,completeMission,abandonMission,routeDistricts,markerBlip,fastTravel,SIDE_ACTIVITIES as A} from './openWorld.js'
import {cue} from './crack.js'
let at=i=>i?gz(i):2
const goals={meet:'SPACE • salute',bail:'Q • moving side bail',bill:'G • throw for a bill',spot:'SPACE • jump',film:'O • photo',vehicle:'F • drive',combat:'X • punch',parkour:'SHIFT + X • sprint',board:'Y • swing'}
export function atlas(t,s,a,save,b){let w=t.walk,p=t.at,l=cell(p),d=D[l],u=a.city??=createWorldState(),ch=Math.max(1,t.bio?.chapter||1,1+Math.floor(u.completed.length/3));if(!s.pins){s.pins=M.map((m,i)=>{let j=D.findIndex(v=>v.id===m.district),n=M.slice(0,i).filter(v=>v.district===m.district).length;return spawn({beacon:true,at:[1,gx(j)+3,18,at(j)+n*4-2],passable:true})});s.map=0}
 if(!u.visited.includes(d.id)){u.visited.push(d.id);if(ch>=d.unlockChapter)u.fastTravelUnlocked.push(d.id);save()}
 let k=s.map,goal=D[k],route=routeDistricts(d.id,goal.id).path,active=M.find(m=>m.id===u.activeMission)
 if(s.menu){if(b(39,3,31,7,'◈   BANNON MAP'))s.tab=3;if(s.tab!==3)return;for(let i=0;i<9;i++)if(b(38+i%3*18,11+Math.floor(i/3)*8,17,7,D[i].name,i===k?'#eeff38':undefined,i===k,12))s.map=i
 b(39,63,53,8,route.join('  →  ').toUpperCase());let f=fastTravel(u,goal.id);if(b(39,72,29,10,f.ok?'FAST TRAVEL   /   $25':f.errs[0])&&f.ok&&w.wallet>=25&&!s.drive&&!s.trans&&!s.down&&!s.pair){w.wallet-=25;t.at=[1,gx(k),18.92,at(k)];s.menu=false;s.x=s.z=0}return}
 if(s.jacking||s.pair)return
 let near=-1,r=Infinity;for(let [i,o] of s.pins.entries()){let m=M[i];o.beacon=!u.completed.includes(m.id)&&m.chapter<=ch;if(!o.beacon)continue;let dist=Math.hypot(p.x-o.at.x,p.z-o.at.z);if(dist<r){r=dist;near=i}}
 let pin=s.pins[near],m=M[near];if(pin&&!active){let blip=markerBlip([p.x,p.z],0,[pin.at.x,pin.at.z]);b(68,19,26,6,'◆  '+m.id.toUpperCase()+'   '+Math.round(blip.distanceM)+' M',undefined,false,12);if(r<1.6&&startMission(u,m.id,[m.at[0]+p.x-pin.at.x,m.at[1]+p.z-pin.at.z]).ok){s.before=s.throwCost;cue('target');save()}}
 if(active){if(b(55,19,39,8,active.id+'   /   '+goals[active.kind]+'   ×')){abandonMission(u);save();return}if(({meet:s.y>1,spot:s.y>1,film:w.shutter.pressed,bail:s.down,bill:s.throwCost&&s.before!==s.throwCost,combat:s.attack?.type==='PUNCH',board:s.attack?.type==='BOARD',vehicle:s.drive,parkour:Math.hypot(s.x,s.z)>6})[active.kind]){let {reward}=completeMission(u,active.id);for(let k in reward)a[k]=(a[k]||0)+reward[k];a.points++;w.wallet+=1000;save();cue('win');s.win=time.now+3;s.reward=active.id+'   +$1000   +1 PT'}}
 b(2,pointer.touch?27:34,30,6,d.name+'   /   CH '+ch+'   •   '+u.completed.length+'/21',undefined,false,13)
 let j=s.y>2?0:s.down?1:w.shutter.pressed?2:-1;if(j<0)s.repeat=false;else if(!s.repeat){s.repeat=true;let id=A[l*3+j].id;u[id]=(u[id]||0)+1;s.badge=id+'   ×'+u[id];s.until=time.now+2;save()}if(s.until>time.now)b(2,39,30,6,s.badge,'#48f2cd',true,12)
}
