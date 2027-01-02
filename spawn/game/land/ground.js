export const textures={streetC:{source:'cdn/value.412598f9cfa046ff222a76ecd66fde576e42f5141938ffe3be2e2c0e9082e5c8.jpg'},streetN:{source:'cdn/value.2dce239d12302f29d57ad92fe92377ca0533a17628a535a5d07677c10884617e.jpg'},streetR:{source:'cdn/value.5f0f9ee453565de9fdf838140a425f59b215ca3c87a3c269e39247d6f688c13f.jpg'}}
export const onRoad=having("walk","at")
export const surfaces={road:'cdn/texture-worn-cold-gray-city-asphalt-with-fine-gravel.png.pbr.json'}
export function column(x,z){return Math.max(0,Math.abs(x)-130)*.25}
export function land(x,y,z,c){return c-y}
export function lies(){return [1]}
export const dye=[.17,.2,.24]
export const shader=`
fn fragment(c:VertexOutput)->Lit{
 let a=surface(road,c,4.);
 let x=abs(c.at.x); let z=-c.at.z;
 let stripe=max(1.-smoothstep(.04,.08,abs(x-6.95)), (1.-smoothstep(.045,.085,abs(x-3.45)))*step(.56,fract(z*.25)));
 let tick=step(6.98,x)*step(.9,fract(z))*step(x,7.25+.65*step(.97,fract(z*.2)));
 let ink=mix(vec3f(.09,.13,.16),vec3f(.012,.026,.04),step(7.15,x));
 let print=mix(ink,vec3f(.88,.94,.79),stripe);
 let paint=mix(print,vec3f(.93,.99,.02),tick);
 let a1=abs(vec2f(x-5.,z-55.));let a2=abs(vec2f(x-2.8,z-79.));
 let dc=min(max(a1.x,a1.y),max(a2.x,a2.y))-1.;
 let q=clamp(round((z-57.)/12.),-1.,1.);
 let p=abs(vec2f(c.at.x-5.*q,z-57.-12.*q))-vec2f(2.,3.);
 let shadow=min(8.-x,min(dc,max(p.x,p.y)*2.));
 let ao=mix(.17,1.,smoothstep(-.09,.91,shadow));
 if(abs(c.at.x)<8.5 && c.at.z< -14.){
 for(var i=0u;i<onRoad_count();i++){
  let k=onRoad_k(i);let dy=at_y(k);
  if(dy<1.8){let gap=c.at.xz-vec2f(at_x(k),at_z(k));ao*=1.-.68*exp(-dot(gap,gap)*2.94)*(1.-smoothstep(.26,1.8,dy));}
 }
 }
 let uv=c.at.xz*.29;let grain=streetC(fract(uv)).rgb;var n=a.normal;var rough=.73;
 if(camera.detail>.48){let nm=streetN(fract(uv)).xy; n=normalize(n+vec3f(nm.x-.215,0.,.215-nm.y)*1.7);rough=.45+.52*streetR(fract(uv)).r;}
 for(var j=0u;j<onRoad_count();j++){let h=onRoad_k(j);if(player(h)==me() && walk_rain(h)>0.){rough=mix(.08,.34,smoothstep(.032,.096,grain.r));}}
 return Lit(paint*ao*(.38+6.2*grain),c.at,n,rough,0.,vec3f(0.));
}`
