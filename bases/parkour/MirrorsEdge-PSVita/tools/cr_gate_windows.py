"""Count cooked stopped-turn gates, including gates next to legitimate walls."""
import pathlib,re,json
from pad_stuck import POSE,PAD
p=pathlib.Path('/Users/anezium/vita-j0/madness-spike/amr-data/cr-capture-20261115T180100')
summary={}
for mode in ['before','final']:
 poses={};pads={}
 for line in (p/f'owner-{mode}.log').open():
  m=POSE.match(line)
  if m:
   g=m.groups();poses[int(g[0])]=(list(map(float,g[5:8])),list(map(float,g[9:12])))
  m=PAD.match(line)
  if m:
   g=m.groups();a=re.search(r'AngleBetweenInputAndPlayer=([-\d.]+)',line)
   pads[int(g[0])]=(float(g[1]),abs(float(g[7]))+abs(float(g[8])),abs(float(a[1])) if a else 0)
 windows=[];current=[]
 for n,(dt,axes,angle) in pads.items():
  v,a=poses.get(n+1,([1],[1]));gate=axes>1 and angle>.1 and max(map(abs,v))<.01 and max(map(abs,a))<.01
  if gate:current.append((n,dt))
  elif current:windows.append(current);current=[]
 if current:windows.append(current)
 out=dict(gate_frames=sum(map(len,windows)),longest_frames=max(map(len,windows),default=0),longest_seconds=max((sum(dt for n,dt in w) for w in windows),default=0),windows=[dict(first=w[0][0],last=w[-1][0],seconds=sum(dt for n,dt in w)) for w in windows])
 summary[mode]=out
(p/'gate-windows.json').write_text(json.dumps(summary,indent=2));print(json.dumps({k:{f:v for f,v in d.items() if f!='windows'} for k,d in summary.items()},indent=2))
