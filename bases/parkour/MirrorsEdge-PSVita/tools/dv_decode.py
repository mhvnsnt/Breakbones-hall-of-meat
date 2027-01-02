import pathlib,struct,json,collections,sys,re
P=pathlib.Path(sys.argv[1]);R=pathlib.Path('/Users/anezium/vita-j0/madness-spike');names=json.loads((R/'amr-data/df-proof-20261115T233000/run5/names.json').read_text())
heap=(P/'heap.bin').read_bytes() if (P/'heap.bin').exists() else b''
def u(a):return struct.unpack_from('>I',heap,a-0x40000000)[0] if 0x40000000<=a<=0x40000000+len(heap)-4 else 0
if heap:
 for m in re.finditer(rb'(?=(\x00[\x00-\x04]..)(....)([A-Za-z_][A-Za-z_0-9.]{1,100}\x00))',heap,re.S):
  i,ptr=struct.unpack('>II',m.group(1)+m.group(2))
  if i<300000 and i%2==0 and (ptr==0 or 0x40000000<=ptr<0x50000000):names[str(i//2)]=m.group(3)[:-1].decode()
 (P/'names.json').write_text(json.dumps(names))
def name(i,n):return names.get(str(i),hex(i))+('_'+str(n-1) if n else '')
def obj(a,depth=0):
 if not a or depth>8:return ''
 n=name(u(a+44),u(a+48));parent=u(a+40)
 return (obj(parent,depth+1)+'.' if parent else '')+n
b=(P/'events.bin').read_bytes();counts=collections.Counter();rows=[]
with (P/'events.jsonl').open('w') as f:
 for pos in range(0,len(b)//192*192,192):
  h=struct.unpack_from('<48I',b,pos);frame,addr,phase,self,arg,r5,r6,lr=h[:8]
  event=name(h[15],h[16]) if addr in [0x8245db78,0x822f6c18] else {0x826c1da8:'SequenceEvent.Activate',0x826bceb8:'ActivateOutputLink',0x825e1e58:'NativePreBeginPlay',0x825e1d18:'NativeBeginPlay',0x825e6c80:'RouteBeginPlay'}[addr]
  if addr in [0x8245db78,0x822f6c18] and lr in [0x825e1ec8,0x825e1d88,0x825e1dec]:
   event={0x825e1ec8:'PreBeginPlay',0x825e1d88:'PostBeginPlay',0x825e1dec:'SetInitialState'}[lr]
  if phase==0:counts[event]+=1
  if event not in ['PreBeginPlay','PostBeginPlay','SetInitialState','BeginPlay','NativePreBeginPlay','NativeBeginPlay','RouteBeginPlay','SequenceEvent.Activate','ActivateOutputLink']:continue
  row=dict(index=pos//192,frame=frame,address=hex(addr),phase=phase,self=hex(self),event=event,name=name(h[10],h[11]),cls=name(u(h[12]+44),u(h[12]+48)) if heap else hex(h[12]),outer=obj(h[9]) if heap else hex(h[9]),lr=hex(lr),stack=[hex(x) for x in h[20:32] if x],r4=hex(arg),r5=r5,r6=r6)
  if event in ['PreBeginPlay','PostBeginPlay','SetInitialState','BeginPlay','NativePreBeginPlay','NativeBeginPlay','RouteBeginPlay'] or addr in [0x826c1da8,0x826bceb8]:f.write(json.dumps(row)+'\n');rows.append(row)
(P/'summary.json').write_text(json.dumps(dict(records=len(b)//192,trailing_bytes=len(b)%192,event_counts=counts,filtered_rows=len(rows),heap_decoded=bool(heap)),indent=2))
print(dict(records=len(b)//192,filtered=len(rows),callbacks={k:v for k,v in counts.items() if 'BeginPlay' in k or 'InitialState' in k}))
print(json.dumps([x for x in rows if x['event']=='PreBeginPlay'][:2],indent=2))
