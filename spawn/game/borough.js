import {build,material} from 'lib/mesh'
export {attributes} from 'lib/mesh'
export const local=true,schema={id:'u8'},surfaces={stone:'cdn/texture-stone.png.pbr.json'},shader=material(surfaces,{},0)
export const colors=['#eaff30','#42ebdc','#ff7545','#fadc47','#a666fc','#ed5942','#fe52d8','#99daff']
export function mesh(m,l,t){build(m,g=>{let i=t.borough.id,c=colors[i],dark='#191f34';function box(x,y,z,w,h,d,k){g.color(k).box([x-w/2,y-h/2,z-d/2],[x+w/2,y+h/2,z+d/2],.035)}
 for(let side of [-1,1]){let x=side*6;g.color(c).cylinder([x,1.04,-1.6],[x,1.04,1.6],.046,.046,10);for(let z of [-1.5,1.5])g.color(dark).cylinder([x,0,z],[x,1.04,z],.065,.065,8)}g.surface('stone',4);box(0,-.32,0,17,.6,24,'#636179');g.surface(null)
 for(let s of [-1,1]){g.save();for(let z of [-9,9])box(s*8,.31,z,.34,.62,6,dark);g.restore();for(let j=-10;j<12;j+=4){if(Math.abs(j)<5)continue;box(s*3,.012,j,.105,.026,2,'#ffebb0');box(s*7.6,2,j,.12,4,.12,dark);g.emissive(c,2);box(s*7.6,4,j,.25,.24,.25,c);g.emissive('#000',0)}
 if(!i){for(let j=-9;j<12;j+=6){if(Math.abs(j)<6)continue;box(s*11,2,j,5,4,5.7,dark);box(s*11,4.1,j,6,.24,6,c);for(let k=0;k<9;k++)box(s*8.45,2,j-2+k*.5,.15,3,.17,'#8896a0')}}
 if(i===1){for(let z of [-9,0,9]){g.color('#189898').tube(Array.from({length:19},(_,k)=>[9*Math.cos(k*Math.PI/18),10*Math.sin(k*Math.PI/18),z]),.32,8);for(let k=0;k<4;k++)box(s*10,k+.2,z,3,.86,7,k%2?dark:c)}}
 if(i>2){for(let j=-10;j<12;j+=4){if(Math.abs(j)<6)continue;let h=2+(j+10)*.3+i%3;box(s*10,h/2,j,4,h,3.9,i===7?'#becdde':dark);for(let k=1;k<h;k+=1)box(s*7.99,k,j,.06,.22,3.6,c);if(i===3||i===7)g.color(c).sphere([s*10,h,j],2,10);if(i===4||i===6)box(0,h+6,j,20,.24,.42,c)}}
 if(i===2){for(let j=-9;j<=9;j+=18){g.color('#87332c').cylinder([s*12,0,j],[s*12,15,j],3,2,16);for(let k=1;k<15;k+=3)g.color(c).torus([s*12,k,j],[0,1,0],3-k*.06,.16,20)}}}
 g.color(c).emissive(c,.55).torus([0,.065,0],[0,1,0],1.75,.084,36);for(let s of [-1,1])g.cylinder([0,2.45,0],[s*.45,2.94,0],.07,.07,8)
})}
