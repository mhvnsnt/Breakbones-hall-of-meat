"""Compile a private observer and relink existing original-game objects."""
import pathlib,shlex,subprocess,sys
root=pathlib.Path(sys.argv[1]);private=pathlib.Path(sys.argv[2]);private.mkdir(parents=True,exist_ok=True)
commands=subprocess.check_output(['/opt/homebrew/bin/ninja','-C',str(root),'-t','commands','alice'],text=True).splitlines()
args=shlex.split(next(l for l in commands if l.endswith('/src/probe.cpp')))
args[args.index('-MF')+1]=str(private/'cz-probe.d');args[args.index('-o')+1]=str(private/'cz-probe.o');args[-1]=str(pathlib.Path(__file__).with_name('dv_probe.cpp').resolve())
subprocess.run(args,cwd=root,check=True)
line=next(l for l in commands if ' -o alice ' in l)
parts=shlex.split(line.split(' && ')[1]);parts=[p for p in parts if p not in (':',';')]
parts[parts.index('-o')+1]=str(private/'alice-cz')
parts=[str(private/'cz-probe.o') if p=='CMakeFiles/alice.dir/src/probe.cpp.o' else p for p in parts]
subprocess.run(parts,cwd=root,check=True)
for f in root.glob('*.dylib'):
 if not (private/f.name).exists():(private/f.name).symlink_to(f)
if not (private/'vulkan').exists():(private/'vulkan').symlink_to(root/'vulkan')
