import pathlib,subprocess
r=pathlib.Path(__file__).resolve().parents[1];p=pathlib.Path('/Users/anezium/vita-j0/madness-spike/amr-data/cr-capture-20261115T180100');exe=r/'build/host-cr/amr_world'
for angle in ['90','135','180']:
 with (p/f'turn{angle}-after.log').open('w') as f:subprocess.run([str(exe),str(p.parent/'packages'),'--pad-script',str(p/f'turn{angle}.pad'),'--pad-trace','--every','1'],stdout=f,stderr=subprocess.STDOUT,check=True)
with (p/'owner-final.log').open('w') as f:subprocess.run([str(exe),str(p.parent/'packages'),'--pad-script',str(p.parent/'console-att15-d34e8cb/attended-pad.txt'),'--pad-trace','--every','1','--anim-slide',str(p/'cadence-host.csv')],stdout=f,stderr=subprocess.STDOUT,check=True)
