# emu.py MirrorsEdge.exe MODELS CASES : (needs unicorn and pefile) UModel::LineCheck (0x00f0c3b0) of the PC program on the same models and boxes
import struct,sys,time,pefile
from unicorn import *; from unicorn.x86_const import *
pe=pefile.PE(sys.argv[1],fast_load=True); B=pe.OPTIONAL_HEADER.ImageBase; raw=open(sys.argv[1],'rb').read()
D,S,T,H=0x30000000,0x40000000,0x50000000,0x60000000
u=Uc(UC_ARCH_X86,UC_MODE_32); u.mem_map(0,0x10000); u.mem_map(B,0x2400000)
for s in pe.sections: u.mem_write(B+s.VirtualAddress,raw[s.PointerToRawData:s.PointerToRawData+s.SizeOfRawData])
u.mem_map(D,0x800000); u.mem_map(S,0x100000); u.mem_map(T,0x1000); u.mem_map(H,0x1000); u.mem_write(T,b'\xf4')
u.mem_write(0x5a5490,b'\x8b\x44\x24\x04\xc2\x04\x00'); u.mem_write(0x5a5350,b'\xd9\xee\xc3')   # the inverse and the determinant of the owner's matrix: there is no owner
I=lambda *v: struct.pack('<%di'%len(v),*v)
data=open(sys.argv[2],'rb').read(); p=0; q=D; models=[]
while p<len(data):
    name=data[p:p+64].rstrip(b'\0').decode(); nn,nh,nt,out=struct.unpack_from('<4I',data,p+64); p+=80
    m=q; q+=0x600; n=q; u.mem_write(n,data[p:p+64*nn]); q+=64*nn; p+=64*nn; h=q; u.mem_write(h,data[p:p+4*nh]); q+=4*nh+16; p+=4*nh+36*nt
    u.mem_write(m+0x40,I(n,nn,nn)); u.mem_write(m+0x90,I(h,nh,nh)); u.mem_write(m+0x578,I(out)); models.append((name,m)); q=(q+63)&~63
cases=open(sys.argv[3],'rb').read(); size=60; n=len(cases)//size; bad=0; t=time.time(); worst=0; same=0; hits=0
for k in range(n):
    c=cases[k*size:(k+1)*size]; mi,=struct.unpack_from('<i',c); s,e,x=c[4:16],c[16:28],c[28:40]; hit,=struct.unpack_from('<i',c,40); ours=struct.unpack_from('<4f',c,44)
    u.mem_write(H,b'\0'*0x100); u.mem_write(H+0x20,struct.pack('<f',1.)); sp=S+0xf0000
    u.mem_write(sp,I(T,H,0,0)+e+s+x+I(0x26ce)); u.reg_write(UC_X86_REG_ESP,sp); u.reg_write(UC_X86_REG_ECX,models[mi][1])
    u.emu_start(0xf0c3b0,T,count=3000000); assert u.reg_read(UC_X86_REG_EIP)==T,hex(u.reg_read(UC_X86_REG_EIP))
    pc=u.reg_read(UC_X86_REG_EAX)==0; r=u.mem_read(H,0x4c); nrm=struct.unpack_from('<3f',r,0x14); tm,=struct.unpack_from('<f',r,0x20); hits+=pc
    if pc!=bool(hit) or (pc and (abs(tm-ours[0])>1e-6 or max(abs(a-b) for a,b in zip(nrm,ours[1:]))>1e-6)):
        bad+=1
        if bad<=6: print(models[mi][0],'case',k,struct.unpack('<9f',s+e+x),'PC',pc,tm,nrm,'ours',bool(hit),ours)
    elif pc: same+=struct.pack('<4f',tm,*nrm)==struct.pack('<4f',*ours); worst=max(worst,abs(tm-ours[0]))
print(f'{n} cases, PC hits {hits}, other answers {bad}; of the equal hits {same} have every bit, largest time difference {worst:g}; {time.time()-t:.0f} s')
