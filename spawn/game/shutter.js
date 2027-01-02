import {PHOTO_TABS,FILTERS,ASPECTS,captureMeta,createPhotoState,addLight} from './photoEuphoria.js'
import {scrubScale} from './bulletTimeDecomp.js'
let tab=0
import {box} from 'lib/boxes/fit'
import {stripHud} from './pad.js'
let ui=[],n=0
export function shutter(t,dt){let w=t.walk;for(let b of ui)b.style='display:none';n=0
 function key(i,v){let b=ui[n++]??=box('',true);b.text=v;b.style=`position:absolute;z-index:9600;left:${3+i%4*22}%;bottom:${4+Math.floor(i/4)*7}%;width:21%;height:6%;display:grid;place-items:center;background:#161527ed;color:#efff33;font:italic 900 clamp(10px,1.2vw,17px) Arial`;return b.press.pressed}
 if(w.screen!==1||t.lesson)return false
 if(!t.lensKit){let clicked=key(11,'O • PHOTO');if(pointer.touch||canvas.width<500)ui[0].style+=';bottom:35%;height:4%'+(canvas.width>canvas.height?';right:27%;width:11%':'');if(!(w.shutter.pressed||clicked))return false;if(t.inStory&&w.phase>0&&w.phase<3)t.froze=true;t.lensKit={a:0,b:.23,r:4,f:.86,x:0,y:0,z:0,filter:0};stripHud();return true}
 let p=t.lensKit;p.st??=createPhotoState();let st=p.st
 if(p.hide){if(pointer.down||w.shutter.pressed)p.hide=false;return true}
 if(key(3,'RESUME')||w.shutter.pressed||w.home.pressed){t.lensKit=null;return false}
 if(pointer.down){p.a-=pointer.dx*.008;p.b=Math.max(-1.45,Math.min(1.45,p.b+pointer.dy*.008))}
 let factor=scrubScale(w.shiftKey.held?1:w.x.held?-1:w.move.forward)
 if(key(12,'SCRUB  '+factor.toFixed(2)+'×  ›'))p.scrub=!p.scrub
 if(p.scrub)p.a-=w.move.right*dt*3*factor
 else {p.x+=w.move.right*.055*Math.cos(p.a);p.z-=w.move.forward*.055}
 if(key(0,'ZOOM +'))p.r*=.78;if(key(1,'ZOOM −'))p.r*=1.25;p.r=Math.max(.55,Math.min(30,p.r+pointer.wheel*.003));if(key(2,'FOV '+Math.round(p.f*57.3)))p.f=p.f>1.2?.44:p.f+.14
 if(key(4,p.filter?FILTERS[p.filter]:'FILM'))p.filter=(p.filter+1)%17;if(key(5,'HIDE • TAP'))p.hide=true;if(key(6,'SAVE VIEW')){st.fov=p.f*57.296;st.filter=FILTERS[p.filter];p.meta=captureMeta(st);w.frameKit=JSON.stringify(p);page.moment('Breakbones • freeze frame',4,5);p.hide=true}if(key(7,'RECALL')&&w.frameKit)t.lensKit=JSON.parse(w.frameKit);if(key(11,PHOTO_TABS[tab]+' ›'))tab=(tab+1)%5
 if(tab===1){if(key(8,'DOF '+(p.blur||0)))p.blur=((p.blur||0)+1)%4;if(key(9,'FOCUS '+st.focusM))st.focusM=st.focusM%10+1;if(key(10,'ROLL'))p.roll=((p.roll||0)+.15)%6.283}
 else if(tab===2){if(key(8,'LIGHT + '+st.lights.length))addLight(st);if(key(9,'LIGHT −'))st.lights.pop();if(key(10,'EXPOSURE'))st.exposure=(st.exposure+.25)%1.5}
 else if(tab===3){if(key(8,'CHASE'))p.a=0;if(key(9,'FRONT'))p.a=3.14;if(key(10,'SIDE'))p.a=1.57}
 else if(tab===4){if(key(8,st.aspect)){let a=Object.keys(ASPECTS);st.aspect=a[(a.indexOf(st.aspect)+1)%8]}if(key(9,'GRID'))p.grid=!p.grid;if(key(10,'SELFIE')){p.a=3.14;p.y=.5;p.r=1.6}}
 else{if(key(8,'UP'))p.y+=.35;if(key(9,'DOWN'))p.y-=.35;if(key(10,w.rain?'WET':'DRY'))w.rain=!w.rain;}return true}
export function frame(t,e){let p=t.lensKit;if(!p)return;let r=p.r*Math.cos(p.b);e.at=[1,t.at.x+p.x+r*Math.sin(p.a),Math.max(.15,t.at.y+p.y+p.r*Math.sin(p.b)),t.at.z+p.z+r*Math.cos(p.a)];e.rotation=[-p.b,p.a,p.roll||0];e.camera=p.f}
