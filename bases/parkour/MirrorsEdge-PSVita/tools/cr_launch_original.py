import pathlib,shutil,subprocess,json,os
p=pathlib.Path('/Users/anezium/vita-j0/madness-spike/amr-data/cr-capture-20261115T180100')
b=pathlib.Path('/tmp/amr-cr-20261115T180100/build')
r=pathlib.Path('/Users/anezium/vita-j0/madness-spike/mac-run/alice-mac/out/build/mac-arm64-release')
for f in r.glob('*.dylib'):
 if not (b/f.name).exists(): (b/f.name).symlink_to(f)
if not (b/'vulkan').exists(): (b/'vulkan').symlink_to(r/'vulkan')
if not (p/'userdata').exists(): shutil.copytree('/Users/anezium/vita-j0/madness-spike/mac-run/bk/userdata',p/'userdata')
env=os.environ.copy();env['CR_PROBE_LOG']=str(p/'original.bin');env['CR_INPUT_FILE']=str(p/'input.txt')
cmd=[str(b/'alice-cr'),'--game_data_root=/Users/anezium/vita-j0/madness-spike/mac-run/game','--user_data_root='+str(p/'userdata'),'--mnk_mode=true','--input_backend=nop','--no-fullscreen','--window_width=1280','--window_height=720','--log_level=info']
with (p/'original-stdout.log').open('w') as log:
 proc=subprocess.Popen(cmd,cwd=p,env=env,stdout=log,stderr=subprocess.STDOUT,start_new_session=True)
(p/'owned-process.json').write_text(json.dumps({'pid':proc.pid,'command':cmd},indent=2))
print(proc.pid)
