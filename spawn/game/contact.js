// One crank for shoe, pedal, pin and arm. Positive X = rider's right.
export const stroke=`
fn bbStroke(side: f32, g: Thing) -> vec2f {
 let a=gear_crank(g);
 return .14*side*vec2f(sin(a),cos(a));
}`
// The last fitting pass is done on the posed surface, including fingers, hair,
// toes and hanging fabric. Not inferred from just the sizes of the hit spheres.
export const fitRider=`
fn bbSoft(d:f32)->f32{return .5*(d+sqrt(d*d+.000625));}
fn bbHalf(p:vec3f,face:vec4f)->vec3f {return p+face.xyz*bbSoft(face.w-dot(face.xyz,p));}
// One convex cell for the ENTIRE mesh, never different faces per vertex.
// Other obstacles are separated by parallel z slabs. The center gap between
// paired bumpers is bounded from both sides. No dependency on cloth radius.
fn bbRow(v:vec3f,r:vec3f,z:f32,halfDepth:f32,x:f32,width:f32,h:f32,paired:bool,face:vec4f)->vec3f{
 var p=v;
 if(abs(r.z-z)>halfDepth+1.68){
  let side=select(-1.,1.,r.z>z);
  p.z=z+side*max(halfDepth+.014,(p.z-z)*side);return p;
 }
 if(paired){
  if(r.x>0.){p.x=max(p.x,-x+width+.014);}else{p.x=min(p.x,x-width-.014);}
 }
 let center=select(x,-x,paired && r.x<=0.);
 let delta=r.x-center;
 if(abs(delta)>width+1.36){
  let side=select(-1.,1.,delta>0.);p.x=center+side*max(width+.014,(p.x-center)*side);return p;
 }
 // Support plane from the solver, or a common face for flight / missing samples.
 if(dot(face.xyz,face.xyz)>.9 && abs(r.z-z)<=halfDepth+1.68 && abs(delta)<width+1.36 && r.y<h+2.){
  let support=face.x*center+abs(face.x)*width+face.y*h+face.z*z+abs(face.z)*halfDepth;
  if(abs(face.w-support-.014)<.002){
   var result=bbHalf(p,face);
   // Keep the wall constraint after projection, reapply remaining normal
   // along y/z (side clearance is guaranteed for pure x faces).
   result.x=clamp(result.x,-7.978,7.978);
   let axis=vec3f(0.,face.y,face.z);
   return result+axis*max(0.,face.w-dot(face.xyz,result))/max(.00001,dot(axis,axis));
  }
 }
 if(r.y>=h || (abs(delta)<width && abs(r.z-z)<halfDepth)){p.y=h+.014+bbSoft(p.y-h-.014);}
 else if(abs(delta)-width>abs(r.z-z)-halfDepth){let side=select(-1.,1.,delta>0.);p.x=center+side*max(width+.014,(p.x-center)*side);}
 else{let side=select(-1.,1.,r.z>z);p.z=z+side*max(halfDepth+.014,(p.z-z)*side);}
 return p;
}
fn avatarAt(at: vec3f, k: Thing, rest: vec3f, worn: f32) -> vec3f {
 var p=avatarBreathes(at,k,rest);
 if(walk_level(k)<.5){return p;}
 if(walk_mode(k)==2. && walk_phase(k)<1.5 && rest.y<.36){
  let g=walk_ride(k);
  if(has(g)){
   let side=select(-1.,1.,rest.x<0.);
   let pedal=vec3f(.161*side,vec2f(.3795,.04)+bbStroke(side,g));
   // Flat bottom tread; blend the fixed shoe progressively into the bent shin.
   let foot=vec3f(.107*sign(rest.x)-rest.x,max(0.,rest.y+.007),.065-rest.z)*1.059;
   let sole=vec3f(at_x(g),at_y(g),at_z(g))+rotate(pedal+foot,g);
   p=mix(sole,p,smoothstep(.125,.36,rest.y));
  }
 }
 if(walk_phase(k)==3.){
  p.y-=.052*(1.-smoothstep(.3,1.5,at_y(k)));
 }
 let r=vec3f(at_x(k),at_y(k),at_z(k));
 // Bound outlying accessories as well. Rows are >= 10 m apart.
 p=clamp(p,r-vec3f(2.35),r+vec3f(2.35));
 if(r.z>= -16. || (r.z> -18.4 && r.y>=19.8)){
  p.y=max(p.y,18.009+.30*max(0.,-10.-p.z));
 }else{p.z=min(p.z,-16.02);}
 p.x=clamp(p.x,-7.978,7.978);p.z=max(p.z,-94.98);p.y=.006+bbSoft(p.y-.006);
 if(r.y<4.1){
  let i=clamp(round((r.z+57.)/12.),-1.,1.);
  let front=r.z> -67.;
  p=bbRow(p,r,-57.+12.*i,3.,-5.*i,2.,.2,false,walk_padFace(k));
  p=bbRow(p,r,select(-79.,-55.,front),1.,select(2.8,5.,front),1.,1.6,true,walk_guard(k));
 }
 return p;
}`
