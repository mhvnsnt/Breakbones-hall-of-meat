# CC — GPU regression controls and completion observations
Private worktree `/tmp/amr-cc-20261115T1200`, branch `cc-gpu-20261115T1200`,
base `36edd276e6c04a8477b06daca401a42da486f3d7`; implementation `32d5c76`.
Host only; no main checkout edits, console/FTP/lock, Terminal windows, delegates,
recursive deletes, or writes to shared converted data. No gameplay/core changes.
Read BRIEF-RULES, startup/native/divergence docs, F/G, AU/BS/BU/BV/BY/CA,
att6–att9 console reports and both att10 logs; reviewed att6→att10 render diffs.
## Ranked hypotheses (causes remain unproved without hardware arms)
1. Presentation pacing/serialization: DisplayQueueFinish precedes Finish; callback
   SetFrameBuf(NEXTFRAME) then WaitVblankStart can dominate the old combined wait.
   Queue pending=1; BeginScene has neither display sync object, and no PadHeartbeat
   exists. This predates att6, but crossing a vblank boundary can amplify a small
   GPU increase. Split waits and notification latency separate presentation from work.
2. BS character vertex work/parameter traffic: new 28-instruction normal/light VP,
   U8N normal fetch at offset16, same 24-byte stride; per-section vertex uniforms
   grow from matrix16 to matrix16+ambient4+direction4 floats, fragment gains4.
   Reservations remain one vertex + one fragment per section (not extra draws);
   new char program pair/transitions may increase parameter/USSE pressure.
   Parameter buffer and all rings retain defaults; no size regression in this diff.
3. Single dynamic buffers: body, outfits, each NPC row have ONE CPU-written GPU
   stream, not double buffers. Skin happens BEFORE previous-frame wait: potential
   GPU/CPU overlap exists already in att6; BS/BV lengthen its exposure. BV writes
   normal bytes on lanes, BY alternates them; both retain position/UV writes each
   frame. wait_before_skin isolates ownership; do not infer a proven stall or fix.
4. Fragment grade/register/phase effects: BU adds literal ALU, no uniforms, samplers,
   pass or draw. CA cuts 65→54 / 58→46 instructions without improving wait; ALU-only
   explanation weak. grade0 uses exact att7 binaries (53 / 44 instructions), so it
   also reverses CA evaluation changes; an improvement would require follow-up.
5. Probe CPU reads: Alice samples ~24 uncached vertices/frame to bound 7 grid queries;
   NPC lights cached on first visibility. BS triangle readback every eighth frame
   caused att7 submit spikes; BV removed it. Remaining probes affect submit/CPU,
   not direct GPU execution. char_light0 bypasses queries as well as the lit pair.
6. Texture/state/scene changes: BS binds each character's own sampler resource;
   same diffuse fetch/filter, alpha/depth/blend policies and draw topology. BU/CA
   add no texture reads. BY adds a target, flush, second scene and upscale ONLY
   below scale1; default remains one scene. Extra UI allocation is static/tiny.
   BT startup changes do not add render work. Pixel count alone is insufficient:
   scale .85 saves ~3ms despite 28% fewer scene pixels; vblank can quantize this.
## Implementation and timing limits
run.cfg ablations default OFF: `char_light 0`, `grade 0`, `npc_draw 0`,
`alice_draw 0` (includes outfit), `skin_normals 0`; extra `wait_before_skin 1`.
Each nondefault logs `render bisect <key> <value>`; draws disabled retain all skin,
pose and simulation. char_light0 uses BQ tex_v/tex_f, full tint and original alpha.
skin_normals0 leaves normal bytes untouched, including outfit/fallback copies;
use char_light0 with it for appearance-independent CPU/store follow-up.
New `game GPU window frames 1..300` (then301..600/601..900) and `game GPU summary`
print min/median/p99 for display_queue_finish, gxm_finish, submit_to_vertex_done,
submit_to_fragment_done in ms; final frame drained once, no first-frame zero.
An observer waits on EndScene vertex/fragment notifications, armed before BeginScene;
no scene split/flush is added. Samples include submission and observer scheduling.
**Brief item2 is partial:** vertex-done is NOT GPU-start; SDK notifications carry
values, not hardware timestamps. Exact GPU start/end execution time is NOT provided.
No CPU latency is relabelled as GPU duration. Observer failure logs unavailable,
with latency -1; split wait statistics still report. Hardware validation remains open.
## Proof and deploy
363 units /0 failures (includes %z guard); CTest7/7 with AU absolute paths plus
AMR_ALICE_DIR=vita-skel. Render trace passes default and all8 light/Alice/NPC gates;
production observer host test covers early completion, serial reuse, drain/shutdown,
and unavailable fallback. 900/900 raw pawn/controller/route bits equal att10 clean;
amr_run two runs identical,9465 golden rows/181791 steps. No claim of live pad identity.
Vita Release links/SELF/VPK. Logs: `amr-data/cc-proof-20261115T1200/`.
Pre-grade sources/GXPs copied byte-exact from d7e5cd2, packed under new names:
tex_lit_f_nograde.gxp SHA256 cadcbeffc3439b4a128b440d3a8415bace5a12ac0ca7813fd8a8e30d753ffbbc
tex_char_f_nograde.gxp SHA256 5942418346dce6bf5af799c9d72ffb8018e8f26b2785ea85afcca00362023705
New eboot SHA256 38ff5ed9f06360960a8fd911949f7e362dd901605b3d5b97a653b40ebc885b11
VPK SHA256 109b364ee7630f254d6d79fbbabb1edf79da5e223f789f2e4bbb3d9f8f787357
Deploy eboot plus both new GXPs; existing GXPs/data unchanged; no cache recook needed.

## Proposed coordinator-only 20-minute slot (no hardware action here)
Six900-frame paced checkpoint arms, dt1/30, forward30–150, same att10 data, scale1,
audit/profile/PMU off; reset all switches between arms: A default; B char_light0;
C grade0; D npc_draw0; E alice_draw0; F wait_before_skin1. Capture900 raw bit rows
per arm; require identity and compare steady windows301..900, frame and split waits,
notification latencies and submit. Budget~3min/arm incl startup/restoration,2min margin.
B isolates character pair, C grade, D/E character populations, F buffer ownership;
if F changes skin/wait but not notification latency, treat as CPU overlap/re-timing.
If display dominates with flat notification latency, investigate vblank/sync next;
if B improves, next pair B vs B+skin_normals0 separates normal-store/CPU cost.
