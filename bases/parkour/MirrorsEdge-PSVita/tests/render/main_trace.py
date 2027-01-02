"""Replay the main world pass with host GXM sinks. Run from the repository root."""
import argparse
from pathlib import Path
import subprocess as sp
import tempfile

p = argparse.ArgumentParser()
p.add_argument('build', type=Path)
p.add_argument('scenes', nargs='*')
p.add_argument('--route', nargs=2, action='append', metavar=('CAMS', 'ZONE'))
p.add_argument('--base', default='34b4f1e2')
p.add_argument('--sdk', type=Path, default=Path.home() / 'vitasdk')
p.add_argument('--sanitize', action='store_true')
p.add_argument('--check-only', action='store_true')
p.add_argument('--candidate', type=Path, default=Path('src/vita/render.cpp'))
a = p.parse_args()


def method(source, name):
    start = source.rindex('\n', 0, source.index('Renderer::' + name + '(')) + 1
    end = source.index('\n}', start) + 2
    return source[start:end]


def split(source):
    start = source.index('    const auto& movers = tables_.movers();', source.index('void Renderer::draw_frame('))
    head, tail = source[start:].split('    const uint64_t t_after_sort', 1)
    build, order = head.split('    }\n    sort_', 1)
    return build + '    }\n', '    sort_' + order, tail[tail.index('    auto same4'):tail.index('    if (!hsr_opaque_ || material_pass == 2) draw_shines')] + '    }\n'


file = Path('src/vita/render.cpp')
before = sp.check_output(['git', 'show', a.base + ':' + str(file)], text=True)
after = a.candidate.read_text(encoding='utf-8')
build, old, submit = split(before)
current, new, replay = split(after)
if new != old:
    raise RuntimeError('classification or sorting changed')
methods = [method(after, name) for name in (
    'prepare_scene_order', 'material_fragment_program', 'set_vertex_matrix', 'set_fragment_tint',
    'set_fragment_tints', 'set_lamp', 'bind_emission', 'bind_added_light')]
surfaces = Path('src/vita/render_surfaces.cpp').read_text(encoding='utf-8')
methods.extend(method(surfaces, name) for name in ('move_surface', 'bind_water'))

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    base_vertex = method(before, 'set_vertex_matrix').replace('Renderer::set_vertex_matrix', 'base_vertex')
    build = build.replace('set_vertex_matrix(', 'base_vertex(')

    def loop(classify, sort, submit):
        return (classify + '    if (stamps) stamps[0]=std::clock();\n' + sort +
                '    if (stamps) stamps[1]=std::clock();\n' + submit)

    for name, body in [('before', loop(build, old, submit)), ('after', loop(current, new, replay)),
                       ('methods', '\n'.join(methods)), ('base_vertex', base_vertex)]:
        (root / (name + '.inc')).write_text(body, encoding='utf-8')
    flags = ['-O1', '-fsanitize=address,undefined', '-fno-sanitize-recover=all'] if a.sanitize else ['-O3']
    objects = a.build / 'CMakeFiles/amr_unit_tests.dir/src/vita'
    sp.run(['clang++', '-std=c++17', '-ffp-contract=off', *flags, '-I'+tmp, '-Isrc', '-Itools',
            '-idirafter', str(a.sdk / 'arm-vita-eabi/include'), '-DAMR_TEST_SWITCHES', '-DAMR_WORK_COUNTS',
            'tests/render/main_trace.cpp', *(str(objects / (f + '.cpp.o')) for f in
            ('scene_file', 'scene_batch', 'scene_lod', 'scene_lod_stream', 'camera')),
            str(a.build / 'libamr_core.a'), '-L/opt/homebrew/lib', '-llzo2', '-llz4', '-lz', '-lzstd',
            '-o', str(root / 'trace')], check=True)
    if a.route and len(a.route) != len(a.scenes):
        p.error('supply one --route per scene')
    args = []
    for i, scene in enumerate(a.scenes):
        args.append(scene)
        if a.route:
            args.extend(['--route', *a.route[i]])
    sp.run([str(root / 'trace'), *(['--check-only'] if a.check_only else []), *args], check=True)
