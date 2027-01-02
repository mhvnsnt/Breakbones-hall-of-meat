#!/usr/bin/env python3
"""Compare per-level original wrapper dispatches against DW_HOST_TRACE rows."""
from pathlib import Path
import argparse,collections,json

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('original',type=Path);ap.add_argument('host',type=Path);ap.add_argument('output',type=Path)
    a=ap.parse_args();raw=[json.loads(s) for s in a.original.read_text().splitlines()]
    results={}
    for package in ['Chapter1_W1_P','Chapter1_W1_VoT_02_S']:
        level=package+'.TheWorld.PersistentLevel'
        route=next(r for r in raw if r['event']=='RouteBeginPlay' and r['phase']==0 and r['outer']+'.'+r['name']==level)
        end=next(r['index'] for r in raw if r['event']=='RouteBeginPlay' and r['phase']==1 and r['self']==route['self'] and r['index']>route['index'])
        window=[r for r in raw if route['index']<r['index']<end and r['phase']==0 and r['outer']==level]
        original=[(r['outer']+'.'+r['name'],r['event']) for r in window if r['address']=='0x8245db78' and r['event'] in ['PreBeginPlay','PostBeginPlay','SetInitialState']]
        native=[(r['outer']+'.'+r['name'],r['event']) for r in window if r['event'] in ['NativePreBeginPlay','NativeBeginPlay']]
        host=[];hn=[];active=False;exited=False;loaded_after=[]
        for line in a.host.read_text().splitlines():
            if 'DW_ROUTE\t' in line:
                q=line[line.index('DW_ROUTE\t'):].split('\t')
                if q[2]==level:
                    if q[1]=='Enter': active=True
                    else: active=False;exited=True
                continue
            if 'DW_HOST\tLevelLoaded\t'+level+'.' in line: loaded_after.append(exited)
            if not active: continue
            if line.startswith('DW_HOST\t'):
                q=line.split('\t')
                if q[2].rsplit('.',1)[0]==level and q[1]!='LevelLoaded':host.append((q[2],q[1]))
            if line.startswith('DW_NATIVE\t'):
                q=line.split('\t')
                if q[2].rsplit('.',1)[0]==level:hn.append((q[2],{'Pre':'NativePreBeginPlay','Begin':'NativeBeginPlay'}[q[1]]))
        oi={x for x,e in original};hi={x for x,e in host};common=oi&hi
        op=[r for r in original if r[0] in common];hp=[r for r in host if r[0] in common]
        ni={x for x,e in native};nh={x for x,e in hn};nc=ni&nh
        np=[r for r in native if r[0] in nc];nph=[r for r in hn if r[0] in nc]
        mismatches={obj:{'original':[e for x,e in original if x==obj],'host':[e for x,e in host if x==obj]} for obj in sorted(common) if [e for x,e in original if x==obj]!=[e for x,e in host if x==obj]}
        results[package]=dict(common_script_actors=len(common),common_native_actors=len(nc),script_projection_matches=op==hp,native_projection_matches=np==nph,per_actor_mismatches=mismatches,original_only=sorted(oi-hi),host_only=sorted(hi-oi),loaded_after_route=all(loaded_after),route_indices=[route['index'],end],first_original=original[:4],first_host=host[:4])
    a.output.write_text(json.dumps(results,indent=2)+'\n');print(json.dumps(results,indent=2))
    return int(any(not r['script_projection_matches'] or not r['native_projection_matches'] or r['per_actor_mismatches'] for r in results.values()))
if __name__=='__main__':raise SystemExit(main())
