# PC post LUT qualification (DP)

`run.cfg post_impl math|lut` defaults to **math**. It applies only with
`grade_mode post`, in both scene and game. Invalid values retain the default.
No console acceptance or default change is implied by the host proof.

The 4096x1 RGBA16F linear-clamped texture stores the three independent PC
midtone outputs Q, including the encoded-scene PWL decode, exponential tone
curve, shadow subtraction and highlight division. The exact .3/.59/.11
luminance mix, .65/.35 desaturation and final display-gamma power remain ALU.
This avoids the dark-axis interpolation errors of a small 3D colour cube.
The CPU table and reference sampler use the actual half-float serialized values,
rounding to nearest even. Coordinates map endpoints to texel centres; the scene
is sampled before grading, preserving the existing bilinear upscale ordering.
Alpha is copied. Scene format, HSR, depth, blend and overlay are unchanged.

The table occupies 32768 GPU bytes plus 32768 CPU bytes. The initial gamma is
validated in [1,4]. A changed gamma regenerates the table (Q itself is gamma
independent), drains previous GPU reads before any new scene begins, and then
uploads it; the exact inverse gamma is bound every post draw. There is no
per-frame regeneration or fence when gamma is unchanged. Shutdown frees the
mapped block after the existing GPU drain. No mipmap or sRGB conversion applies.

Firmware compilation: math 808 bytes / 43 primary / 1 texture read;
LUT 624 bytes / 28 primary / 4 texture reads; both zero secondary instructions,
no discard. **The <=15-primary target is missed.** This is a 35% static
instruction reduction, with three extra dependent reads. No GPU speedup is
claimed: the coordinator must compare completion tails, missed vblanks and
matched stills before accepting the opt-in. The exact gamma ALU is intentionally
retained to avoid additional shadow quantization from a uniform gamma table.

`amr_post_lut_proof scene textures out x y z yaw pitch hfov cull preserve`
renders math and LUT at gamma2.2 and3.2752 using the production host rasterizer.
L1 uses CX's five views with its no-cull host convention; W1 uses DD's first two
views with runtime frustum/culling and preserved batching. Output is 960x544.
The host CLI also accepts `--grade-mode post_lut` as a proof-only control.
The static proof excludes live characters and approximates GPU filtering with
base-mip bilinear texture samples. It proves the post substitution, not complete
PC fidelity, hardware fp16 arithmetic, or firmware sampler precision.

`tools/console/sessions/dp-postlut-{scene,game}.json` contain paired math/LUT
arms with HSR1 and present_sync gpu, W1v0/v1 and L1 scene controls, plus the
paced 900-tick L1 route with pipeline1. Both evaluators require the logged
implementation identity. Generate with host-only `driver.py make-session`.
Do not run prepare as part of this host task. Acceptance remains coordinator work.

## Console A/B and default (2026-11-16 04:25, Vita, scene mode, hsr 1, present_sync gpu)
Fragment completion medians, math → lut: W1 v0 38.41 → 36.44 ms; W1 v1 17.08 → 16.66 ms (vblank floor);
L1 control 16.66 → 16.66 ms. Vertex unchanged. Host error max 1/255, p99 0. Default changed to `lut`.
