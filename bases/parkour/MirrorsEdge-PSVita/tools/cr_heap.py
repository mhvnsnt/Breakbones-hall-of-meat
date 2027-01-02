import struct,pathlib
p=pathlib.Path('/Users/anezium/vita-j0/madness-spike/amr-data/cr-capture-20261115T180100')
heap=(p/'heap.bin').read_bytes();image=(p/'image.bin').read_bytes()
def read(a,n):
 if 0x40000000<=a and a+n<=0x45000000:return heap[a-0x40000000:a-0x40000000+n]
 if 0x82000000<=a and a+n<=0x83460000:return image[a-0x82000000:a-0x82000000+n]
 return b'\0'*n
def u(a):return struct.unpack('>I',read(a,4))[0]
if __name__=='__main__':
 for word in ['AlicePawn','AnimNodeSequence','AliceGameAnimNode_Sequence','AliceL_Run','CurrentTime','CameraCache']:
  raw=word.encode('utf-16-be');off=0
  while True:
   off=heap.find(raw,off)
   if off<0:break
   print(word,hex(0x40000000+off),heap[off-12:off+min(len(raw)+4,48)].hex());off+=2
 for c in [0x405ec900]:
  print('class',hex(c))
  for off in range(0,160,4):print(hex(off),hex(u(c+off)))
def name_index(name):
 raw=name.encode()+b'\0';start=0
 while True:
  off=heap.find(raw,start)
  if off<0:return None
  idx=struct.unpack_from('>I',heap,off-8)[0]
  if 0<idx<200000 and not idx&1:return idx//2
  start=off+1

def objects(name):
 idx=name_index(name)
 if idx is None:return []
 needle=struct.pack('>I',idx);start=0;out=[]
 while True:
  off=heap.find(needle,start)
  if off<0:break
  obj=0x40000000+off-0x2c
  if off%4==0 and 0x82000000<=u(obj)<0x83460000 and 0x40000000<=u(obj+0x34)<0x45000000:out.append(obj)
  start=off+1
 return out
if __name__=='__main__':
 for name in ['AliceGameAnimNode_Sequence','CurrentTime','Rate','AnimSeq','Mesh','Controller','Velocity','AngleBetweenInputAndPlayer','bIsTurning','MaxRunningSpeed']:
  print(name,name_index(name),[(hex(o),u(o+0x30),hex(u(o+0x34))) for o in objects(name)][:100])
import re
names={}
for m in re.finditer(rb'[A-Za-z_][A-Za-z_0-9.]{1,100}\x00',heap):
 if m.start()<8:continue
 idx,ptr=struct.unpack_from('>II',heap,m.start()-8)
 if idx<300000 and idx%2==0 and (ptr==0 or 0x40000000<=ptr<0x45000000):names[idx//2]=m.group()[:-1].decode()
def name(o):return names.get(u(o+0x2c),hex(u(o+0x2c)))+'_'+str(u(o+0x30)-1)
def props(cls):
 out={}; seen=set()
 while cls and cls not in seen:
  seen.add(cls);field=u(cls+0x44);visited=set()
  while field and field not in visited:
   visited.add(field);out.setdefault(name(field).rsplit('_',1)[0],(u(field+0x58),u(field+0x78),field));field=u(field+0x40)
  cls=u(cls+0x3c)
 return out
if __name__=='__main__':
 for c in [0x405ef300,0x405ec900]:
  print('class props',name(c),props(c))
 print('runtime-node',[(hex(n),name(n),name(u(n+0x28))) for n in objects('AliceGameAnimNode_Sequence')[-65:]])
