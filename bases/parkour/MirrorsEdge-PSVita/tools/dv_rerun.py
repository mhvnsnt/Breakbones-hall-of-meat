"""Replay both private original observations; never install or modify shared assets."""
from pathlib import Path
import subprocess,sys,time
T=Path(__file__).resolve().parent;D=T.parents[1]
stamp=time.strftime('%Y%m%dT%H%M%S')
subprocess.run([sys.executable,str(T/'dv_link.py'),'/Users/anezium/vita-j0/madness-spike/mac-run/alice-mac/out/build/mac-arm64-release',str(D/'original-native')],check=True)
for tag,extra in [('native',[]),('streamed',['--streamed'])]:
 name=tag+'-replay-'+stamp
 subprocess.run([sys.executable,str(T/'dv_capture.py'),name]+extra,check=True)
 subprocess.run([sys.executable,str(T/'dv_decode.py'),str(D/name)],check=True)
print('New traces retained under',D)
