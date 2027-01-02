import {shapes} from './shapes.js'
import {props} from './field.js'
let data=[],ranges=[]
for(let i=0;i<props.length;i++){let [v,f]=shapes[i],[x,z]=props[i],start=data.length/4;for(let k of f)data.push(v[k][0]+x,v[k][1],v[k][2]+z,0);ranges.push([start,data.length/4])}
export const buffers={fabricFaces:new Float32Array(data)}
export const cloth=`var<storage,read> fabricFaces:array<vec4f>;
fn guardCloth(p:vec3f,r:vec3f)->vec3f{
 var out=p;
 ${props.map(([x,z,w,h,d],i)=>`if(abs(r.x-(${x}))<${w+2.5}&&abs(r.z-(${z}))<${d+2.5}&&r.y<${h+2.5}){out=clothSide(wrapFabric(out,r,${ranges[i][0]}u,${ranges[i][1]}u),r,vec3f(${x},${h/2},${z}),${ranges[i][0]}u,${ranges[i][1]}u);}`).join('\n')}
 return out;
}
// A common supporting plane for all dressed triangles, including a face
// spanning the entire prop with none of its corners inside.
fn clothSide(p:vec3f,r:vec3f,center:vec3f,start:u32,finish:u32)->vec3f{
 var n=normalize(r-center+vec3f(0.,.0001,0.));
 if(n.y<0.){n=normalize(vec3f(n.x,.001,n.z));}
 var support=-1.e6;
 for(var i=start;i<finish;i++){support=max(support,dot(n,fabricFaces[i].xyz));}
 return p+n*max(0.,support+.009-dot(n,p));
}
fn wrapFabric(p:vec3f,r:vec3f,start:u32,finish:u32)->vec3f{
 let dir=p-r;var extent=1.;
 for(var i=start;i<finish;i+=3u){let a=fabricFaces[i].xyz;let b=fabricFaces[i+1u].xyz-a;let c=fabricFaces[i+2u].xyz-a;let n=cross(b,c);let den=dot(dir,n);if(abs(den)<.0000001){continue;}
 let f=dot(a-r,n)/den;if(f<0.||f>extent+.03){continue;}
 let h=cross(dir,c);let u=dot(r-a,h)/(-den);let v=dot(dir,cross(r-a,b))/(-den);if(min(u,v)>=-.001&&u+v<=1.001){extent=min(extent,max(0.,f-.014*length(n)/abs(den)));}}
 return r+dir*extent;
}`
