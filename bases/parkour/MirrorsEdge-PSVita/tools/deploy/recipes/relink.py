"""Link the tools that read LZO textures of the PC game. The host build has no LZO.

    relink.py           the cook tools and the test programs, for cook.sh
    relink.py NAME...   only these cook tools, for chapter-cook.sh
    relink.py --tests   the test programs only, for pack.sh, so in every run: a cook that is reused leaves the
                        programs of its own commit. WORK/tests.json then names the commit and the sha256 of each
                        test program, and cases.py runs no other.
"""
import hashlib,json,shlex,subprocess as sp,sys,pathlib as p,os
s=p.Path.cwd()
h=s.parent/'host'
dep=os.environ['DATA_ROOT']+'/deps/usr'
TESTS=['me_cook_ui','amr_unit_tests']  # me_cook_ui makes the input of one case
tests='--tests' in sys.argv
def commands(target):
 return sp.check_output(['ninja','-C',h,'-t','commands',target],encoding='utf8').splitlines()
def run(cmd):
 print(shlex.join(cmd),flush=True)
 sp.run(cmd,cwd=h,check=True)
out=s/'lzo'
out.mkdir(exist_ok=True)
def lzo(source,target):
 """Compile one source of a target again with the LZO reader."""
 obj=str(out/(p.Path(source).stem+'.o'))
 cmd=shlex.split(next(c for c in commands(target) if source+' ' in c+' ' and ' -c ' in c))
 run(cmd[:cmd.index('-MD')]+['-I'+dep+'/include','-DME_TEXTURE_LZO','-o',obj,'-c',cmd[-1]])
 return obj
if tests:
 sys.path.insert(0,str(p.Path(__file__).resolve().parents[2]))
 from gates import plan
 commit,rows=plan.load(p.Path(os.environ['WORK'])/'expected.tsv')
 programs=sorted({r['id'].split('/')[1] for r in rows if r['kind']=='case'}-{'-'})
 run(['ninja','-C',str(h),*sorted({*TESTS,*programs})])
obj=lzo('/src/core/texture.cpp','me_sp01_cook')
targets=TESTS if tests else sys.argv[1:] or ['me_sp01_cook','me_cook_scene','me_cook_characters','me_cook_menus','me_cook_particles','me_cook_captions',*TESTS]
ui=lzo('/tools/me_cook_ui.cpp','me_cook_ui') if 'me_cook_ui' in targets else None
for target in targets:
 (out/target).unlink(missing_ok=True)
 cmd=shlex.split(commands(target)[-1])[2:-2]
 cmd[cmd.index('-o')+1]=str(out/target)
 cmd.insert(cmd.index('libamr_core.a'),obj)
 if target=='me_cook_ui': cmd=[ui if c.endswith('me_cook_ui.cpp.o') else c for c in cmd]  # it has a reader of its own
 run(cmd+[dep+'/lib/x86_64-linux-gnu/liblzo2.a'])
if tests:
 paths={n:next(f/n for f in (out,h) if (f/n).is_file()) for n in programs}
 (p.Path(os.environ['WORK'])/'tests.json').write_text(json.dumps(dict(commit=commit,programs={
  n:hashlib.sha256(f.read_bytes()).hexdigest() for n,f in paths.items()}),indent=1))
 sys.exit()
for name in ['amr_scene_lod_build','me_pack_textures','me_cook_audio','amr_body_cook','me_cook_collision']:
 (out/name).symlink_to(h/name)
