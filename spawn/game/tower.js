import {build,material} from 'lib/mesh'
export {attributes} from 'lib/mesh'
export const schema={n:'u8',tier:'u8'}
export const local=true
let a=new OffscreenCanvas(512,512),p=a.getContext('2d')
p.scale(1,.5);p.fillStyle='#243245';p.fillRect(0,0,512,512)
for(let j=0;j<20;j++)for(let i=0;i<10;i++){
 let x=i*51,y=j*51,k=Math.sin(617*i+113*j)
 p.fillStyle=k>.89?'#ffcd83':j%5===0?'#394964':'#72889c';p.fillRect(x,y,46,38)
 let lit=k>.74
 let glow=p.createLinearGradient(x,y,x,y+39);glow.addColorStop(0,lit?'#ffe8ae':'#829bb9');glow.addColorStop(.75,lit?'#ec9554':'#425777');glow.addColorStop(1,'#253245');p.fillStyle=glow;p.fillRect(x,y,46,38)
 if(k<-.28){p.fillStyle='#17223970';p.fillRect(x,y,46,15-17*k);p.fillStyle='#bfd0ef35';for(let k=0;k<6;k++)p.fillRect(x,y+3+2*k,46,1)}
 if(lit){p.fillStyle='#43323c';p.fillRect(x+7,y+29,30,9);p.fillRect(x+22,y+18,10,14);p.fillStyle='#fff6dc';p.fillRect(x+6,y+4,30,2)}
 p.fillStyle='#ffffff33';p.fillRect(x,y,46,7);p.fillStyle='#23314799';p.fillRect(x+19,y,2,38)
}
export const bounds=520,instances=24
let rows=[[],[],[]];for(let i=0;i<4;i++)for(let j=0;j<9;j++)for(let s of [-1,1]){let h=14+i*8+((i*23+j*37+(s+1)*17)%39);rows[(j+i+(s+1))%3].push(s*(32+i*24+Math.sin(j*31)*4),h/2,20-j*22-i*4,0,14+3*Math.sin(j*17),h,15+2*Math.sin(i+j),0)}
export const buffers={skyBlocks:new Float32Array(rows.flat())}
export const textures={pane:{source:a}},shader=`var<storage,read> skyBlocks:array<vec4f>;`+material({},textures,0,{vertex:`
 let slot=(u32(tower_n(k))*24u+blockNumber)*2u;
 let ctr=skyBlocks[slot].xyz; let dim=skyBlocks[slot+1u].xyz;
 c.at=ctr+dim*v.at;
 let d=distance(camera.at,ctr);let to=ctr-camera.at;
 let farFade=smoothstep(60.,140.*max(.55,camera.detail),d);
 if(d>500. || dot(to,camera.forward)< -length(dim)*.85){c.at=ctr;return c;} if(abs(v.at.x)>.495 || abs(v.at.z)>.495){c.at=mix(c.at,ctr+dim*clamp(v.at,vec3f(-.486),vec3f(.486)),farFade);}
 `,fragment:`
 let eyeRay=normalize(c.at-camera.at);let glaze=reflect(eyeRay,c.normal);
 let glass=smoothstep(.042,.16,s.color.b);let office=smoothstep(.16,.4,s.color.r-s.color.b);
 if(camera.detail>.45 && distance(camera.at,c.at)<165.){s.color=mix(s.color,s.color*.65+environment(glaze)*.22,glass);}s.emissive+=office*vec3f(1.6,.63,.19);s.roughness=.28;
 `}).replace("fn vertex(v: VertexInput, k: Thing)","fn vertex(v: VertexInput, k: Thing, blockNumber:u32)")
export function mesh(m,l,t){build(m,g=>{
 let n=t.tower.n;if(t.tower.tier===3)return
 g.color(null).texture('pane').box([-.49,-.5,-.49],[.49,.5,.49]);g.texture(null);if(t.tower.tier===2)return
 g.color('#defaff').box([-.5,.499,-.5],[.5,.51,.5]);g.color('#374157').box([-.32,.51,-.32],[.23,.56,.18]);
 if(t.tower.tier===1)return;for(let i=0;i<5;i++){let y=i*.2-.496;g.color('#26354b').box([-.503,y,-.503],[.503,y+.009,.503]);g.color('#7c8ba0').box([-.502,y+.009,-.502],[.502,y+.012,.502])}
 for(let j of [-1,1])for(let d of [-1,1])g.color('#586a80').box([j*.48-.021,-.5,d*.48-.021],[j*.48+.021,.5,d*.48+.021])
 if(n===0){g.color('#343447').cylinder([.21,.51,.22],[.21,.643,.22],.126,.126,16);for(let h of [.54,.605,.64])g.color('#bc775a').cylinder([.21,h,.22],[.21,h+.005,.22],.13,.13,16);g.color('#354056').cylinder([.21,.645,.22],[.21,.68,.22],.14,.018,16)}
 if(n===2){g.color('#344766').box([-.39,.5,-.39],[.39,.592,.39]);g.color('#233148').box([-.29,.59,-.29],[.29,.669,.29]);g.emissive('#ff9355',.85).box([-.3,.655,-.3],[.3,.66,.3]);g.emissive('#000',0)}
 if(n===1){g.box([-.003,.51,-.003],[.003,.76,.003]);g.emissive('#ff4e29',3).box([-.01,.76,-.01],[.01,.768,.01])}
 if(n===2)for(let j=-2;j<=2;j++)g.color('#96afbd').box([j*.23,-.5,.48],[j*.23+.025,.51,.51])
})}
