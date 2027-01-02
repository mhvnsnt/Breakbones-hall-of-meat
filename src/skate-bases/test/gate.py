#!/usr/bin/env python3
"""Wave-1 gate: real decoded Skate 3 ABIN clip through native 36-bone playback,
Euphoria behavior selector, advertising placements. Muse Fringe."""
import zipfile, json, subprocess, tempfile, os, pathlib
ROOT = pathlib.Path(__file__).resolve().parents[3]
PACKS = ROOT/"crossgame-packs/breakbones-skate-abin-dec26/packs"
def load(pack):
    z = zipfile.ZipFile(PACKS/pack)
    idx = [n for n in z.namelist() if n.endswith("index.json")][0]
    return z, json.loads(z.read(idx)), idx.rsplit("/",1)[0]
cases = []
z, d, pre = load("breakbones-skate3-skaterbodypres-decoded-00.zip")
cases.append(("RIG_TPOSE", d["hierarchy"]["parents"], d["poses"][0], z.read(f"{pre}/{d['poses'][0]['file']}")))
_, d2, _ = load("breakbones-skate3-onboard-decoded-04.zip")  # index.json lives in last pack
z2 = zipfile.ZipFile(PACKS/"breakbones-skate3-onboard-decoded-00.zip")
clip = d2["clips"][1]
cases.append((clip["name"], d2["hierarchy"]["parents"], clip, z2.read(f"OnBoard/{clip['file']}")))
print("onboard clips in index:", len(d2["clips"]), "tested:", clip["name"], clip["frames"], "frames")
with tempfile.TemporaryDirectory() as td:
    meta = []
    for i,(name,parents,c,data) in enumerate(cases):
        p = os.path.join(td, f"c{i}.sqtbin"); open(p,"wb").write(data)
        meta.append({"name":name,"parents":parents,"frames":c["frames"],"bones":c["bones"],"path":p})
    mp = os.path.join(td,"meta.json"); json.dump(meta, open(mp,"w"))
    runner = os.path.join(td,"run.mjs")
    open(runner,"w").write(f"""
import fs from 'node:fs';
import {{ parseSqtbin, validateClip }} from '{ROOT}/src/skate-bases/abin36.mjs';
import {{ selectEuphoriaBehavior, EUPHORIA_BEHAVIORS }} from '{ROOT}/src/skate-bases/euphoria-behaviors.mjs';
import {{ ADVERTISING }} from '{ROOT}/src/skate-bases/advertising.mjs';
const meta = JSON.parse(fs.readFileSync('{mp}','utf8')); let fail=0;
for (const c of meta) {{
  const buf = fs.readFileSync(c.path);
  const floats = parseSqtbin(new Uint8Array(buf), c.frames, c.bones);
  const v = validateClip(floats, c.frames, c.parents, c.bones);
  console.log(c.name, JSON.stringify(v)); if (!v.ok || v.bones!==36) fail++;
}}
const cases = [[{{airborne:true,speed:9}},'windmill'],[{{airborne:true,nearGrab:true}},'grab'],
 [{{contact:true,impact:20,broken:2}},'writhe'],[{{contact:true,speed:5}},'stagger'],
 [{{contact:true,speed:0}},'getUp'],[{{conscious:false,contact:true}},'writhe']];
for (const [s,want] of cases) {{ const got=selectEuphoriaBehavior(s);
  console.log('behavior',JSON.stringify(s),got); if(got!==want) fail++; }}
console.log('behaviors', EUPHORIA_BEHAVIORS.join(','));
console.log('advertising', ADVERTISING.handle, ADVERTISING.placements.join(','));
if (!ADVERTISING.placements.includes('hospitalBill') || !ADVERTISING.placements.includes('billboards')) fail++;
process.exit(fail?1:0);
""")
    r = subprocess.run(["node", runner], capture_output=True, text=True)
    print(r.stdout); print(r.stderr)
    raise SystemExit(r.returncode)
