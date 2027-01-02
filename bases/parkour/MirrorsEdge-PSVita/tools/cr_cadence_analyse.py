import json,pathlib,struct,collections,statistics,math
p=pathlib.Path('/Users/anezium/vita-j0/madness-spike/amr-data/cr-capture-20261115T180100');rows=json.loads((p/'cadence-memory.json').read_text())
f=lambda b,o:struct.unpack_from('>f',b,o)[0]
u=lambda b,o:struct.unpack_from('>I',b,o)[0]
summary={}
for segment in dict.fromkeys(r['segment'] for r in rows):
 rr=[r for r in rows if r['segment']==segment];speeds=[];adv=collections.defaultdict(list)
 for a,b in zip(rr,rr[1:]):
  aa=bytes.fromhex(a['pawn']);bb=bytes.fromhex(b['pawn']);dt=b['t']-a['t']
  speeds.append(math.hypot(f(bb,100)-f(aa,100),f(bb,104)-f(aa,104))/dt)
  for (n,ar),(_,br) in zip(a['nodes'],b['nodes']):
   ar=bytes.fromhex(ar);br=bytes.fromhex(br);delta=f(br,0xf0)-f(ar,0xf0)
   if abs(delta)>1e-6:adv[n].append((delta,dt,u(br,0xe0),f(br,0xe8)))
 print(segment,'n',len(rr),'speed max/median',round(max(speeds,default=0),2),round(statistics.median(speeds),2) if speeds else 0)
 nodes=[]
 for n,ds in adv.items():
  if len(ds)<4:continue
  wraps=[-d for d,dt,_,_ in ds if d<-.2]
  positive=[d/dt for d,dt,_,_ in ds if d>0]
  rate=statistics.median(positive) if positive else 0
  print(hex(n),'deltas',len(ds),'nameidx',hex(ds[-1][2]),'nodeRate',ds[-1][3],'currenttime/wall',round(rate,3),'wrap',wraps)
  nodes.append(dict(node=hex(n),node_rate=ds[-1][3],clock_rate=rate,deltas=len(ds),wraps=wraps))
 summary[segment]=dict(samples=len(rr),max_speed=max(speeds,default=0),nodes=nodes)
(p/'cadence-summary.json').write_text(json.dumps(summary,indent=2))
