"""Host-only scene qualification staging; no world caches or character payload."""
import hashlib
import json
import re
import shutil
import sys
import struct
from pathlib import Path

def digest(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()

def verify(s):
    m=s.manifest()
    if m['pack_id']!=s.pack['pack_id'] or m['source']['revision']!=s.data['candidate']['revision']:
        raise ValueError('scene pack identity mismatch')
    for e in m['entries']:
        p=s.pack_root()/e['path']
        if p.stat().st_size!=e['size'] or digest(p)!=e['sha256']:raise ValueError('scene pack changed: '+str(p))
    identity=hashlib.sha256(json.dumps([e for e in m['entries'] if e['role']!='pack.id'],sort_keys=True).encode()).hexdigest()
    if identity!=m['pack_id']:raise ValueError('scene content id mismatch')
    info=json.loads((s.archive()/'result.json').read_text())
    if info['source']!=s.data['candidate']['revision']:raise ValueError('scene source mismatch')
    for key,rel in [('eboot_sha256','vita/eboot.bin'),('self_sha256','vita/amr_vita.velf')]:
        if digest(s.archive()/rel)!=info[key] or info[key]!=s.data['candidate'][key]:raise ValueError('scene candidate changed')
    if not 1<=len(s.arms)<=8:raise ValueError('scene slot needs 1..8 arms')
    if s.data.get('expected_files',len(m['entries']))!=len(m['entries']):raise ValueError('scene expected_files mismatch')
    for a in s.arms:
        if a.kind!='scene' or not a.paced or a.get('run_window',0)>240:raise ValueError('unbounded scene arm')
    return {'files':len(m['entries']),'candidate':info['source']}

def evaluate(spec,text,row):
    if 'scene result ok' not in text:raise AssertionError('scene did not exit normally')
    n=spec.get('views'); hold=spec.get('hold'); warmup=spec.get('warmup')
    expected_lod=(spec.get('expect') or {}).get('lod')
    if expected_lod is not None:
        if re.findall(r'render: lod ([01]) bias ',text)!=[str(expected_lod)]:raise AssertionError('LOD identity missing/mismatched')
    expected_bias=(spec.get('expect') or {}).get('lod_bias')
    if expected_bias is not None:
        found=re.findall(r'render: lod [01] bias ([-0-9.]+)',text)
        if len(found)!=1 or float(found[0])!=float(expected_bias):raise AssertionError('LOD bias identity missing/mismatched')
    expected_post=(spec.get('expect') or {}).get('post_impl')
    if expected_post is not None:
        if re.findall(r'render: post_impl (math|lut) ',text)!=[expected_post]:raise AssertionError('post implementation identity missing/mismatched')
    for key in ('lod_merge','lod_index16','lod_merge_extent'):
        value=(spec.get('expect') or {}).get(key)
        if value is not None:
            found=re.findall(r'\b'+key+r' ([0-9.]+)',text)
            if len(found)!=1 or float(found[0])!=float(value):raise AssertionError('LOD grouping identity missing/mismatched: '+key)
    expected_hsr=(spec.get('expect') or {}).get('hsr_opaque')
    if expected_hsr is not None:
        if re.findall(r'render: hsr_opaque ([01])',text)!=[str(expected_hsr)]:raise AssertionError('HSR identity missing/mismatched')
        ids=[int(x) for x in re.findall(r'scene gpu frame (\d+) submit_to_vertex_done',text)]
        if ids!=list(range(1,n*hold+1)):raise AssertionError('GPU frame coverage incomplete')
        for i in range(n):
            for metric in ('vertex_latency_ms','fragment_latency_ms'):
                if not re.search(r'scene view %d %s samples %d '%(i,metric,hold-warmup),text):raise AssertionError('GPU summary missing')
        if expected_hsr:
            for shader in ('tex_f_opaque','tex_lit_f_post_opaque','tex_char_f_post_opaque'):
                if not re.search(r'render: shader '+shader+r'\s+\d+ B, discard no',text):raise AssertionError('no-discard program missing')
    counts=re.findall(r'scene view (\d+) counts draws (\d+) batches (\d+) triangles (\d+) frame_end (\d+)',text)
    if len(counts)!=n:raise AssertionError('scene view count missing')
    for i,c in enumerate(counts):
        if int(c[0])!=i or int(c[4])!=(i+1)*hold:raise AssertionError('scene view frame range mismatch')
        for metric in ('frame_ms','interval_ms'):
            match=re.search(r'scene view %d %s samples (\d+) min ([\d.]+) median ([\d.]+) p99 ([\d.]+) max ([\d.]+)'%(i,metric),text)
            if not match or int(match[1])!=hold-warmup-(metric=='interval_ms'):raise AssertionError('scene view samples missing')
    if 'CPU-observed notification latency' not in text or 'render present frame' not in text:raise AssertionError('completion/present evidence missing')
    row.update(result='ok',normal_exit=True,frames=n*hold,scene_views=counts)
    return row

def make(args,template,driver):
    # Use an explicit already-built private worktree; no implicit shared writes.
    import session
    sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
    def parse_vsc(path):
        raw=path.read_bytes()
        if raw[:4]!=b'VSC1':raise ValueError('invalid scene')
        count=struct.unpack_from('<I',raw,28)[0]
        table,strings,length=struct.unpack_from('<III',raw,72)
        names=[]
        for i in range(count):
            at=strings+struct.unpack_from('<I',raw,table+i*4)[0]
            end=raw.index(b'\0',at,strings+length)
            name=raw[at:end].decode('ascii')
            if '/' in name or '..' in name:raise ValueError('invalid texture name')
            names.append(name)
        return {'textures':names}
    base=Path(args.base).resolve(); out=(base/args.out).resolve();out.mkdir(parents=True,exist_ok=True)
    w=Path(args.worktree).resolve(); vita=Path(args.vita_build).resolve()
    revision=driver._git(w,'rev-parse',args.candidate)
    if driver._git(w,'status','--porcelain','--untracked-files=no'):raise ValueError('candidate tracked files dirty')
    pack=out/'pack'; entries=[]
    def stage(src,rel,role):
        dst=pack/rel;dst.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(src,dst)
        entries.append(dict(path=rel,role=role,size=dst.stat().st_size,sha256=digest(dst)))
    scene=Path(args.scene).resolve()
    for path in [scene,scene.parent.parent/'control/Chapter1_L1.vsc']:
        stage(path,'data/amr/'+path.name,'scene.vsc')
        if any(any(k=='lod' and v=='1' for k,v in a.get('keys',[])) for a in template['arms']):
            sidecar=Path(str(path)+'.vsl')
            raw=sidecar.read_bytes()
            if raw[:8] not in (b'VSL1\x01\x00\x00\x00', b'VSL2\x02\x00\x00\x00') or raw[8:40].hex()!=digest(path):raise ValueError('LOD sidecar/source mismatch')
            stage(sidecar,'data/amr/'+sidecar.name,'scene.lod')
        for name in parse_vsc(path)['textures']:
            candidates=[path.parent/'textures'/name,Path(args.assets_root)/'textures'/name]
            src=next((c for c in candidates if c.is_file()),None)
            if src is None:raise ValueError('missing texture '+name)
            rel='data/amr/vita-textures/'+src.name
            if not any(e['path']==rel for e in entries):stage(src,rel,'scene.texture')
    for required in ['tex_v','tex_f','tex_lit_v','tex_lit_f_post','tex_lit_f_nograde','tex_char_v','tex_char_f_post','tex_char_f_nograde','grade_post_f']:
        if not (w/'shaders'/(required+'.gxp')).is_file():raise ValueError('missing shader '+required)
    for gxp in sorted((w/'shaders').glob('*.gxp')):stage(gxp,'app/shaders/'+gxp.name,'shader.app')
    identity=hashlib.sha256(json.dumps(entries,sort_keys=True).encode()).hexdigest()
    marker=out/'pack-id.txt';marker.write_text(identity+'\n');stage(marker,'data/amr/pack-id.txt','pack.id')
    manifest=dict(pack_id=identity,source=dict(revision=revision,revision_source='explicit',worktree_dirty=False),entries=entries)
    (pack/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
    (out/'build/vita').mkdir(parents=True,exist_ok=True)
    for name in ['eboot.bin','amr_vita.velf','amr_vita.vpk']:shutil.copyfile(vita/name,out/'build/vita'/name)
    info=dict(source=revision,eboot_sha256=digest(vita/'eboot.bin'),self_sha256=digest(vita/'amr_vita.velf'))
    (out/'build/result.json').write_text(json.dumps(info,indent=2)+'\n')
    data=template.copy();data.update(base=str(base),out=str(out),session=args.session_name,candidate=dict(info,revision=revision,archive='build'),pack=dict(root='pack',manifest='manifest.json',revision=revision,pack_id=identity,pack_id_file=dict(path='data/amr/pack-id.txt',sha256=digest(marker))),trees=[])
    data['expected_files']=len(entries) # exactly Session.entries(), as prepare verifies
    path=out/(args.session_name+'.json');session.write_session(path,data)
    s=session.Session.load(path);checked=s.verify();bindings=s.bindings()
    (out/"bindings.json").write_text(json.dumps(bindings,indent=2)+"\n")
    # Required external host checks must exist and have passed; never synthesize results.
    proof=Path(args.assets_root)
    checks={name:(proof/name).read_text() for name in ['unit.log','ctest.log','render-trace.log','console-scene-tests.log']}
    ready=('0 failed' in checks['unit.log'] and bool(re.search(r'100% tests passed(?:, 0 tests failed)? out of 7',checks['ctest.log'])) and 'FAIL' not in checks['render-trace.log'] and 'PASS actual draw_frame' in checks['render-trace.log'] and '\nOK\n' in checks['console-scene-tests.log'])
    total=sum(e['size'] for e in entries)
    (out/'READY.json').write_text(json.dumps(dict(ready=ready,expected_files=data["expected_files"],session=str(path),candidate=info,verified=checked,upload_bytes=total,upload_seconds_at_3_8_MB_s=total/3800000,checks={name:digest(proof/name) for name in checks},unverified=['device timing, memory ledger and banding; coordinator slot required']),indent=2)+'\n')
    print('wrote',path,'ready='+str(ready));return path
