# extract.py OUT PACKAGE... : the level BSP of the packages, for judge.cpp. Little-endian: per model: name[64], counts, arrays.
import sys,os,struct
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from me_scene import read_package,fields
import numpy as np
out=open(sys.argv[1],'wb'); models=0
for f in sys.argv[2:]:
    pkg=read_package(Path(f))
    for e in pkg.exports:
        if pkg.class_name(e)!='Model': continue
        o=e.outer if hasattr(e,'outer') else None
        v,r=fields(pkg,e); r.read('7f')
        def bulk(want):
            w,c=r.read('II'); assert w==want or c==0,(f,w,c); return c,bytes(r.take(w*c))
        nv,_=bulk(12); np_,pts=bulk(12); nn,nod=bulk(64)
        if not nn: continue
        r.read('i'); ns=r.u32(); surf=bytes(r.take(56*ns)); nver,ver=bulk(24); r.read('i'); nz=r.u32(); r.take(24*nz); r.read('i'); nh,hul=bulk(4)
        nl=r.read('II'); r.take(nl[0]*nl[1]); outside=r.u32(); linked=r.u32(); assert outside in(0,1) and linked in(0,1),(f,outside,linked)
        # is it the model of a level (outer class Level) or of a brush?
        oc=None
        for a in ('outer','package','owner'):
            if hasattr(e,a) and getattr(e,a)>0: oc=pkg.class_name(pkg.exports[getattr(e,a)-1])
        if oc!='Level': continue
        V=np.frombuffer(ver,'<i4').reshape(-1,6)[:,0]; P=np.frombuffer(pts,'<f4').reshape(-1,3); tri=[]
        for i in range(nn):
            pool,=struct.unpack_from('<i',nod,64*i+16); k=nod[64*i+54]
            if k<3: continue
            q=P[V[pool:pool+k]]; n=np.frombuffer(nod,'<f4',3,64*i)
            for t in range(1,k-1):
                a,b,c=q[0],q[t],q[t+1]; x=np.cross(b-a,c-a)
                if np.dot(x,x)<1e-12: continue
                if np.dot(x,n)<0: b,c=c,b
                tri.append(np.concatenate([a,b,c]))
        T=np.array(tri,'<f4'); models+=1
        out.write(Path(f).stem.encode().ljust(64,b'\0')+struct.pack('<4I',nn,nh,len(T),outside)+nod+hul+T.tobytes())
print(models,'level models')
