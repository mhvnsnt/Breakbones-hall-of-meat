"""Compare the CPU exposure routine, from its entry to ret 14h, with the compiled portable implementation."""
from pathlib import Path
import hashlib,random,struct,subprocess,sys,math,itertools
import pefile
from unicorn import Uc,UC_ARCH_X86,UC_MODE_32
from unicorn.x86_const import UC_X86_REG_ECX,UC_X86_REG_ESP,UC_X86_REG_EIP,UC_X86_REG_FPCW
exe=Path(sys.argv[1])
if hashlib.sha256(exe.read_bytes()).hexdigest()!='58de3df21f40e9953e00be92f7749097832bad02e5b657d8485cdb61f360a3dd':
    raise ValueError('EXE hash')
seed=int(sys.argv[3],0)
pe=pefile.PE(str(exe),fast_load=True)
base=pe.OPTIONAL_HEADER.ImageBase
entry=base+0xed0780
fn=pe.get_data(0xed0780,0x1af)
print('exposure',hex(entry),'seed',seed,'code_sha256',hashlib.sha256(fn).hexdigest())
if fn[-3:]!=bytes.fromhex('c21400'):raise ValueError('return')
u=Uc(UC_ARCH_X86,UC_MODE_32)
u.mem_map(base,(pe.OPTIONAL_HEADER.SizeOfImage+4095)&~4095)
for section in pe.sections:u.mem_write(base+section.VirtualAddress,section.get_data())
obj=0x4000000
sp,ret,result=obj+0x2000,obj+0x3000,obj+0x4000
u.mem_map(obj,0x5000)
# The caller stores the x87 result to binary32. No calls or hooks inside the EXE.
u.mem_write(ret,bytes.fromhex('d91d')+struct.pack('<I',result))
u.reg_write(UC_X86_REG_FPCW,0x37f)
def retail(row):
    u.mem_write(obj+0x38,row[:20])
    u.mem_write(sp,struct.pack('<I',ret)+row[20:])
    u.reg_write(UC_X86_REG_ECX,obj)
    u.reg_write(UC_X86_REG_ESP,sp)
    u.emu_start(entry,ret+6,count=160)
    if u.reg_read(UC_X86_REG_EIP)!=ret+6 or u.reg_read(UC_X86_REG_ESP)!=sp+24:
        raise RuntimeError('did not return')
    return struct.unpack('<f',u.mem_read(result,4))[0]
def cases():
    for (lo,hi),light,last,dt in itertools.product([(.5,1.5),(1,.7),(.85,1.65),(.05,3),(1,1)],
            [0.,1e-8,1e-7,.25,1.,5000.,8000.,math.nan],[0.,.0625,1.,4.,36.],[0.,1/60,1/30,.5,1.,2.]):
        yield (1,3.5,4.5,hi,lo,light,light,light,last/64,dt)
    randomizer=random.Random(seed)
    f=randomizer.uniform
    for _ in range(8192):
        yield (f(.1,2),f(0,5),f(0,6),f(.3,4),f(.1,1.5),*(10**f(-8,4) for _ in range(3)),f(0,16)/64,10**f(-4,.2))
rows=[struct.pack('<10f',*c) for c in cases()]
ref=[retail(a) for a in rows]
def compare(path):
    out=subprocess.run([path],input=b''.join(rows),stdout=subprocess.PIPE,check=True).stdout
    got=struct.unpack('<%df'%len(rows),out)
    off=[i for i,(r,c) in enumerate(zip(ref,got)) if r!=c]
    print(Path(path).name,'rows',len(rows),'different_float32',len(off),'max_abs',max(abs(c-r) for c,r in zip(got,ref)))
    if off:
        i=off[0]
        print('first difference',i,struct.unpack('<10f',rows[i]),ref[i],got[i])
    return len(off)
if compare(sys.argv[2]):sys.exit(1)
for mutation in sys.argv[4:]:
    if not compare(mutation):raise RuntimeError('mutation survived')
