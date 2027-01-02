import pathlib,struct,json,re,math,csv,statistics,sys
from PIL import Image,ImageDraw
import pad_stuck
p=pathlib.Path('/Users/anezium/vita-j0/madness-spike/amr-data/cr-capture-20261115T180100')
summary={};traces={}
for angle in [90,135,180]:
 for mode in ['before','after']:
  poses,pads=pad_stuck.parse(p/f'turn{angle}-{mode}.log');data=[]
  for i in range(60,150):
   a=poses[i+1];b=poses[i];distance=math.dist(a['loc'][:2],b['loc'][:2]);yaw=(a['rot'][1]+32768)%65536
   if yaw>32768:yaw-=65536
   cy=(pads[i]['camyaw']+32768)%65536
   if cy>32768:cy-=65536
   data.append([(i-60)/30,yaw*360/65536,cy*360/65536,distance*30])
  move=next((d[0] for d in data if d[3]>1),None)
  summary[f'{angle}-{mode}']=dict(first_movement=move,max_speed=max(d[3] for d in data))
  traces[f'{angle}-{mode}']=data
b=(p/'original.bin').read_bytes();original={};cams={}
for i in range(0,len(b)//12320*12320,12320):
 frame,kind,self,result=struct.unpack_from('<IIII',b,i);d=b[i+16:i+12304]
 if kind==0:original[frame]=dict(loc=struct.unpack_from('>fff',d,100),yaw=struct.unpack_from('>i',d,116)[0],control=struct.unpack_from('>iii',b,i+12304),flags=struct.unpack_from('>I',d,0x658)[0],v=struct.unpack_from('>fff',d,0x188),request=struct.unpack_from('>fff',d,0x364))
 if kind==3:cams[frame]=dict(loc=struct.unpack_from('>fff',d,0x36c),rot=struct.unpack_from('>iii',d,0x378),fov=struct.unpack_from('>f',d,0x384)[0])
with (p/'original-frames.csv').open('w') as f:
 w=csv.writer(f);w.writerow(['swap','x','y','z','pawn_yaw','control_pitch','control_yaw','control_roll','flags_658','velocity_x','velocity_y','velocity_z','camera_pitch','camera_yaw','camera_roll','fov'])
 for n,d in original.items():
  c=cams.get(n,cams.get(n-1,dict(rot=(0,0,0),fov=0)));w.writerow([n,*d['loc'],d['yaw'],*d['control'],d['flags'],*d['v'],*c['rot'],c['fov']])
actions=[json.loads(l) for l in (p/'injected-actions.jsonl').read_text().splitlines()]
keyboard={};keyboard_cams={}
kb=(p/'original-keyboard.bin').read_bytes()
for i in range(0,len(kb)//12320*12320,12320):
 h=struct.unpack_from('<IIII',kb,i)
 if h[1]==0:
  d=kb[i+16:i+12304];keyboard[h[0]]=dict(loc=struct.unpack_from('>fff',d,100),yaw=struct.unpack_from('>i',d,116)[0],control=struct.unpack_from('>iii',kb,i+12304),flags=struct.unpack_from('>I',d,0x658)[0],v=struct.unpack_from('>fff',d,0x188))
 if h[1]==3:
  d=kb[i+16:i+12304];keyboard_cams[h[0]]=dict(rot=struct.unpack_from('>iii',d,0x378),fov=struct.unpack_from('>f',d,0x384)[0])
with (p/'original-keyboard-frames.csv').open('w') as f:
 w=csv.writer(f);w.writerow(['swap','x','y','z','pawn_yaw','control_pitch','control_yaw','control_roll','flags_658','velocity_x','velocity_y','velocity_z','camera_pitch','camera_yaw','camera_roll','fov'])
 for n,d in keyboard.items():
  c=keyboard_cams.get(n,keyboard_cams.get(n-1,dict(rot=(0,0,0),fov=0)));w.writerow([n,*d['loc'],d['yaw'],*d['control'],d['flags'],*d['v'],*c['rot'],c['fov']])
for angle in [90,135,180]:
 if angle==180:
  source=keyboard;camera_source=keyboard_cams;a=dict(first=4541,last=4590)
 else:
  source=original;camera_source=cams;a=next(a for a in actions if a['label']==f'turn{angle}')
 rr=[(n,source[n]) for n in sorted(source) if a['first']<=n<=a['last']+1]
 base=rr[0][1]['yaw'];first=next((n for n,d in rr if abs(((d['yaw']-base+32768)%65536)-32768)>100),rr[0][0]);data=[]
 for n,d in rr:
  yaw=((d['yaw']-base+32768)%65536)-32768
  cam=camera_source.get(n,camera_source.get(n-1,dict(rot=(0,-32768,0))))['rot'][1]
  cy=((cam+32768+32768)%65536)-32768
  data.append([(n-first)/30,yaw*360/65536,cy*360/65536,math.hypot(*d['v'][:2])])
 traces[f'{angle}-original']=data
 summary[f'{angle}-original']=dict(first_yaw_swap=first,full_yaw_in_one_observed_update=abs(abs(((source[first]['yaw']-base+32768)%65536)-32768)*360/65536-angle)<.1,translation_after_yaw_swaps=next((n-first for n,d in rr if n>first and math.dist(d['loc'][:2],source[first]['loc'][:2])>.1),None))
for mode in ['before','after','final']:
 file=p/('owner-'+mode+'.log')
 if not file.exists():continue
 poses,pads=pad_stuck.parse(file);runs=[];run=0;total=0
 for i,d in pads.items():
  line='';a=poses.get(i+1);prev=poses.get(i)
  stationary=a and prev and math.dist(a['loc'][:2],prev['loc'][:2])<.001 and (abs(d['axes'][0])+abs(d['axes'][1]))>1
  if stationary and d['wall'] and d['wall'][0]=='none':run+=1;total+=1
  else:
   if run:runs.append(run)
   run=0
 if run:runs.append(run)
 summary['owner-'+mode]=dict(contact_free_stationary_frames=total,longest_frames=max(runs,default=0))
(p/'numbers.json').write_text(json.dumps(summary,indent=2));(p/'plot-data.json').write_text(json.dumps(traces))
# Standalone SVG, fixed axes across original and both host versions.
colors={'original':'#a5d6a7','before':'#ef9a9a','after':'#90caf9'}
parts=['<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1100 790"><rect width="1100" height="790" fill="#151922"/><style>text{fill:#ddd;font:13px sans-serif}</style><text x="20" y="24">Stationary turns: original (green), before (red), after (blue); nominal swap time, 30 Hz</text>']
for row,angle in enumerate([90,135,180]):
 for col,(field,label,top) in enumerate([(1,'Pawn yaw change (degrees)',190),(2,'Camera yaw change (degrees)',190),(3,'Ground speed (uu/s)',600)]):
  x=50+col*355;y=65+row*235;w=310;h=170
  parts.append(f'<text x="{x}" y="{y-12}">{angle}° — {label}</text><path d="M{x} {y}v{h}h{w}" fill="none" stroke="#666"/>')
  for mode,color in colors.items():
   data=traces[f'{angle}-{mode}'];points=' '.join(f'{x+max(0,min(3,d[0]))/3*w:.2f},{y+h-max(-top*.05,min(top,abs(d[field])))/top*h:.2f}' for d in data)
   parts.append(f'<polyline fill="none" stroke="{color}" stroke-width="2" points="{points}"/>')
  parts.append(f'<text x="{x}" y="{y+h+20}">0</text><text x="{x+w-20}" y="{y+h+20}">3 s</text>')
parts.append('</svg>');(p/'turns.svg').write_text(''.join(parts))
# Identical crop boxes and enlargement; no colour adjustment.
a=Image.open(p/'original-face-sampled.png').convert('RGB');b=Image.open(p/'host-face/bind_front.png').convert('RGB'); title=a.height-round(a.width*9/16); a=a.crop((0,title,a.width,a.height)).resize(b.size,Image.Resampling.LANCZOS)
box=(940,300,1125,485);aa=a.crop(box).resize((555,555));bb=b.crop(box).resize((555,555));out=Image.new('RGB',(1110,600),(22,25,30));out.paste(aa,(0,45));out.paste(bb,(555,45));draw=ImageDraw.Draw(out);draw.text((12,10),'Original - Mac rendering artifacts retained',fill='white');draw.text((567,10),'Host - same observed bones / camera; diffuse preview',fill='white');out.save(p/'face-comparison.png')
print(json.dumps(summary,indent=2))
