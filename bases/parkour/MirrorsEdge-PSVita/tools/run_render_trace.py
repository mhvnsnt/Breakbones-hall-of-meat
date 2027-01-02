#!/usr/bin/env python3
"""Host GXM command-contract test. No emulator or console; needs VitaSDK headers.
Extracts the unmodified production submission methods, stubs GXM command sinks,
and checks program/uniform ownership at each draw (not GPU rasterization).
"""
import argparse
import json
import os
from pathlib import Path
import subprocess

p = argparse.ArgumentParser()
p.add_argument('--build', default='build/host-aq')
p.add_argument('--sdk', default=os.environ.get('VITASDK', '/Users/anezium/vitasdk'))
a = p.parse_args()
root = Path(__file__).resolve().parents[1]
build = (root / a.build).resolve()
build.mkdir(parents=True, exist_ok=True)
s = (root / 'src/vita/render.cpp').read_text()
names = ['material_fragment_program', 'bind_material_fragment', 'collect_presents', 'log_present', 'report_presents', 'wait_previous_frame', 'set_vertex_matrix', 'set_fragment_tint', 'set_fragment_tints',
         'set_identity_wvp', 'set_ui_wvp', 'draw_text', 'draw_frame',
         'set_character_uniforms', 'set_character_fragment', 'character_bounds',
         'update_character_light', 'update_npc_light', 'character_vertices', 'draw_upscale_quad']
(build / 'display_contract.inc').write_text(s[s.index('struct DisplayData {'):s.index('// IEEE half')])
# set_character_uniforms uses the same fixed light as a roof with no probes.
parts = [s[s.index('constexpr CharacterLight kRooftopLight'):s.index('constexpr int kMaxUiQuads')]]
for name in names:
    # Any return type: the method starts on the line that carries its name.
    at = s.index('Renderer::' + name + '(')
    start = s.rindex('\n', 0, at) + 1
    body = s.index('{', start)
    depth, end = 1, body + 1
    while depth:
        depth += (s[end] == '{') - (s[end] == '}')
        end += 1
    parts.append(s[start:end])
(build / 'render_methods.inc').write_text('\n'.join(parts))
subprocess.run(['clang++', '-std=c++17', '-Isrc', '-I' + str(build), '-idirafter',
                a.sdk + '/arm-vita-eabi/include', 'tests/render/trace.cpp',
                'src/vita/camera.cpp', 'src/vita/npc_light.cpp', 'src/vita/scene_lod.cpp', 'src/core/cache_hash.cpp',
                'src/vita/scene_lod_stream.cpp',
                'src/vita/frame_pipeline.cpp', 'src/vita/skin_ring.cpp', 'src/core/detmath.cpp', '-pthread',
                '-o', str(build / 'render_trace')], cwd=root, check=True)
subprocess.run([str(build / 'render_trace')], cwd=root, check=True,
               env={**os.environ, 'AMR_TRACE_PRESENT_LOG': str(build / 'present_trace.log'),
                    'AMR_TRACE_CADENCE_LOG': str(build / 'cadence_trace.log')})
cadence = json.loads(subprocess.check_output(
    ['python3', 'tools/console/display_cadence.py', str(build / 'cadence_trace.log')], cwd=root))
if cadence['intervals'] != 8191 or cadence['vblank_deltas'] != {'1': 8191} or cadence['p99_ms'] != .001:
    raise RuntimeError('Unexpected callback timing from the synthetic process clock')
subprocess.run(['python3', 'tools/present_histogram.py', str(build / 'present_trace.log'),
                '--first', '301', '--last', '900'], cwd=root, check=True)

subprocess.run(['clang++', '-std=c++17', '-pthread', '-Isrc', '-idirafter',
                a.sdk + '/arm-vita-eabi/include', 'tests/render/gpu_timing.cpp',
                'src/vita/gpu_timing.cpp', '-o', str(build / 'gpu_timing_test')],
               cwd=root, check=True)
subprocess.run([str(build / 'gpu_timing_test')], cwd=root, check=True, timeout=15)
