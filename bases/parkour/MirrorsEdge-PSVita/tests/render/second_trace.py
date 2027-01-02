"""Compile the two production submission loops against the same host command sink."""
import argparse
from pathlib import Path
import subprocess as sp
import tempfile

p = argparse.ArgumentParser()
p.add_argument('build', type=Path)
p.add_argument('scenes', nargs='*')
p.add_argument('--base', default='34b4f1e2')
p.add_argument('--sanitize', action='store_true')
p.add_argument('--candidate', type=Path, default=Path('src/vita/render_second.cpp'))
a = p.parse_args()
source = 'src/vita/render_second.cpp'
before = sp.check_output(['git', 'show', a.base + ':' + source], text=True)
after = a.candidate.read_text(encoding='utf-8')
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    for name, code in [('before', before), ('after', after)]:
        loop = code[code.index('\n', code.index('eye.z = view.eye[2]')):code.index('    sceGxmMidSceneFlush')]
        (root / (name + '.inc')).write_text(loop, encoding='utf-8')
    tint = before[before.index('void Renderer::second_tint'):before.index('bool Renderer::ask_small_picture')]
    (root / 'tint.inc').write_text(tint.replace('Renderer::', ''), encoding='utf-8')
    obj = a.build / 'CMakeFiles/amr_unit_tests.dir/src/vita/scene_file.cpp.o'
    flags = ['-O1', '-fsanitize=address,undefined', '-fno-sanitize-recover=all'] if a.sanitize else ['-O3']
    sp.run(['clang++', '-std=c++17', '-ffp-contract=off', *flags, '-Isrc', '-I'+tmp,
            '-DAMR_TEST_SWITCHES', '-DAMR_WORK_COUNTS', 'tests/render/second_trace.cpp',
            str(obj), str(obj.with_name('camera.cpp.o')), str(a.build / 'libamr_core.a'), '-L/opt/homebrew/lib', '-llzo2', '-llz4',
            '-lz', '-lzstd', '-o', str(root / 'trace')], check=True)
    sp.run([str(root / 'trace'), *a.scenes], check=True)
