import {stroke} from './contact.js'
import {build,material} from 'lib/mesh'
export {attributes} from 'lib/mesh'
export const schema={hinged:'bool',art:'u8',sticker:'u16',rover:'bool',crush:'f32',broken:'bool',squash:'f32',spin:'f32',kind:'u8',crank:'f32',sprint:'f32',pedalL:'f32',pedalR:'f32'}
export const bounds=5
import {textures as prints} from './prints.js'
export const textures={mars:prints.mars}
export const shader=stroke+material({}, textures,0,{vertex:`
 if(gear_kind(k)==3.){let nose=smoothstep(.15,2.14,-v.at.z);let crush=gear_crush(k)*nose;c.at+=rotate(vec3f(sign(v.at.x)*crush*.16,crush*(.32+.18*sin(v.at.z*13.)),crush),k);}
 if(gear_kind(k)==4.){
 c.at+=rotate(vec3f(0.,gear_squash(k)*clamp(1.-v.at.y/.38,0.,1.),0.),k);
 }else if(v.color.a>.965 && v.color.a<.995){
 let hub=select(vec2f(.054,.368*sign(v.at.z)),vec2f(.31,.548*sign(v.at.z)),gear_kind(k)==2.);
 let d=v.at.yz-select(hub,vec2f(.393,0.),gear_kind(k)==5.);let a=gear_spin(k);let sn=sin(a);let cs=cos(a);
 c.at+=rotate(vec3f(0.,d.x*(cs-1.)+d.y*sn,d.y*(cs-1.)-d.x*sn),k);c.color.a=1.;
 }else if(v.color.a < .965){
 let a=gear_crank(k); let sn=sin(a); let cs=cos(a);
 if(gear_kind(k)==5.){let h=-sign(v.at.x)*.137;c.at+=rotate(vec3f(0.,h*sn,h*(cs-1.)),k);}else{
 let dp=v.at.yz-vec2f(.354,.04);
 let shift=select(bbStroke(sign(v.at.x),k)-vec2f(0.,sign(v.at.x)*.14), vec2f(dp.x*(cs-1.)+dp.y*sn,dp.y*(cs-1.)-dp.x*sn),v.color.a>.75);
 c.at+=rotate(vec3f(0.,shift),k);}c.color.a=1.;
 }`,fragment:`
 let stipple=fract(52.982*fract(dot(c.local.xz+vec2f(.45,.32)*c.local.y,vec2f(106.71,58.32))));
 s.color*=.94+.12*stipple;
 let a=gear_art(c.thing);let kind=gear_kind(c.thing);let uvp=c.local;let mask=u32(gear_sticker(c.thing));
 if(a>3.5 && (kind==0. && uvp.y>.1 || kind==3. && uvp.y>.43 && uvp.y<.99)){s.color=mix(vec3f(.013,.12,.17),vec3f(.18,.96,.86),1.-smoothstep(.013,.019,abs(abs(uvp.x)-select(.08,.37,kind==3.))));}if(a>0. && a<3.5 && (kind==0. && uvp.y>.1 || kind==3. && uvp.y>.43 && uvp.y<.99 && uvp.z<2.04)){let wave=sin(17.*uvp.z+abs(uvp.x)*11.+sin(uvp.z*9.));let stripe=select(vec3f(.04,.8,.76),select(vec3f(1.,.12,.02),vec3f(.84,.1,.56),a>2.),a>1.);s.color=mix(stripe,vec3f(.018,.012,.035),smoothstep(-.45,.2,wave));if(abs(wave+.55)<.08){s.color=vec3f(.99,.89,.17);}}
 if(mask!=0u){let door=kind==3. && (mask&16u)!=0u && abs(uvp.z)<.83;let hood=kind==3. && (mask&32u)!=0u && uvp.z< -.83;let roof=kind==3. && (mask&64u)!=0u && uvp.z>.83 && uvp.z<2.;let smallRide=(kind==0.&&(mask&8u)!=0u)||(kind==6.&&(mask&256u)!=0u)||(kind==4.&&(mask&512u)!=0u)||(kind==5.&&(mask&1024u)!=0u);if(door||hood||roof||smallRide){let p=select(uvp.z+uvp.x,uvp.y,smallRide);if(fract(p*5.)<.34){s.color=vec3f(.92,1.,.03);}}}
 if(c.local.y>.159 && c.local.y<.162 && abs(c.local.x)<.156){s.color*=.65+.72*stipple;s.roughness=.88;}
 
`})
const rubber='#13141c',ink='#202333',teal='#06c1bc',red='#ff4229',acid='#eeff30',ivory='#fff2d1',silver='#bccdd6',gold='#ed993d'
export function mesh(m,l,t){build(m,g=>{
 const k=t.gear.kind,tau=Math.PI*2,both=[-1,1]
 const paint=(c,r=.34,m=.17)=>g.color(c).roughness(r).metalness(m).emissive('#000',0)
 function box(c,x,y,z,w,h,d,b=.008){paint(c);g.box([x-w/2,y-h/2,z-d/2],[x+w/2,y+h/2,z+d/2],b)}
 function pipe(c,a,b,r,n=10){paint(c,.29,c===silver?.78:.34);g.cylinder(a,b,r,r,n)}
 function ring(c,x,y,z,r,w,n=32){paint(c,c===rubber?.84:.35);g.torus([x,y,z],[1,0,0],r,w,n)}
 function hub(c,x,y,z,r,w,n=24){pipe(c,[x-w/2,y,z],[x+w/2,y,z],r,n)}
 if(k===6){let frame='#ff4423',steel='#afc7d8',black='#151526';box(black,0,.49,0,.52,.09,.48,.038);box(black,0,.76,.235,.52,.49,.07,.028);box(frame,0,.8,.275,.48,.09,.02);box(steel,0,.12,-.48,.44,.04,.24)
 for(let s of both){let x=s*.31;ring(black,x,.35,.07,.32,.03);ring(steel,x,.35,.07,.286,.012);ring(frame,x*1.13,.35,.07,.258,.013);hub(frame,x,.35,.07,.055,.09);for(let i=0;i<16;i++){let a=tau*i/16;pipe(steel,[x,.35,.07],[x,.35+.29*Math.cos(a),.07+.29*Math.sin(a)],.004,5)}
 ring(black,x*.75,.096,-.32,.078,.018);hub(steel,x*.75,.096,-.32,.056,.04);pipe(frame,[x*.75,.1,-.32],[x*.75,.49,-.17],.023);pipe(frame,[x*.75,.12,-.49],[x*.75,.46,-.17],.019);pipe(frame,[x*.75,.28,.07],[x*.75,1.08,.28],.026);pipe(black,[x*.75,1.08,.28],[x*.75,1.08,.46],.031);pipe(steel,[x,.35,.07],[0,.35,.07],.023)}return}

 if(k===5){
 g.save();g.opacity(.98);for(let j=0;j<56;j++){g.save().translate(0,.393,0).rotate(j*tau/56,0,0);box(j%14?"#302f39":acid,0,.391,0,.049,.005,.021,.002);g.restore()}g.restore();
 ring(rubber,0,.393,0,.353,.04,48);ring(red,0,.393,0,.315,.022,48);hub(silver,0,.393,0,.064,.232)
 for(let s of both){pipe(ink,[s*.091,.393,0],[s*.07,.846,0],.028);pipe(acid,[s*.079,.72,0],[s*.07,.85,0],.033)
 for(let j=0;j<12;j++){let a=tau*(j+(s+1)*.25)/12;g.save();g.opacity(.98);pipe(j%4?silver:acid,[s*.06,.393,0],[0,.393+.31*Math.sin(a),.31*Math.cos(a)],.005);g.restore()}
 g.save();g.opacity(.98);pipe(silver,[s*.128,.393,0],[s*.128,.393,-s*.137],.02);g.opacity(.6);box(acid,.176*s,.393,-s*.137,.124,.03,.135);for(let j=-2;j<=2;j++)box(ink,.176*s,.411,-s*.137+j*.026,.11,.006,.011,.002);g.restore()}
 pipe(silver,[0,.8,0],[0,1,0],.043);box(red,0,.971,0,.168,.063,.342,.028);box(ink,0,1.014,0,.174,.069,.35,.029)
 return
 }
 if(k===4){
 // twin yoke, enamel shock body and exposed compression spring
 const rod=(c,y,h,r)=>pipe(c,[0,y,-.155],[0,y+h,-.155],r,16)
 rod(rubber,0,.09,.063);rod(acid,.071,.025,.065);rod(silver,.09,.39,.032)
 let coil=[];for(let i=0;i<=128;i++){let a=i*tau/16;coil.push([.062*Math.sin(a),.108+i*.002,-.155+.062*Math.cos(a)])}
 paint(red);g.tube(coil,.013,7);rod(ink,.355,.082,.091);rod(acid,.39,.022,.093)
 for(let s of both){box(ink,.14*s,.398,-.09,.198,.05,.23);for(let j=-2;j<=2;j++)box(acid,.14*s,.425,-.09+j*.042,.17,.011,.019,.003)
 pipe(red,[s*.051,.41,-.155],[s*.071,1.41,-.284],.029);hub(rubber,s*.225,1.406,-.284,.041,.202);hub(acid,s*.325,1.406,-.284,.048,.026)
 for(let j=0;j<6;j++)hub(ink,s*(.158+.027*j),1.406,-.284,.044,.012)}
 hub(silver,0,1.406,-.284,.028,.54);box(ink,0,.91,-.221,.191,.51,.125,.025)
 for(let j=-2;j<=2;j++){g.save();g.translate(0,.91+.084*j,-.221);g.rotate(0,0,-.39);box(j===0?red:acid,0,0,0,.158,.043,.138);g.restore()}
 return
 }
 function light(c,a,b,r){paint(c).emissive(c,3);g.cylinder(a,b,r,r,12)}
 if(!k){
 // Laminate layers and raised kicks
 for(let s of both){
 let last
 for(let [z,y,x] of [[0,0,.158],[.37,0,.157],[.48,.041,.154],[.556,.072,.125],[.593,.087,.073],[.604,.091,.035]]){
 let row=[[x,.16],[x,.147],[x,.132],[-x,.132],[-x,.147],[-x,.16]].map(([u,v])=>[u,v+y,z*s]);if(last)for(let i=0;i<6;i++){let j=(i+1)%6;paint([acid,gold,red,gold,acid,z>.56?teal:ink][i],.76);g.quad(last[i],row[i],row[j],last[j])}last=row
 }paint(acid);g.quad(last[0],last[2],last[3],last[5]);
 let z=s*.368;
 for(let d of both){pipe(silver,[0,.105,z],[d*.115,.054,z],.014);hub(gold,.179*d,.054,z,.012,.012,8);g.opacity(.98);for(let j=0;j<4;j++){let a=j*tau/4;hub(ink,d*.171,.054+.045*Math.sin(a),z+.045*Math.cos(a),.005,.004,6)}g.opacity(1)}
 pipe(ink,[0,.056,z],[0,.106,z],.023);pipe(gold,[0,.073,z],[0,.093,z],.029);
 box(s===1?acid:teal,0,.161,z*.82,.308,.003,.029,0);box(silver,0,.114,z,.11,.04,.104);hub(silver,0,.054,z,.021,.285)
 for(let d of both){hub(acid,.136*d,.054,z,.054,.068);hub(teal,.17*d,.054,z,.036,.006);hub(ink,.175*d,.054,z,.019,.01);for(let r of both)pipe(silver,[d*.048,.157,z+r*.026],[d*.048,.163,z+r*.026],.007)}
 }
 for(let i=-2;i<=2;i++){g.save();g.translate(0,.129,i*.069);g.rotate(0,.4,0);box(i===0?ink:ivory,0,0,0,.28,.005,.035,0);g.restore()}
 }
 if(k===2){
 let B=[0,.354,.04],H=[0,.824,-.426],S=[0,.77,.219]
 for(let s of both){let z=s*.548;ring(rubber,0,.31,z,.269,.041);ring(teal,0,.31,z,.226,.015);hub(ink,0,.31,z,.052,.127);hub(silver,0,.31,z,.022,.356);hub(acid,0,.31,z,.031,.333)
 g.opacity(.98);for(let j=0;j<44;j++){let a=j*tau/44;g.save().translate(0,.31,z).rotate(a,0,0);box(j%7?'#292834':acid,0,.303,0,.058,.012,.018,.003);g.restore()}
 for(let d of both){ring(ivory,d*.036,.31,z,.257,.003);for(let j=0;j<10;j++){let a=(j+(d+1)*.25)*tau/10;pipe(silver,[d*.051,.31+.042*Math.sin(a+.9),z+.042*Math.cos(a+.9)],[0,.31+.228*Math.sin(a),z+.228*Math.cos(a)],.0034,5)}}
 g.opacity(1);for(let j=0;j<12;j++)pipe('#434153',[s*(.249+.01*j),1.107,-.426],[s*(.252+.01*j),1.107,-.426],.031)
 let rear=[s*.071,.31,.548];pipe(red,S,rear,.018);pipe(red,B,rear,.021);pipe(ink,[s*.07,.31,-.548],[s*.045,.716,-.467],.026)
 paint(teal);g.tube([[0,.925,-.442],[s*.109,.925,-.442],[s*.179,1.103,-.437],[s*.216,1.107,-.434],[s*.387,1.107,-.415]],.019,10)
 pipe(ink,[s*.234,1.107,-.433],[s*.391,1.107,-.415],.029);pipe(acid,[s*.37,1.107,-.419],[s*.395,1.107,-.415],.033)
 g.opacity(.9);pipe(silver,[s*.097,.354,.04],[s*.097,.354,.04+s*.14],.023);g.opacity(.6);hub(silver,.131*s,.354,.04+s*.14,.015,.074,12);box(acid,.161*s,.354,.04+s*.14,.132,.033,.101);box(ink,.161*s,.374,.04+s*.14,.121,.011,.09,.003);g.opacity(1)
 }
 pipe(red,S,B,.028);pipe(red,S,H,.031);pipe(red,B,[0,.714,-.464],.038);pipe(acid,[0,.689,-.471],[0,.87,-.412],.042);pipe(ink,H,[0,.93,-.401],.028);box(silver,0,.923,-.419,.089,.057,.096)
 pipe(acid,[0,1.027,-.44],[0,1.027,-.44+0.001],.019);pipe(ink,[-.162,1.037,-.44],[.162,1.037,-.44],.014);box(acid,0,1.038,-.44,.216,.063,.061,.015)
 pipe(silver,S,[0,.889,.236],.024);box(ink,0,.899,.201,.181,.074,.303,.035);box(teal,0,.876,.237,.182,.024,.218)
 for(let d of both)for(let j=0;j<25;j++){let u=j/24;hub(j%2?gold:silver,.081,.354-.044*u+d*(.097-.051*u),.04+.508*u,.008,.018,7)}
 for(let i=0;i<6;i++){let a=i*tau/6;pipe(ink,[.081,.354,.04],[.081,.354+.088*Math.sin(a),.04+.088*Math.cos(a)],.011)}
 hub(ink,0,.354,.04,.057,.208);ring(acid,.081,.354,.04,.094,.013);for(let d of both)pipe(silver,[.081,.354+.097*d,.04],[.081,.31+.046*d,.548],.007)
 }
 if(k===3){if(t.gear.rover){g.save().color('#dddcd2').box([-.67,1.48,-.45],[.67,1.64,.8],.06).cylinder([.5,1.6,.52],[.5,2.2,.52],.029,.029,8).color('#ecac33').sphere([.5,2.2,.52],[.34,.1,.34],12);for(let s of [-1,1])for(let z of [-1.26,1.26])g.color('#252631').torus([s*.97,.4,z],[1,0,0],.32,.12,16);g.restore()}
 g.save().color('#ffffff').texture('mars').quad([-.89,.76,2.065,0,0],[.89,.76,2.065,1,0],[.89,.48,2.065,1,1],[-.89,.48,2.065,0,1]).restore()
 if(!t.gear.broken){for(let s of both)pipe(ink,[.62*s,.93,-.84],[.59*s,1.49,-.52],.027);pipe(teal,[-.59,1.49,-.52],[.59,1.49,-.52],.032);for(let i=0;i<6;i++)box(teal,0,1+i*.083,-.8+i*.048,1.17,.014,.012)}
 // Single-seat hillclimb roadster. Carbon tub, separate haunches and blade spoiler
 box(rubber,0,.274,0,1.83,.228,3.83,.085);box(ink,0,.441,0,1.544,.258,3.907,.062)
 box(red,0,.695,-1.311,1.66,.39,1.338,.101);box(red,0,.719,1.22,1.74,.481,1.487,.093)
 box(ink,0,.573,0,.969,.226,1.521,.058);box(ink,0,.931,.284,.599,.75,.179,.068);box(teal,0,1.26,.221,.377,.24,.174,.066)
 pipe(ink,[0,.845,-.766],[0,1.066,-.422],.06);paint(rubber);g.torus([0,1.068,-.422],[0,.42,1],.208,.029,28);pipe(teal,[-.196,1.068,-.422],[.196,1.068,-.422],.031);box(acid,0,1.068,-.407,.099,.099,.066)
 box(ink,0,.926,-.738,.972,.129,.23,.048);box(ink,0,.614,1.96,1.827,.324,.134,.037);box(rubber,0,.489,-1.979,1.768,.23,.097,.032)
 box(ink,0,.245,-1.921,2.079,.082,.47,.036);box(acid,0,.231,-2.139,2.047,.025,.045);box(ink,0,1.327,1.708,2.134,.082,.345,.031);box(teal,0,1.36,1.68,2.15,.027,.065)
 for(let s of both){
 if(s>0||!t.gear.hinged){box(red,.702*s,.613,0,.466,.549,1.752,.083);box(teal,.92*s,.45,0,.101,.079,1.51);}box(ink,.97*s,.294,0,.165,.104,1.96)
 box(acid,.609*s,.89,0,.124,.024,1.456);box(ink,.72*s,.948,-.47,.22,.129,.157,.04);box(teal,.72*s,.955,-.388,.17,.085,.024)
 pipe(ink,[.378*s,.846,.448],[.332*s,1.42,.433],.052);pipe(ink,[.332*s,1.42,.433],[0,1.42,.433],.052);pipe(teal,[.331*s,1.39,.431],[.548*s,.928,1.278],.037)
 for(let z of [-1.248,1.248]){
 let x=.935*s,y=.383
 hub(rubber,x,y,z,.38,.326,36);ring(rubber,x+.118*s,y,z,.327,.055);ring(silver,1.11*s,y,z,.279,.015);hub(ink,1.102*s,y,z,.267,.036);ring(teal,1.124*s,y,z,.248,.012);hub(acid,1.142*s,y,z,.084,.057)
 for(let j=0;j<10;j++){let a=j*tau/10;pipe(j%2?ivory:silver,[1.139*s,y+.077*Math.sin(a),z+.077*Math.cos(a)],[1.127*s,y+.259*Math.sin(a+.28),z+.259*Math.cos(a+.28)],.019,6)}
 box(red,.907*s,.829,z,.464,.217,1.066,.082);box(ink,.915*s,.93,z,.189,.024,.549)
 for(let j=-2;j<=2;j++)box(silver,.915*s,.946,z+j*.093,.164,.018,.033)
 }
 box(ivory,.232*s,.89,-1.285,.141,.012,1.205,0);box(acid,.119*s,.96,1.208,.104,.012,1.246,0)
 box(ink,.695*s,.765,-1.958,.456,.17,.089,.031);light(ivory,[.5*s,.778,-2.005],[.885*s,.778,-2.005],.031)
 for(let j=0;j<3;j++){let x=s*(.486+j*.176);pipe(rubber,[x,.624,1.981],[x,.624,2.05],.092);light('#ff1909',[x,.624,2.04],[x,.624,2.067],.066)}
 box(ink,.53*s,1.105,1.71,.062,.425,.243);box(red,1.064*s,1.344,1.714,.056,.241,.457,.016);box(acid,1.064*s,1.432,1.711,.06,.027,.428)
 for(let j=0;j<4;j++)box(rubber,s*(.134+j*.195),.234,1.821,.038,.216,.508)
 pipe(silver,[.714*s,.37,1.881],[.714*s,.37,2.109],.111);pipe(ink,[.714*s,.37,2.094],[.714*s,.37,2.115],.087)
 }
 box(ivory,0,.612,2.03,.596,.203,.018);box(ink,0,.612,2.04,.555,.171,.018)
 for(let i=-2;i<=2;i++){g.save();g.translate(.091*i,.612,2.052);g.rotate(0,0,-.38);box(i===0?red:acid,0,0,0,.055,.121,.009,0);g.restore()}
 }
},{},textures)}
