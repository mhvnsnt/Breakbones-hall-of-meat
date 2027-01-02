"""Reproducible private-save capture; no guest calls or waypoint writes."""
import pathlib,subprocess,sys,time,json,os,signal,struct,argparse
T=pathlib.Path(__file__).parent;D=pathlib.Path('/Users/anezium/vita-j0/madness-spike/amr-data/dw-proof-20261116T044353Z')
ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('run',nargs='?');ap.add_argument('--streamed',action='store_true');args=ap.parse_args()
name=args.run or time.strftime('replay-%Y%m%dT%H%M%S');P=D/name
if not P.exists():subprocess.run([sys.executable,str(T/'dv_launch.py'),name]+(['stream.sav'] if args.streamed else []),check=True)
pid=json.loads((P/'owned.json').read_text())['pid']
def frame():
 try:
  with (P/'inputs.txt').open('rb') as f:
   f.seek(0,2);n=f.tell();f.seek(max(0,n-2048));lines=f.read().splitlines();return int(lines[-2].split()[0]) if len(lines)>1 else 0
 except (ValueError,FileNotFoundError):return 0
def until(n):
 deadline=time.monotonic()+240
 while frame()<n:
  if time.monotonic()>deadline:raise TimeoutError((n,frame()))
  os.kill(pid,0);time.sleep(.1)
def pad(start,end,buttons=0,lx=0,ly=0):
 until(start);(P/'input.txt').write_text(f'{buttons} {lx} {ly} 0 0');until(end);(P/'input.txt').write_text('0 0 0 0 0')
def shot(label):
 wins=subprocess.check_output(['swift',str(T/'db_shot.swift'),str(pid)],text=True).splitlines()
 if wins:subprocess.run(['screencapture','-x','-o','-l'+wins[0],str(P/(label+'.png'))],check=True)
try:
 pad(2000,2020,16);pad(2300,2320,4096);pad(2600,2620,4096)
 until(3200);shot('encounter');pad(3250,3350,0,20000,0);pad(3400,3420,16384)
 until(3700);shot('attack')
 until(3750)
finally:
 (P/'input.txt').write_text('0 0 0 0 0');os.kill(pid,signal.SIGTERM)
 for _ in range(100):
  try:os.kill(pid,0)
  except ProcessLookupError:break
  time.sleep(.1)
 else:os.kill(pid,signal.SIGKILL);time.sleep(1)
 wins=subprocess.check_output(['swift',str(T/'db_shot.swift'),str(pid)],text=True).splitlines();ps=subprocess.run(['ps','-p',str(pid),'-o','pid,stat,command'],capture_output=True,text=True)
 (P/'receipt.json').write_text(json.dumps(dict(pid=pid,windows_after=wins,ps=ps.stdout,ps_exit=ps.returncode,terminal_windows_created=0),indent=2))
