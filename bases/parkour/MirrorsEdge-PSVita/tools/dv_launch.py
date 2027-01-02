"""Launch only the local original-game observer using a fresh private profile."""
import pathlib,shutil,subprocess,os,json,sys
root=pathlib.Path('/Users/anezium/vita-j0/madness-spike');proof=root/'amr-data/dw-proof-20261116T044353Z';p=proof/sys.argv[1];p.mkdir()
shutil.copytree(root/'amr-data/ground-truth/run2/userdata',p/'userdata');shutil.copyfile((proof/'stream.sav' if len(sys.argv)>2 else root/'amr-data/db-proof-20261115T205250/crafted-v2.sav'),next((p/'userdata').rglob('Alice2Checkpoint.sav/Alice2Checkpoint.sav')))
private=proof/'original-native'
if not private.exists():subprocess.run([sys.executable,str(pathlib.Path(__file__).with_name('dv_link.py')),str(root/'mac-run/alice-mac/out/build/mac-arm64-release'),str(private)],check=True)
control=p/'input.txt';control.write_text('0 0 0 0 0');env=os.environ.copy();env.update(DV_HEAP=str(p/"heap.bin"),DV_TRACE=str(p/"events.bin"),DF_ARGS=str(p/'args.bin'),DF_INPUT_LOG=str(p/'inputs.txt'),CZ_LOG=str(p/'trace.bin'),CZ_INPUT=str(control),ALICE_GT_LOG=str(p/'events.log'),ALICE_GT_FILES=str(p/'files.log'),XDG_CACHE_HOME=str(p/'cache'))
cmd=[str(private/'alice-cz'),'--game_data_root='+str(root/'mac-run/game'),'--user_data_root='+str(p/'userdata'),'--mnk_mode=true','--input_backend=nop','--no-fullscreen','--window_width=960','--window_height=544','--log_level=info']
with (p/'stdout.log').open('w') as log:proc=subprocess.Popen(cmd,cwd=p,env=env,stdout=log,stderr=subprocess.STDOUT,start_new_session=True)
(p/'owned.json').write_text(json.dumps({'pid':proc.pid,'command':cmd},indent=2));print(p,proc.pid)
