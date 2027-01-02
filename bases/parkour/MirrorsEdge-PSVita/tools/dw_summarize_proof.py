#!/usr/bin/env python3
"""Retain exact reference differences and first-tick state attribution."""
from pathlib import Path
import argparse,collections,hashlib,json

def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('proof',type=Path);a=ap.parse_args();p=a.proof.resolve();data=p.parent;result={}
    for label in ['l1','w1']:
        old=(data/'de-proof-20261115T200835'/(label+'-final.hash')).read_text().splitlines()
        before=(p/('final-'+label+'-legacy.hash')).read_text().splitlines();after=(p/('final-'+label+'-original.hash')).read_text().splitlines()
        result[label]=dict(rows=len(after),legacy_matches_DE=sum(x==y for x,y in zip(before,old)),new_matches_legacy=sum(x==y for x,y in zip(before,after)),first_changed=next((i+1 for i,(x,y) in enumerate(zip(before,after)) if x!=y),None))
        def snapshot(mode):
            rows={};order=[]
            with (p/(label+'-'+mode+'-snapshot.tsv')).open() as f:
                for line in f:
                    q=line.rstrip('\n').split('\t')
                    if q[0]=='order':order.append(q[2])
                    else: rows[tuple(q[:3])]=q[3]
            return rows,order
        left,lo=snapshot('legacy');right,ro=snapshot('original')
        changed=[dict(kind=k[0],object=k[1],property=k[2],legacy=left.get(k),original=right.get(k)) for k in sorted(left.keys()|right.keys()) if left.get(k)!=right.get(k)]
        (p/(label+'-state-delta.json')).write_text(json.dumps(dict(changed=changed,legacy_order=lo,original_order=ro),indent=2)+'\n')
        result[label]['first_tick_changed_rows']=len(changed)
        result[label]['changed_properties']=dict(collections.Counter(x['property'] for x in changed if x['kind']=='prop'))
        del left,right,changed
    def bits(name):return [s for s in (p/name).read_text().splitlines() if s.startswith('bits ')]
    before=bits('final-l1-legacy.log');after=bits('final-l1-original.log')
    console=[s for s in (data/'console-perf-e81d824/clean.log').read_text().splitlines() if s.startswith('bits ')]
    result['bits']=dict(rows=len(after),matches_legacy=sum(x==y for x,y in zip(before,after)),matches_console=sum(x==y for x,y in zip(console,after)),first_changed=next((i+1 for i,(x,y) in enumerate(zip(before,after)) if x!=y),None))
    refs=p/'references/original-v1';refs.mkdir(parents=True,exist_ok=True)
    (refs/'l1-paced-bits.log').write_text('\n'.join(after)+'\n')
    for label in ['l1','w1']:
        rows=(p/('final-'+label+'-original.hash')).read_text().splitlines()[:240]
        (refs/(label+'-240.hash')).write_text('\n'.join(rows)+'\n')
    (p/'baseline-comparison-final.json').write_text(json.dumps(result,indent=2)+'\n')
    manifest={f.name:dict(size=f.stat().st_size,sha256=hashlib.sha256(f.read_bytes()).hexdigest()) for f in refs.iterdir() if f.is_file()}
    (refs/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
    print(json.dumps(result,indent=2))
if __name__=='__main__':main()
