import pathlib,subprocess,shlex
r=pathlib.Path(__file__).resolve().parents[1];b=r/'build/host-cr';p=pathlib.Path('/Users/anezium/vita-j0/madness-spike/amr-data/cr-capture-20261115T180100')
s=r/'build/cr_player_before.cpp';s.write_text(subprocess.check_output(['git','show','d5f025c:src/core/player.cpp'],cwd=r,text=True))
lines=subprocess.check_output(['/opt/homebrew/bin/ninja','-C',str(b),'-t','commands','amr_world'],text=True).splitlines()
a=shlex.split(next(l for l in lines if l.endswith('/src/core/player.cpp')));a.insert(1,'-I'+str(r/'src/core'));a[a.index('-o')+1]=str(r/'build/cr_player_before.o');a[a.index('-MF')+1]=str(r/'build/cr_player_before.d');a[-1]=str(s);subprocess.run(a,cwd=b,check=True)
a=shlex.split(next(l for l in lines if ' -o amr_world ' in l).split(' && ')[1]);a[a.index('-o')+1]=str(r/'build/cr_world_before');a.insert(a.index('libamr_core.a'),str(r/'build/cr_player_before.o'));subprocess.run(a,cwd=b,check=True)
for angle in ['90','135','180']:
 with (p/f'turn{angle}-before.log').open('w') as f:subprocess.run([str(r/'build/cr_world_before'),str(p.parent/'packages'),'--pad-script',str(p/f'turn{angle}.pad'),'--pad-trace','--every','1'],stdout=f,stderr=subprocess.STDOUT,check=True)
