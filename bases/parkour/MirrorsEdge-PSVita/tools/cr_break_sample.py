import lldb,time,json,pathlib,struct
p=pathlib.Path('/Users/anezium/vita-j0/madness-spike/amr-data/cr-capture-20261115T180100')
watch=json.loads((p/'watch.json').read_text());out=[];start=None
segments=[('run-west',32767,3),('idle',0,.6),('run-east',-32768,3),('idle',0,.6),('walk-west',14500,4),('idle',0,.6),('walk-east',-14500,4)]
def callback(frame,bp_loc,internal_dict):
 global start
 now=time.monotonic()
 if start is None:start=now
 t=now-start;label='done';y=0;elapsed=0
 for l,v,d in segments:
  elapsed+=d
  if t<elapsed:label=l;y=v;break
 (p/'input.txt').write_text(f'0 0 {y} 0 0')
 process=frame.GetThread().GetProcess();err=lldb.SBError()
 pawn=process.ReadMemory(0x3448e0000,0x800,err)
 nodes=[[n,process.ReadMemory(0x300000000+n,0x150,err).hex()] for n in watch]
 out.append(dict(t=t,segment=label,pawn=pawn.hex(),nodes=nodes))
 if label=='done':
  (p/'cadence-memory.json').write_text(json.dumps(out));return True
 return False
def __lldb_init_module(debugger,internal_dict):
 bp=debugger.GetSelectedTarget().BreakpointCreateByName('hook0(PPCContext&, unsigned char*)')
 bp.SetScriptCallbackFunction('cr_break_sample.callback')
 print('Breakpoint',bp.GetNumLocations())
