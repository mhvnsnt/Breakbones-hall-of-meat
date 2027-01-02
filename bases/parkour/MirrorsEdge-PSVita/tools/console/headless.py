"""Offline headless session staging and assertions; no device or socket imports.

Invoked by driver.py make-session when the template declares headless=true.
Unlike a rendering pack this stages packages/config only: no scene, textures,
shaders, or revision-bound L1 caches. All ordinary driver slot/restore gates apply.
"""
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess

SCRIPTS = ['Core', 'Engine', 'GameFramework', 'IpDrv', 'GFxUI', 'Kynapse', 'AliceGame']

def sha(p):
    h = hashlib.sha256()
    with Path(p).open('rb') as f:
        for block in iter(lambda: f.read(1024 * 1024), b''): h.update(block)
    return h.hexdigest()


def evaluate(arm, text, row):
    def require(ok, why):
        if not ok: raise AssertionError(why)
    keys = dict(arm.get('keys', []))
    if keys.get('loader_cycles'):
        cycles = int(keys['loader_cycles'])
        require(cycles == 50, 'lifecycle qualification requires 50 cycles')
        require('loader TLS isolation PASS' in text and 'FAIL' not in text, 'TLS/lifecycle failure')
        require('loader lifecycle PASS cycles 50 plus priming 1' in text, 'incomplete lifecycle probe')
        heaps = re.findall(r'^heap loader-cycle-(\d+)-(before|after) arena (\d+) used (\d+) free (\d+)$', text, re.M)
        memory = re.findall(r'^memory loader-cycle-(\d+)-(before|after) user_free (\d+) cdram_free (\d+) phycont_free (\d+) rc (-?\d+)$', text, re.M)
        expected = {(str(i), phase) for i in range(51) for phase in ('before', 'after')}
        require(len(heaps) == 102 and {(r[0],r[1]) for r in heaps} == expected, 'missing heap lifecycle rows')
        require(len(memory) == 102 and {(r[0],r[1]) for r in memory} == expected, 'missing kernel lifecycle rows')
        require(all(int(r[5]) >= 0 for r in memory), 'kernel free-memory probe failed')
        require(len(re.findall(r'^loader cycle \d+ payload PASS ', text, re.M)) == 51, 'missing loader payload cycles')
        after = {int(r[0]): int(r[3]) for r in heaps if r[1] == 'after'}
        baseline = next(r for r in memory if r[:2] == ('0','after'))
        require(max(after.values()) <= after[0] + 4096, 'heap growth exceeds 4096 B after priming')
        require(all(all(int(a) >= int(b) for a,b in zip(r[2:5],baseline[2:5]))
                    for r in memory if r[1] == 'after'), 'kernel free memory declined after priming')
        row.update(loader_cycles=cycles, heap_after=after, heap_growth_bytes=after[50]-after[0],
                   kernel_after=[r for r in memory if r[1] == 'after'])
        return row
    require('scenario result ok (exit 0)' in text, 'headless scenario did not finish normally')
    require('script error groups 0' in text, 'headless script errors')
    require(re.search(r'\b0 failed;', text), 'headless streaming failures/missing summary')
    summary = re.search(r'(\d+) ticks of .*? ([\d.]+) ms per tick, (\d+) steps per tick', text)
    require(summary and int(summary[1]) == arm.ticks, 'headless tick cap not reached')
    require('tick ms min ' in text, 'headless tick distribution missing')
    require('memory at end' in text and 'heap after' in text, 'headless heap/residency missing')
    require('profile on' not in text, 'legacy nested profiling contaminated the arm')
    profiled = bool(arm.get('exclusive_profile'))
    require(('exclusive window remaining ticks' in text) == profiled, 'exclusive profiler setting differs')
    if profiled:
        for name in ('vm dispatch', 'actor iteration', 'audio mix', 'stream volumes', 'anim tree', 'actor timers'):
            require('exclusive ' + name in text, 'missing exclusive component: ' + name)
    if dict(arm.get('keys', [])).get('heap_high_water') == '1':
        require(re.search(r'heap high_water_cpp_alloc_bytes [1-9][0-9]*', text),
                'heap high-water measurement missing')
    keys = dict(arm.get('keys', []))
    if keys.get('async_load') in ('1', '2'):
        require('async loader core 2' in text, 'async worker not enabled')
        require('cooked async worker' in text, 'no async collision payload committed')
        row['readiness_barriers'] = [line for line in text.splitlines() if 'readiness_barrier' in line]
        row['owner_preparation'] = [line for line in text.splitlines() if 'async owner ' in line]
    if keys.get('async_load') == '2':
        require('async package stage2 private' in text, 'package worker not enabled')
        require('async activation work ticks ' in text, 'activation histogram missing')
        row['activation'] = [line for line in text.splitlines() if line.startswith('async activation ')]
    if keys.get('level_collision') in ('1', '2'):
        require('per-level fallbacks 0' in text, 'initial level cache fallback/missing summary')
        require('COLLISION FALLBACK' not in text, 'streamed level cache fallback')
        require(re.search(r'collision level .*: cooked ', text), 'no per-level cache loaded')
        request = keys.get('stream_request')
        if request:
            frame, level = request.split(':', 1)
            require('scripted stream request frame '+frame+' level '+level in text, 'scripted request missing')
            require(re.search(r'stream f[0-9]+ '+re.escape(level)+r' loaded 1', text), 'scripted level did not load')
    if keys.get('load_bundle') == '1':
        require('load bundle p ' in text and 'load bundle c ' in text, 'bundle payloads missing')
        require('BUNDLE FALLBACK' not in text, 'activation bundle fallback')
        row['bundles'] = [line for line in text.splitlines() if line.startswith('load bundle ')]
    probe = keys.get('stream_probe')
    if probe == 'warm':
        require('warm release f70' in text and 'warm request f130' in text, 'warm cycle missing')
        require(len(re.findall(r'activation commit f[0-9]+ Chapter1_W1_VoT_06b ', text)) >= 2, 'second stream-in missing')
        require(re.search(r'stream f[0-9]+ Chapter1_W1_VoT_06b loaded 0', text), 'warm unload missing')
    if probe == 'overlap':
        require('overlap prefetch f10' in text and 'overlap demand f70' in text, 'overlap arm missing')
        commits = re.findall(r'activation commit f([0-9]+) Chapter1_W1_VoT_06b ', text)
        require(commits and all(int(f) >= 70 for f in commits), 'overlap target committed before demand')
    row.update(ticks=int(summary[1]), tick_mean_ms=float(summary[2]), steps_per_tick=int(summary[3]))
    row['tick_distribution'] = re.search(r'tick ms min .*', text)[0]
    row['exclusive'] = [line for line in text.splitlines() if 'exclusive ' in line]
    return row


def verify_session(s, entries):
    from session import SessionError, config_text
    def require(ok, why):
        if not ok: raise SessionError(why)
    require(all(a.kind == 'headless' and 120 <= a.ticks <= 300 for a in s.arms), 'invalid bounded headless arms')
    info = json.loads((s.archive() / 'result.json').read_text())
    require(info['source'] == s.data['candidate']['revision'], 'candidate revision changed')
    for key, name in [('eboot_sha256', 'eboot.bin'), ('self_sha256', 'amr_vita.velf')]:
        require(sha(s.archive() / 'vita' / name) == info[key], 'candidate binary changed: ' + name)
    require(sha(s.pack_root() / 'data/amr/pack-id') == s.pack['pack_id_file']['sha256'], 'pack marker changed')
    require((s.pack_root() / 'data/amr/pack-id').read_text().strip() == s.pack['pack_id'], 'pack marker identity differs')
    if s.data.get('async_load'):
        catalog = s.pack_root()/'data/amr/collision/levels/async.idx'
        require(catalog.read_text().splitlines()[1] == s.pack['pack_id'], 'async catalog identity differs')
        require(any(e['role'] == 'collision.async-index' for e in entries), 'async catalog not pinned')
    if s.data.get('load_bundle'):
        catalog = s.pack_root()/'data/amr/bundles/bundles.idx'
        require(catalog.read_text().splitlines()[1] == s.pack['pack_id'], 'bundle catalog pack identity')
        require(any(e['role'] == 'activation.index' for e in entries), 'bundle catalog not pinned')
        rows = catalog.read_text().splitlines()[3:]
        for row in rows:
            require(any(e['path'] == 'data/amr/bundles/'+row.split()[2] for e in entries), 'bundle payload not pinned')
    packages = {Path(e['path']).stem for e in entries if e['role'].startswith('package.')}
    require(set(SCRIPTS).issubset(packages), 'headless script package missing')
    for a in s.arms:
        require(set(a['levels']).issubset(packages), 'headless startup package missing')
        require(config_text(a, s.defaults).startswith('mode headless\n'), 'wrong run mode')
    return dict(pack_entries=len(entries), trees={}, files=len(s.entries()), shaders=0,
                candidate=info['source'])


def make_session(args):
    from session import Session, config_text, write_session
    from driver import _step, _git, host_env, build_candidate, _copy_vita_archive
    base = Path(args.base).resolve()
    out = (base / args.out).resolve(); out.mkdir(parents=True, exist_ok=True)
    repo = Path(args.repo).resolve()
    worktree = Path(args.worktree).resolve()
    revision = _git(repo, 'rev-parse', args.candidate)
    if _git(worktree, 'rev-parse', 'HEAD') != revision or _git(worktree, 'status', '--porcelain', '--untracked-files=no'):
        raise SystemExit('headless candidate must be a clean private worktree at the pinned revision')
    template = json.loads(Path(args.template).read_text())
    mode = template.get('level_collision', 0)
    if not isinstance(mode, int) or mode not in (0, 1, 2):
        raise SystemExit('headless level_collision must be 0, 1 or 2')
    mode = int(mode)  # Older templates use true for ALC1.
    for spec in template['arms']:
        keys = dict(spec.get('keys', []))
        if keys.get('level_collision', str(mode)) != str(mode):
            raise SystemExit('headless arm level_collision differs from the template: ' + spec['name'])
        if mode and 'level_collision' not in keys:
            spec.setdefault('keys', []).append(['level_collision', str(mode)])
    host = Path(args.host_build).resolve()
    vita = Path(args.vita_build).resolve() if args.no_build else build_candidate(worktree, out, base, args.jobs)
    _copy_vita_archive(vita, out)
    logs = out / 'build'; env = host_env(base)
    env['AMR_ALICE_DIR'] = str(base / 'amr-data/vita-skel')
    checks = {}
    for name, cmd in [('unit', [host/'amr_unit_tests']), ('ctest', ['ctest','--test-dir',host,'--output-on-failure']),
                      ('world-900', [host/'amr_world',base/'amr-data/packages','--ticks','900']),
                      ('amr-run',[host/'amr_run',base/'amr-data/packages',*SCRIPTS,'Chapter1_L1_P','Chapter1_L1_Doctor_Ins'])]:
        _step(cmd, logs/(name+'.log'), env)
        checks[name] = dict(passed=True, sha256=sha(logs/(name+'.log')))
    bitlog = logs/'bit-run.log'
    _step([host/'amr_world',base/'amr-data/packages','--ticks','900','--start','checkpoint','--route','chapter1_progress'], bitlog, dict(env, AMR_BITDUMP='1'))
    if not args.bit_ref: raise SystemExit('headless staging requires the paced device bit reference')
    _step(['python3',worktree/'tools/diff_host_vita.py','--bits-only','--expect-bit-frames','900',args.bit_ref,bitlog], logs/'bits.log', env)
    checks['bits'] = dict(passed=True, reference=str(args.bit_ref), sha256=sha(bitlog))
    _step(['python3','-m','unittest','discover','-s',worktree/'tests/console','-p','test_*.py'], logs/'console-tests.log', env)
    checks['console'] = dict(passed=True, sha256=sha(logs/'console-tests.log'))
    pack = out/'pack'; entries=[]
    def copy(src, rel, role):
        dst=pack/rel; dst.parent.mkdir(parents=True,exist_ok=True); shutil.copyfile(src,dst)
        entries.append(dict(path=rel,role=role,size=dst.stat().st_size,sha256=sha(dst)))
    packages=Path(args.assets_root)/'packages'
    level_caches = out/'cook/levels'
    if mode:
        level_caches.mkdir(parents=True, exist_ok=True)
        for spec in template['arms']:
            cmd = [host/'amr_world', packages, '--ticks', str(spec['ticks']), '--start', template.get('start','playerstart'),
                   '--coalesced', base/'amr-data/Coalesced_INT.bin', '--cook-level-collision', level_caches,
                   '--level-collision', str(mode), '--no-collision-cache']
            if template.get('route'): cmd += ['--route', template['route']]
            for name in spec['levels']: cmd += ['--level', name]
            request = dict(spec.get('keys', [])).get('stream_request')
            if request: cmd += ['--stream-request', request]
            probe = dict(spec.get('keys', [])).get('stream_probe')
            if probe: cmd += ['--stream-probe', probe]
            _step(cmd, logs/(spec['name']+'-cook.log'), env)
        import sys
        sys.path.insert(0, str(worktree/'tools'))
        from level_collision_format import parse_level_caches
        caches = parse_level_caches(level_caches, packages, base/'amr-data/Coalesced_INT.bin',
                                   'ALC3' if mode == 2 else 'ALC1')
        if not caches: raise SystemExit('per-level cook wrote no files')
        cache_info = [info for _, info in caches]
        (out/'cook/levels.json').write_text(json.dumps(cache_info, indent=2)+'\n')
        for f, _ in caches:
            copy(f, 'data/amr/collision/levels/'+f.name, 'collision.level')
    fixture_packages = packages
    if template.get('async_load'):
        from async_level_catalog import write_catalog
        fixture = out/'cook/async-host'; fixture.mkdir(parents=True, exist_ok=True)
        (fixture/'packages').symlink_to(packages.resolve(), target_is_directory=True)
        fixture_id = hashlib.sha256((revision+'-async-host').encode()).hexdigest()
        (fixture/'pack-id').write_text(fixture_id+'\n')
        write_catalog(level_caches, packages, base/'amr-data/Coalesced_INT.bin', fixture_id, level_caches/'async.idx')
        fixture_packages = fixture/'packages'
    if template.get('load_bundle'):
        from cook_activation_bundles import cook
        bundles = fixture/'bundles'
        cook(host/'amr_bundle_cook', packages, SCRIPTS+template['packages'], level_caches, bundles, fixture_id)
    for spec in template['arms']:
        cmd = [host/'amr_world', fixture_packages, '--ticks', str(spec['ticks']), '--start', template.get('start','playerstart'),
               '--coalesced', base/'amr-data/Coalesced_INT.bin', '--release-packages', '--memory']
        if template.get('route'): cmd += ['--route', template['route']]
        for level in spec['levels']: cmd += ['--level', level]
        if spec.get('exclusive_profile'): cmd += ['--exclusive-profile']
        if mode: cmd += ['--level-collision', str(mode), '--level-collision-cache', level_caches]
        if dict(spec.get('keys', [])).get('collision_verify') == '1':
            cmd += ['--collision-cache-verify']
        if dict(spec.get('keys', [])).get('async_load') in ('1', '2'):
            cmd += ['--async-load2' if dict(spec['keys'])['async_load'] == '2' else '--async-load']
        if dict(spec.get('keys', [])).get('load_bundle') == '1': cmd += ['--load-bundle']
        request = dict(spec.get('keys', [])).get('stream_request')
        if request: cmd += ['--stream-request', request]
        probe = dict(spec.get('keys', [])).get('stream_probe')
        if probe: cmd += ['--stream-probe', probe]
        log = logs/(spec['name']+'-host.log')
        _step(cmd, log, env)
        text = log.read_text()
        if not re.search(r'script error groups 0\n', text) or not re.search(r'\b0 failed;', text):
            raise SystemExit('headless host fixture failed: ' + str(log))
        if mode and ('COLLISION FALLBACK' in text or 'per-level fallbacks 0' not in text):
            raise SystemExit('headless per-level fixture used a fallback: '+str(log))
        if dict(spec.get('keys', [])).get('async_load') in ('1', '2') and ('async loader core 2' not in text or 'cooked async worker' not in text):
            raise SystemExit('headless async worker fixture missing: '+str(log))
        if dict(spec.get('keys', [])).get('async_load') == '2' and ('async package stage2 private' not in text or 'async activation work ticks ' not in text):
            raise SystemExit('headless package worker fixture missing: '+str(log))
        if dict(spec.get('keys', [])).get('load_bundle') == '1' and ('BUNDLE FALLBACK' in text or 'load bundle p ' not in text or 'load bundle c ' not in text):
            raise SystemExit('headless bundle fixture fallback: '+str(log))
        checks[spec['name']] = dict(passed=True, sha256=sha(log))
    for name in SCRIPTS+template['packages']:
        copy(packages/(name+'.upk'),'data/amr/packages/'+name+'.upk','package.startup' if name in SCRIPTS else 'package.stream')
    if template.get('load_bundle'):
        for f in sorted(bundles.glob('*.abn')):
            copy(f, 'data/amr/bundles/'+f.name, 'activation.bundle')
    copy(base/'amr-data/Coalesced_INT.bin','data/amr/Coalesced_INT.bin','config.coalesced')
    (pack/'data/amr/packages.txt').write_text('\n'.join(SCRIPTS+template.get('initial_levels', ['Chapter1_W1_P']))+'\n')
    f=pack/'data/amr/packages.txt';entries.append(dict(path='data/amr/packages.txt',role='config.packages',size=f.stat().st_size,sha256=sha(f)))
    identity=hashlib.sha256(json.dumps(entries,sort_keys=True).encode()).hexdigest()
    (pack/'data/amr/pack-id').write_text(identity+'\n')
    f=pack/'data/amr/pack-id'; marker=dict(path='data/amr/pack-id',role='identity.pack',size=f.stat().st_size,sha256=sha(f));entries.append(marker)
    if template.get('async_load'):
        # Like AMB1, the generated catalog carries the payload identity. The
        # manifest pins the catalog separately to avoid a circular pack-id.
        catalog=pack/'data/amr/collision/levels/async.idx'
        write_catalog(level_caches, packages, base/'amr-data/Coalesced_INT.bin', identity, catalog)
        entries.append(dict(path='data/amr/collision/levels/async.idx',role='collision.async-index',size=catalog.stat().st_size,sha256=sha(catalog)))
    if template.get('load_bundle'):
        catalog=pack/'data/amr/bundles/bundles.idx'
        lines=(bundles/'bundles.idx').read_text().splitlines();lines[1]=identity
        catalog.write_text('\n'.join(lines)+'\n')
        entries.append(dict(path='data/amr/bundles/bundles.idx',role='activation.index',size=catalog.stat().st_size,sha256=sha(catalog)))
    (pack/'manifest.json').write_text(json.dumps(dict(pack_id=identity,source=dict(revision=revision,revision_source='explicit',worktree_dirty=False),entries=entries),indent=2)+'\n')
    info=dict(source=revision,eboot_sha256=sha(vita/'eboot.bin'),self_sha256=sha(vita/'amr_vita.velf'),vpk_sha256=sha(vita/'amr_vita.vpk'),checks=checks)
    (logs/'result.json').write_text(json.dumps(info,indent=2)+'\n')
    data=dict(template,base=str(base),out=str(out.relative_to(base)),session=args.session_name,
              candidate=dict(revision=revision,archive='build'), pack=dict(root='pack',manifest='manifest.json',revision=revision,pack_id=identity,verified=len(entries),pack_id_file=marker),trees=[],
              expected_files=len(entries),required_directories=[template['device']['data_root']+'/packages']+
                  ([template['device']['data_root']+'/collision', template['device']['data_root']+'/collision/levels'] if mode else [])+
                  ([template['device']['data_root']+'/bundles'] if template.get('load_bundle') else []))
    path=write_session(out/(args.session_name+'.json'),data)
    session=Session(data,path); session.verify()
    bindings=session.bindings();(out/'bindings.json').write_text(json.dumps(bindings,indent=2)+'\n')
    total=sum(e['size'] for e in entries)+(vita/'eboot.bin').stat().st_size
    ready=dict(ready=True,expected_files=len(entries),headless=True,session=str(path),candidate=info,checks=checks,upload_bytes=total,
               upload_seconds_at_3_8_MBps=total/3800000,arms=list(bindings),
               note='Staged offline only. Coordinator must grant slot, bind/prepare, install/run each arm, restore and inspect exit. Clean and exclusive arms are separate; first 30 ticks are reported separately. Fight variant loads the area; no enemy/input oracle or fight performance acceptance.')
    if mode:
        ready['acceptance'] = 'measurement-only; exact global-BVH tie-order parity unresolved; async package preparation and <=2 ms activation NOT qualified'
        ready['level_cache_files'] = len(cache_info)
        ready['level_cache_bytes'] = sum(c['bytes'] for c in cache_info)
    (out/'READY.json').write_text(json.dumps(ready,indent=2)+'\n')
    print('wrote',out/'READY.json','ready=True')
    return path
