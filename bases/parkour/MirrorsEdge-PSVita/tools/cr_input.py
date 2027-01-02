"""Set the original's injected controller result and retain sampled frame bounds."""
import pathlib,struct,json,sys,time
p=pathlib.Path('/Users/anezium/vita-j0/madness-spike/amr-data/cr-capture-20261115T180100')
def frame():
 with (p/'original.bin').open('rb') as f:
  n=f.seek(0,2)//12320
  if not n:return -1
  f.seek((n-1)*12320);return struct.unpack('<I',f.read(4))[0]
label=sys.argv[1]; values=list(map(int,sys.argv[2:7]));seconds=float(sys.argv[7]);a=frame()
tmp=p/'input-next.txt';tmp.write_text(' '.join(map(str,values)));tmp.replace(p/'input.txt')
time.sleep(seconds)
(p/'input.txt').write_text('0 0 0 0 0')
with (p/'injected-actions.jsonl').open('a') as f:f.write(json.dumps(dict(label=label,values=values,first=a,last=frame(),seconds=seconds))+'\n')
