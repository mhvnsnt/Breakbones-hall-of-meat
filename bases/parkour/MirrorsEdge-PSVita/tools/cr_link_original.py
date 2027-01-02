"""Relink existing original-game objects with a private read-only probe."""
import json, pathlib, shlex, subprocess
root=pathlib.Path('/Users/anezium/vita-j0/madness-spike/mac-run/alice-mac/out/build/mac-arm64-release')
private=pathlib.Path('/tmp/amr-cr-20261115T180100')
commands=(subprocess.check_output(['/opt/homebrew/bin/ninja','-C',str(root),'-t','commands','alice'],text=True)).splitlines()
c={'command':next(l for l in commands if l.endswith('/src/probe.cpp'))}
args=shlex.split(c['command']); args[args.index('-MF')+1]=str(private/'build/cr-probe.d'); args[args.index('-o')+1]=str(private/'build/cr-probe.o'); args[-1]=str(private/'tools/cr_original_probe.cpp')
subprocess.run(args,cwd=root,check=True)
lines=commands
line=next(l for l in lines if ' -o alice ' in l)
parts=shlex.split(line.split(' && ')[1]); parts=[p for p in parts if p!=':'];
# Ninja prefixes the link with ':' and a shell separator.
if parts[0]==';': parts=parts[1:]
parts[parts.index('-o')+1]=str(private/'build/alice-cr')
parts=[str(private/'build/cr-probe.o') if p=='CMakeFiles/alice.dir/src/probe.cpp.o' else p for p in parts]
subprocess.run(parts,cwd=root,check=True)
