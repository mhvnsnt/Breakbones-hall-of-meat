"""Run the retail SM3 tokens in float32. Each test has channel-specific affine curves on all 16 texels."""
from pathlib import Path
import numpy as np
import sys, subprocess, hashlib
r=Path(__file__).parent
d=Path(sys.argv[1]).read_bytes()[0x6a061c8:0x6a061c8+1232]
if hashlib.sha256(d).hexdigest()!='370f80fbe58fdd25929c424cf73ee2d00ebc3c94407c244b32e5d87901c06831':
    raise ValueError('FTdToneMappingPixelShader hash')
seed=int(sys.argv[3],0)
g=np.random.default_rng(seed)
n=16384
x=np.column_stack([g.uniform(lo,hi,(n,count)) for lo,hi,count in
    [(-.1,3,3),(.125,4,1),(.4,2,3),(-.1,.35,3),(.6,2,3),(0,1,1),(1.25,2.75,1),(.1,.8,3),(0,.2,3)]]).astype('<f4')
x[:8,:3]=np.array([-.25,0,.0001,.05,.25,1,1.1,8])[:,None]
x[:8,3:7]=1
x[:8,7:10]=.05
x[:8,10:13]=1
x[:8,13]=0
x[:8,14]=2
def execute(tokens):
    regs={}
    def vec(rgb,w=0):
        return np.column_stack((rgb,np.broadcast_to(w,n))).astype('f')
    def key(t):
        return ((t>>28)&7)|((t>>8)&24),t&2047
    regs[2,0]=vec(x[:,7:10],1-x[:,13])
    regs[2,2]=vec(1/x[:,4:7])
    regs[2,3]=vec(x[:,10:13])
    regs[2,4]=vec(x[:,13:14]*np.array([.3,.59,.11],dtype='f'))
    regs[2,5]=vec(np.ones((n,3)),1/x[:,14])
    regs[2,6]=np.zeros((n,4),'f')
    tex={0:vec(x[:,:3]),1:x[:,[15,18,16,19]],2:vec(x[:,[17,20,17]]),3:vec(np.repeat(x[:,3:4]/64,3,axis=1))}
    def src(t):
        c=regs[key(t)][:,[(t>>(16+2*j))&3 for j in range(4)]]
        return {0:lambda:c,1:lambda:-c,11:lambda:abs(c)}[(t>>24)&15]()
    i=1
    while tokens[i]!=65535:
        op=tokens[i]&65535
        if op==65534:
            i+=1+((tokens[i]>>16)&32767)
            continue
        length=(tokens[i]>>24)&15
        dst,*a=tokens[i+1:i+1+length]
        i+=1+length
        if op==31:continue
        if op==81:
            v=np.broadcast_to(np.array(a,dtype='<u4').view('<f4'),(n,4))
        elif op==66:
            v=tex[a[1]&2047] # single sample, or repeated texels for the affine curve
        else:
            p=[src(t) for t in a]
            if op==1:v=p[0]
            elif op==2:v=p[0]+p[1]
            elif op==4:v=p[0]*p[1]+p[2]
            elif op==5:v=p[0]*p[1]
            elif op==8:v=np.repeat((p[0]*p[1])[:,:3].sum(1,keepdims=True),4,axis=1)
            elif op==11:v=np.maximum(*p)
            elif op==14:v=np.exp2(p[0])
            elif op==15:v=np.log2(p[0])
            else:raise ValueError(op)
        if dst&0x100000:v=np.clip(v,0,1)
        if key(dst) not in regs:regs[key(dst)]=np.zeros((n,4),'f')
        mask=[j for j in range(4) if dst&(1<<(16+j))]
        regs[key(dst)][:,mask]=v[:,mask]
    if i!=len(tokens)-1:raise ValueError('incomplete SM3')
    return regs[8,0][:,:3]
tokens=np.frombuffer(d,'<u4').tolist()
ref=execute(tokens)
actual=np.frombuffer(subprocess.run([sys.argv[2]],input=x.tobytes(),stdout=subprocess.PIPE,check=True).stdout,'<f4').reshape(n,3)
def compare(a,b):
    e=abs(a-b)
    if not np.isfinite(e).all():raise ValueError('nonfinite')
    print('max_error',e.max(),'rejected rows',np.count_nonzero(e.max(1)>2e-5))
    return np.all(e<=2e-5)
print('seed',seed,'rows',n,'fp32, no overlay, affine curves')
if not compare(ref,actual):sys.exit(1)
for name,j,bit in [('omit mul_sat',176,0x100000),('omit abs',189,0x0b000000)]:
    m=tokens.copy()
    m[j]^=bit
    print(name)
    if compare(execute(m),actual):sys.exit(1)
