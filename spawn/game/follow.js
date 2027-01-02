import {frame} from "./shutter.js"
import {lens} from './director.js'
import {obstacles} from './anatomy.js'
const clamp=(x,a,b)=>Math.max(a,Math.min(b,x)),smooth=x=>{x=clamp(x,0,1);return x*x*(3-2*x)}
on('frame',(now,dt)=>{for(const t of having('walk'))if(t.player===me)for(const e of having('eye')){
 let w=t.walk,p=t.at,aspect=canvas.width/canvas.height,phone=aspect<1,car=w.mode===3&&w.phase<2,menu=w.screen===0||w.screen===3&&!w.phase&&!w.speed,dive=smooth((-p.z-12)/20),crash=Math.max(smooth((10-p.y)/9),w.phase===3?smooth(w.rest*3):0),land=dive*(1-crash),pitch=.194+.48*land+.39*crash+.2*land*clamp(-w.up/20,0,1),yaw=.21+.21*land+.47*crash,dist=(car?6.1:4.15)+land*1.62-crash*.82+(phone?.43:0),pan=0
 let cx=p.x,cy=p.y+.27*(1-crash)+crash*.15,cz=p.z,cloud=t.doll?.nodes
 if(menu){yaw=.72+.13*Math.sin(now*.47);pitch=phone?.18:.24;dist=(car?5.5:3.28)+(phone?1.06:0);pan=phone?0:.31;cy=p.y+(phone?.23:.14)}
 else {
 if(cloud){let lo=[99,99,99],hi=[-99,-99,-999];for(let {p:v,r} of cloud)for(let i=0;i<3;i++){lo[i]=Math.min(lo[i],v[i]-r);hi[i]=Math.max(hi[i],v[i]+r)}cx=(lo[0]+hi[0])/2;cy=(lo[1]+hi[1])/2;cz=(lo[2]+hi[2])/2}
 yaw*=1-2*smooth((cx-3.8)/2)
 // Increase elevation on the approach as well: no intervening prop, rail or roof face.
 for(let [x,z,r,h] of obstacles)if(h>.05&&cy<5){let near=1-smooth((Math.hypot(cx-x,cz-z)-2.4)/2.75);pitch=Math.max(pitch,.57+near*.985)}
 // Sight corridor: test the swept boom against each expanded obstacle.
 if(cloud)for(let [x,z,r,h,d] of obstacles){
  if(cy>h+2.3)continue
  let dx=Math.sin(yaw)*Math.cos(pitch),dz=Math.cos(yaw)*Math.cos(pitch),dy=Math.sin(pitch)
  for(let j=0;j<=20;j++){let u=dist*j/20;if(cy+dy*u>h+1.42)break
   if(Math.abs(cx+dx*u-x)<r+1.45&&Math.abs(cz+dz*u-z)<d+1.45){pitch=Math.max(pitch,1.565);break}}
 }
 if(cloud&&cy>16)pitch=Math.max(pitch,1.32*smooth((Math.abs(cx)-5.6)/1.6));
 if(cz< -16&&cy<19.9&&cz> -23)pitch=Math.max(pitch,1.565*smooth((cz+23)/5));pitch=Math.max(pitch,crash*(.57+.53*smooth((Math.abs(cx)-5.5)/1.9)))
 }
 let shake=me.reduceMotion?0:clamp(1-(time.now-(t.shake??-1))/.19,0,1),k=shake*.045*Math.sin(now*105),fov=(phone?1.32:1.01)+Math.min(.11,w.speed*.005)-crash*.045
 // Bannon 50 degree base / nine degree contact punch, damped recovery.
 if(!menu&&!phone){let pulse=me.reduceMotion?0:Math.exp(-6*Math.max(0,time.now-(t.shake??-10)));fov=(50-9*pulse)*Math.PI/180+.11*land}
 if(menu||!t.boom||w.phase===0)t.boom=[pitch,dist];
 let u=1-Math.exp(-12*dt);t.boom[0]+=(pitch-t.boom[0])*u;t.boom[1]+=(dist-t.boom[1])*u;
 pitch=Math.max(pitch,t.boom[0]);dist=t.boom[1];
 let a=Math.sin(yaw),b=Math.cos(yaw),c=Math.cos(pitch),s=Math.sin(pitch),sy=Math.tan(fov*.5)*.77,sx=sy*aspect
 if(cloud)for(let n of cloud){let x=n.p[0]-cx,y=n.p[1]-cy,z=n.p[2]-cz,v=a*x+b*z,r=n.r+.19;dist=Math.max(dist,c*v+s*y+r+Math.max((Math.abs(x*b-z*a)+r)/sx,(Math.abs(y*c-v*s)+r)/sy))}
 else if(!menu)dist=Math.max(dist,1.24/sx+1)
 if(!menu&&Math.abs(cx+a*dist*c)>7.92){pitch=Math.max(pitch,Math.acos(clamp((7.92-Math.abs(cx))/(dist*Math.abs(a)+.001),0,1)));c=Math.cos(pitch);s=Math.sin(pitch)}
 // Recheck after wall correction. Avoid looking through the launch fascia.
 if(!menu&&cz< -16&&cz+b*dist*c> -16.12&&cy<20.9){pitch=1.5707;c=Math.cos(pitch);s=Math.sin(pitch)}
 if(cloud)for(let n of cloud){let x=n.p[0]-cx,y=n.p[1]-cy,z=n.p[2]-cz,v=a*x+b*z,r=n.r+.25;dist=Math.max(dist,c*v+s*y+r+Math.max((Math.abs(x*b-z*a)+r)/sx,(Math.abs(y*c-v*s)+r)/sy))}
 if(!menu&&Math.abs(cx+a*dist*c)>7.96){pitch=1.5707;c=Math.cos(pitch);s=Math.sin(pitch);dist=Math.max(dist,1.8/Math.min(sx,sy)+1.3)}
 if(cloud&&cy<4&&obstacles.some(([x,z,w,h,d])=>cy<h+1.4&&Math.abs(cx-x)<w+2&&Math.abs(cz-z)<d+2)){
 pitch=1.5707;c=Math.cos(pitch);s=Math.sin(pitch);dist=Math.max(dist,1.54/Math.min(sx,sy)+1.4)}
 if(cloud)for(let n of cloud){let x=n.p[0]-cx,y=n.p[1]-cy,z=n.p[2]-cz,v=a*x+b*z,r=n.r+.29;dist=Math.max(dist,c*v+s*y+r+Math.max((Math.abs(x*b-z*a)+r)/sx,(Math.abs(y*c-v*s)+r)/sy))}
 e.at=[1,cx+a*dist*c,cy+s*dist+k,cz+b*dist*c];e.rotation=[-pitch,yaw+pan,k*.13];if(w.high&&w.screen===1){e.at.y+=3.4;e.rotation.x-=.34}if(t.crashTime>0&&t.loose?.gear){let g=t.loose.at;e.at=[1,g.x+5,2.3,g.z+1];e.rotation=[-.23,1.22,0];fov=1.06}e.camera=fov;lens(t,e);if(t.street){let r=t.street,y=r.yaw+(r.drive||r.trans||r.down?0:.37),d=(r.drive||r.down||r.trans?6:3.87)*(phone?1.24:1);e.at=[1,p.x+d*Math.sin(y),p.y+d*.32+.34,p.z+d*Math.cos(y)];e.rotation=[-.31,y,(r.shake||0)*.13*Math.sin(now*90)];e.camera=phone?1.26:.94;if(r.jacking||r.pair){let j=r.jacking,q=j?r.car.at:p,y=j?r.car.rotation.y-(r.road?2.09:1.14):r.pair.y-.87,d=(j?r.road?3.25:4:3.5)*(phone?1.36:1);e.at=[1,q.x+(j?-1.3:0)+d*Math.sin(y),q.y+(j?1.85:.81),q.z+d*Math.cos(y)];e.rotation=[-.21,y,0]}if(!r.menu&&!r.trans&&!r.drive&&p.z>6){e.at=[1,p.x+1, p.y+2,p.z-5];e.rotation=[-.32,2.94,0]}if(!r.menu&&!r.trans&&!r.drive&&p.z>6){e.at=[1,p.x+.65,p.y+1.63,p.z-3.4];e.rotation=[-.32,2.94,0]}if(r.menu){if(!r.tab||r.tab===3){e.at=[1,4,23.5,r.tab===3?11+r.map*24:35+r.pick*24];e.rotation=[-.41,.55,0];e.camera=1.15}else if(r.tab===1){let a=t.rotation.y+Math.PI+.43*Math.sin(now);e.at=[1,p.x+2.5*Math.sin(a),p.y+.19,p.z+2.5*Math.cos(a)];e.rotation=[-.09,a+.21,0];e.camera=1.09}}}if(t.street?.flight){let f=t.street.flight,y=t.street.yaw,d=f.air?(f.canopy?10:5):f.out?6:12;e.at=[1,p.x+d*Math.sin(y),p.y+d*.46+1,p.z+d*Math.cos(y)];e.rotation=[-.42,y,0];e.camera=phone?1.38:1}if(t.focusState?.on){let u=t.focusState.blend,a=u*.21*Math.sin(now*1.7),x=e.at.x-p.x,z=e.at.z-p.z;e.at.x=p.x+(1-.11*u)*(x*Math.cos(a)+z*Math.sin(a));e.at.z=p.z+(1-.11*u)*(z*Math.cos(a)-x*Math.sin(a));e.rotation.y+=a;e.camera-=u*.10472}if(t.airKit?.id>=0&&w.phase===2&&w.screen===1){let a=.76+.34*Math.sin(now);e.at=[1,p.x+3.6*Math.sin(a),p.y+.54,p.z+3.6*Math.cos(a)];e.rotation=[-.15,a,0];e.camera=phone?1.34:.97}if(t.airKit?.model){let n=t.airKit.model;n.at=[1,0,42,0];n.rotation=[0,3.14+.55*Math.sin(now),0];e.at=[1,-.88*canvas.width/canvas.height,42,3.6];e.rotation=[0,0,0];e.camera=1}if(pointer.touch&&!t.street&&t.mobile?.yaw&&w.screen===1){let a=t.mobile.yaw,x=e.at.x-p.x,z=e.at.z-p.z;e.at.x=p.x+x*Math.cos(a)+z*Math.sin(a);e.at.z=p.z+z*Math.cos(a)-x*Math.sin(a);e.rotation.y+=a}frame(t,e);if(t.lesson){e.at=[1,0,20.1,3.45];e.rotation=[-.24,0,0];e.camera=phone?1.42:1.03}}})
