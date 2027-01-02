import {shapes} from './shapes.js'
const sub=(a,b)=>[a[0]-b[0],a[1]-b[1],a[2]-b[2]],dot=(a,b)=>a[0]*b[0]+a[1]*b[1]+a[2]*b[2],add=(a,b,f)=>[a[0]+b[0]*f,a[1]+b[1]*f,a[2]+b[2]*f]
function closest(p,a,b,c){let ab=sub(b,a),ac=sub(c,a),ap=sub(p,a),d1=dot(ab,ap),d2=dot(ac,ap);if(d1<=0&&d2<=0)return a
 let bp=sub(p,b),d3=dot(ab,bp),d4=dot(ac,bp);if(d3>=0&&d4<=d3)return b
 let vc=d1*d4-d3*d2;if(vc<=0&&d1>=0&&d3<=0&&d1>d3)return add(a,ab,d1/(d1-d3))
 let cp=sub(p,c),d5=dot(ab,cp),d6=dot(ac,cp);if(d6>=0&&d5<=d6)return c
 let vb=d5*d2-d1*d6;if(vb<=0&&d2>=0&&d6<=0&&d2>d6)return add(a,ac,d2/(d2-d6))
 let va=d3*d6-d5*d4;if(va<=0&&d4>=d3&&d5>=d6)return add(b,sub(c,b),(d4-d3)/(d4-d3+d5-d6||1))
 let h=1/(va+vb+vc||1);return add(add(a,ab,vb*h),ac,vc*h)}
const mesh=shapes.map(([v,f])=>{let a=[];for(let i=0;i<f.length;i+=3){let t=[v[f[i]],v[f[i+1]],v[f[i+2]]];a.push([...t,...[0,1,2].flatMap(j=>[Math.min(...t.map(q=>q[j])),Math.max(...t.map(q=>q[j]))])])}return a})
export function contour(n,i,x,z,label,push){let p=[n.p[0]-x,n.p[1],n.p[2]-z],r=n.r,best=r*r,out
 for(let t of mesh[i]){if(p[0]+r<t[3]||p[0]-r>t[4]||p[1]+r<t[5]||p[1]-r>t[6]||p[2]+r<t[7]||p[2]-r>t[8])continue;let d=sub(p,closest(p,t[0],t[1],t[2])),l=dot(d,d);if(l<best&&l>1e-13){best=l;out=d}}
 if(out){let l=Math.sqrt(best);push(n,out[0]/l,out[1]/l,out[2]/l,r-l,label)}}
import {mesh as gearMesh} from './gear.js'
const cache=new Map()
function crosses(a,b,c,d,e){let u=sub(d,c),v=sub(e,c),w=sub(b,a),p=sub(a,c),cross=(a,b)=>[a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]],h=cross(w,v),det=dot(u,h);if(Math.abs(det)<1e-11)return false;let x=dot(p,h)/det;if(x<0||x>1)return false;let q=cross(p,u),y=dot(w,q)/det,f=dot(v,q)/det;return y>=0&&x+y<=1&&f>=0&&f<=1}
export function gearHit(g,i,x,z){let id=g.gear.kind,verts=cache.get(id);if(!verts){verts=[];cache.set(id,verts);gearMesh({bare:true,lod:0,surfaces:{},textures:{},vertex:(x,y,z)=>verts.push([x,y,z])},0,g)}
 let best=null,depth=0,sy=Math.sin(g.rotation.y),cy=Math.cos(g.rotation.y),scale=g.size?.x||1;let S=Math.sin(g.rotation.z),C=Math.cos(g.rotation.z),A=Math.sin(g.rotation.x),B=Math.cos(g.rotation.x),p=g.at
 function move([u,v,w]){let y=u*S+v*C;let dx=u*C-v*S,dz=A*y+B*w;return [(cy*dx+sy*dz)*scale+p.x-x,(B*y-A*w)*scale+p.y,(cy*dz-sy*dx)*scale+p.z-z]}
 for(let j=0;j<verts.length;j+=3){let a=move(verts[j]),b=move(verts[j+1]),c=move(verts[j+2]),l=Math.min(a[0],b[0],c[0]),r=Math.max(a[0],b[0],c[0]),m=Math.min(a[1],b[1],c[1]),n=Math.max(a[1],b[1],c[1]),f=Math.min(a[2],b[2],c[2]),h=Math.max(a[2],b[2],c[2]);if(l>.75||r<-.75||m>1.49||n<0||f>.75||h<-.75)continue
 for(let t of mesh[i]){if(l>t[4]||r<t[3]||m>t[6]||n<t[5]||f>t[8]||h<t[7])continue;let [u,v,w]=t;if(crosses(a,b,u,v,w)||crosses(b,c,u,v,w)||crosses(c,a,u,v,w)||crosses(u,v,a,b,c)||crosses(v,w,a,b,c)||crosses(w,u,a,b,c)){
 let U=sub(v,u),V=sub(w,u),N=[U[1]*V[2]-U[2]*V[1],U[2]*V[0]-U[0]*V[2],U[0]*V[1]-U[1]*V[0]],L=Math.hypot(...N);if(L<1e-9)continue
 let sign=dot(N,sub([p.x-x,p.y,p.z-z],u))<0?-1:1;N=N.map(q=>q*sign/L);let d=.002-Math.min(...[a,b,c].map(q=>dot(sub(q,u),N)));if(d>depth){depth=d;best=[...N,d]}
 }}}
 return best}
// Support vertices of the loose ride. Sphere is broad phase only.
export function supports(g,boxes,r){let p=g.at,id=g.gear.kind,pts=g.samples
 if(!pts){let vs=cache.get(id);if(!vs){vs=[];gearMesh({bare:true,lod:0,surfaces:{},textures:{},vertex:(x,y,z)=>vs.push([x,y,z])},0,g);cache.set(id,vs)}let unique=new Map;for(let v of vs)unique.set(v.join(),v);pts=g.samples=[...unique.values()]}
 let A=Math.sin(g.rotation.x),B=Math.cos(g.rotation.x),C=Math.cos(g.rotation.z),S=Math.sin(g.rotation.z),X=Math.sin(g.rotation.y),Z=Math.cos(g.rotation.y),q=g.size?.x||1,d=0,hit=null
 let nearBoxes=boxes.filter(([x,z,w,h,l])=>p.y<h+r&&Math.abs(p.x-x)<w+r&&Math.abs(p.z-z)<l+r)
 function take(k,x,y,z){if(k>d){d=k;hit=[x,y,z,k]}}
 for(let [a,b,c] of pts){let u=a*C-b*S,v=a*S+b*C,j=A*v+B*c,x=p.x+(Z*u+X*j)*q,y=p.y+(B*v-A*c)*q,z=p.z+(Z*j-X*u)*q
 take(Math.abs(x)-8,-Math.sign(x),0,0);take(-95-z,0,0,1);take(-y,0,1,0)
 if(z>=-16&&p.y>14){let s=z<-10?.3:0,k=1/Math.hypot(1,s);take((18-s*(z+10)-y)*k,0,k,s*k)}
 for(let [cx,cz,w,h,l] of nearBoxes){let dx=w-Math.abs(x-cx),dz=l-Math.abs(z-cz),dy=h-y;if(dx<0||dz<0||dy<0)continue
 if(dy<=dx&&dy<=dz)take(dy,0,1,0);else if(dx<=dz)take(dx,x>=cx?1:-1,0,0);else take(dz,0,0,z>=cz?1:-1)}
 }return hit}
