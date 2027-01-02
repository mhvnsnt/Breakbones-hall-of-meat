# record.py MirrorsEdge.exe : rows for test_bsp_check.cpp, answers of the PC code on solids made here
import struct,random,math,sys
import os
exec(open(os.path.join(os.path.dirname(os.path.abspath(__file__)),'emu.py')).read().split('data=open')[0])
random.seed(4); F=lambda *v: struct.pack('<%df'%len(v),*v)
def unit(v): l=math.sqrt(sum(a*a for a in v)); return tuple(a/l for a in v)
r3=math.sqrt(.75)
solids={'block':([(-1,0,0,0),(1,0,0,128),(0,-1,0,0),(0,1,0,64),(0,0,-1,0),(0,0,1,256)],(0,0,0,128,64,256)),
 'ramp':([(-1,0,0,0),(1,0,0,200),(0,-1,0,0),(0,1,0,100),(0,0,-1,0),(*unit((-1,0,2)),0)],(0,0,0,200,100,100)),
 'turned wall':([(*unit((3,4,0)),16),(*unit((-3,-4,0)),16),(*unit((4,-3,0)),150),(*unit((-4,3,0)),150),(0,0,-1,0),(0,0,1,240)],(-132.8,-102.8,0,132.8,102.8,240))}
rows=[]; q=D
for si,(name,(pl,bb)) in enumerate(solids.items()):
    m=q; n=m+0x600; h=n+0x400; q+=0x2000; k=len(pl)
    for i,p in enumerate(pl): u.mem_write(n+64*i,F(*p)+I(0,0,0,0,0,i+1 if i+1<k else -1,-1,-1,0 if i+1==k else -1)+bytes([0,0,4,0])+I(0,0))
    u.mem_write(h,I(*range(k),-1)+F(*bb)); u.mem_write(m+0x40,I(n,k,k)); u.mem_write(m+0x90,I(h,k+7,k+7)); u.mem_write(m+0x578,I(1))
    want={'zero':5,'before':3,'later':5,'miss':5}; tries=0
    while any(want.values()) and tries<200000:
        tries+=1; ext=random.choice([(30,30,90),(30,30,61),(2,2,2)]); s=[random.uniform(bb[a]-ext[a]*1.3,bb[a+3]+ext[a]*1.3) for a in range(3)]
        d=random.choice([(0,0,58),(0,0,-20),(random.uniform(-1,1)*20,random.uniform(-1,1)*20,0),(random.uniform(-60,60),random.uniform(-60,60),random.uniform(-60,60))])
        s=[round(v*4)/4 for v in s]; d=[round(v*4)/4 for v in d]; e=[a+b for a,b in zip(s,d)]
        if not any(d): continue
        u.mem_write(H,b'\0'*0x100); u.mem_write(H+0x20,F(1.)); sp=S+0xf0000; u.mem_write(sp,I(T,H,0,0)+F(*e)+F(*s)+F(*ext)+I(0x26ce)); u.reg_write(UC_X86_REG_ESP,sp); u.reg_write(UC_X86_REG_ECX,m)
        raw=[2.]; 
        def note(uc,a,z,x): raw[0]=struct.unpack('<f',uc.mem_read(H+0x20,4))[0]
        hk=u.hook_add(UC_HOOK_CODE,note,begin=0xf0c388,end=0xf0c388); u.emu_start(0xf0c3b0,T,count=3000000); u.hook_del(hk)
        hit=u.reg_read(UC_X86_REG_EAX)==0; t,=struct.unpack('<f',u.mem_read(H+0x20,4)); nn=struct.unpack('<3f',u.mem_read(H+0x14,12))
        inside=all(sum(p[a]*s[a] for a in range(3))-p[3]<sum(abs(p[a])*ext[a] for a in range(3)) for p in pl)
        kind='miss' if not hit else 'before' if raw[0]<0 else 'zero' if t==0 else 'later'
        if kind=='miss' and not inside: continue   # the interesting misses are those that start inside
        if not want.get(kind): continue
        want[kind]-=1; rows.append((si,s,e,ext,hit,raw[0],t,nn,kind))
    print(name,'left',want,file=sys.stderr)
g=lambda v: repr(struct.unpack('<f',struct.pack('<f',v))[0]) if 0 else (('%.9g'%v)+('' if any(c in '%.9g'%v for c in '.e') else '.')+'f')
for si,s,e,x,hit,raw,t,nn,k in rows: print('    {%d, {%s}, {%s}, {%s}, %s, %s, %s, {%s}},%s'%(si,*[', '.join(g(a) for a in v) for v in (s,e,x)],'true' if hit else 'false',g(raw if hit else 2.),g(t if hit else 1.),', '.join(g(a) for a in (nn if hit else (0,0,0))),''))
