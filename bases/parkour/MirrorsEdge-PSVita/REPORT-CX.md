# CX — Recovered PC resolve; corrected post path, incomplete PC fidelity

Branch `cx-bright-20261115T201822`, base `bc0c8cc`; private worktree
`/tmp/amr-cx-20261115T201822`. No main-checkout/bottle/shared vita-* edits,
console/FTP/port/lock access, PC-game input/launch, delegates or Terminal windows.
Compiler stopped/waited; `closure.json` verifies PID absent. Proof root: `/Users/anezium/vita-j0/madness-spike/amr-data/cx-proof-20261115T201822/`.

**Confirmed:** our polynomial grade was not the PC grade. The PC saved profile
also differs: GameConfig_PC.CFG float48 = **3.27519989**, Mac BK/BN float48 =
**2.20000005**. Ini DisplayGamma=2.2 and UIDataStore_Gamma do not establish the
saved setting. Cooked get/setGammaConfig accesses AliceGameEngine.Gamma;
ExecGammaConfig sends the Gamma viewport command (`gamma-script.txt`).

`inspect_pc.py` decoded **212 global / 45,890 material SM3 programs**, validated
length/END and CTAB bindings; `analyse_cache.py` resolves shader-type FNames.
Input hashes/disassemblies stay in proof. Directional lightmap family: `I=colour*colourScale*dot(direction*dirScale,1/3)`
for flat normals; normal-mapped variants square clamped RNM projections, not
coefficient samples. Simple family: one sample*scale. No implicit 2x or signed
remap. This agrees with our VSC/RGB9E5 bake; regenerated VSC/atlas/probes are
**byte-identical to CV**. PC sampler sRGB state is not encoded in SM3 bytecode.

Global cache offsets: gamma-only `0xaa86`, dynamic exposure `0x170de`, uber
resolve `0x194bd`, uber-gamma `0x190c8`, screen copy `0x29687` (one texture read).
Zero-bloom/DOF uber math (colour scale1, overlay0):
`T=1-exp2(-1.7*C); Q=pow(max(abs(saturate(T-Shadows)/HighLights),1e-6),MidTones);`
`D=.65*Q+.35*dot(Q,(.3,.59,.11)); output=pow(max(saturate(D),1e-6),1/Gamma)`.
Original Xenos CPU helpers sub_8244E5E8/E6C0/82450730/82451608 establish reciprocal
highlights, raw midtones and .3/.59/.11 weights. No recompiled source is copied.
Dynamic exposure separately multiplies C by clamp(MiddleGray/adaptedLuminance,
min,max); adaptation/bloom/DOF live values were not recovered.

**Implementation:** default `grade_mode post` undoes our PWL scene-storage
transfer, then evaluates that PC specialization. `display_gamma 1..4` is validated,
logged and bound to the post program; default2.2, PC-profile control3.2752.
Host: `--grade-mode post --display-gamma 3.2752`. Historical fragment/lean/off controls, baked lighting, gameplay, scene target and number of passes stay intact.
Red/green highlight factor2, blue1; midtone powers1.25/1.25/1.15; gamma exponent
1/2.2 or1/3.2752. Profile alone maps output x to x^(2.2/3.2752): codes3/6/20
become about13/21/46. It explains substantial PC/Mac darkness without multiplying
lightmaps, but does not prove the Mac emulator's entire display path is correct.

Mean max-RGB /255, CV fixed-fraction f35 regions (`regions.json`):

| | before | CX gamma2.2 | CX gamma3.2752 | PC capture |
|---|---:|---:|---:|---:|
| floor near | 19.2 | 40.1 | 73.4 | 42.9 |
| wall past pillar | 6.3 | 19.5 | 44.8 | 34.9 |
| ceiling | 2.7 | 10.2 | 29.1 | 31.7 |

`sheet-{f35,hall,bedroom,wardrobe,window}.png`: PC | before | nominal | profile.
Rebuilt bc0c8cc baseline matches all five retained CV renders exactly. PC cameras
are different: these are region/appearance comparisons, not matched pixels.
Profile overshoots the floor1.71x. **Full PC match is not established.** Exact
corridor shader GUID/draw/sRGB state, protected PC CPU constants and exposure
remain unresolved. Our encoded RGBA8 target clips HDR and quantizes shadows;
subtraction exposes banding, and encoded blending/upscale differs from PC HDR.
A guessed exposure multiplier was not fitted. Windowed Wine ramp behaviour was
not measured: ignoring a ramp cannot remove shader-side gamma. No hard capture
bound follows without calibration; profile effects above are conditional bounds.

**Checks:**388 units0 failures, including %z guard; CTest7/7 with AU env plus
AMR_ALICE_DIR=vita-skel; render trace all gates pass (post gamma ownership too).
900/900 raw gameplay bits equal CV; script smoke deterministic9465 rows/181791 steps.
Firmware quad **424->808 B,13->43 primary,0 secondary,1 fetch**; lit/character
post remain872/756 B,42/35 instructions,2/1 fetches. No hardware timing; +30
full-screen instructions must be measured against the ~18ms device baseline.
Release [VELF](/tmp/amr-cx-20261115T201822/build/vita-cx/amr_vita.velf),
[SELF](/tmp/amr-cx-20261115T201822/build/vita-cx/eboot.bin),
[VPK](/tmp/amr-cx-20261115T201822/build/vita-cx/amr_vita.vpk) link; VPK shader matches.
