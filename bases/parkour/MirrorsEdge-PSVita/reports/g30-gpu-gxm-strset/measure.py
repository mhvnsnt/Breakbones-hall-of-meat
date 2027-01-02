"""Reproduce the Mac scene comparison from private route logs and a Release test build."""
import argparse
import collections
import csv
import hashlib
from pathlib import Path
import statistics
import subprocess as sp
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
BASE = 'd27d32d96a042576b30d68ec3e7970e335435326'
SCENES = [('04', 'scaffolding_stat'), ('05', 'Mall_Ambush'), ('06', 'TO_arena'), ('01b', 'Avenue')]


def compile_probe(tmp, build, sdk, tag, pixels=False):
    """Use the production bodies verbatim. Exclude unrelated passes from both sides."""
    source = ROOT / 'src'
    if tag == 'base':
        source = tmp / 'src'
        (source / 'vita').mkdir(parents=True)
        for file in ('render.h', 'render.cpp'):
            data = sp.check_output(['git', 'show', f'{BASE}:src/vita/{file}'], cwd=ROOT)
            (source / 'vita' / file).write_bytes(data)
    text = (source / 'vita/render.cpp').read_text(encoding='utf-8')

    def method(name):
        start = text.rindex('\n', 0, text.index('Renderer::' + name + '(')) + 1
        return text[start:text.index('\n}', start) + 2]

    names = ['material_fragment_program', 'set_vertex_matrix', 'set_fragment_tint',
             'set_fragment_tints', 'set_lamp']
    if tag == 'final':
        names.append('prepare_scene_order')
    body = method('draw_frame')
    begin = body.index('    stats_.scene_draws = stats_.scene_triangles')
    end = body.index('    if (!hsr_opaque_ || material_pass == 2) draw_shines')
    marks = body.index('    if (!hsr_opaque_ || material_pass == 2) draw_marks')
    blend = body.index('    // Blended materials, sorted')
    if not begin < marks < blend < end:
        raise ValueError('draw_frame layout changed')
    intro = """
    const auto& scene_draws = lod_stream_.draws();
    const auto& draw_centers = lod_stream_.centers();
    const bool audit_no_lightmap = false, audit_white_diffuse = false;
    float wvp[16];
    camera_view_projection(camera,960.f/544,wvp);
"""
    frame = body[:body.index('{') + 1] + intro + body[begin:marks] + body[blend:end] + '\n    }\n}'
    part = tmp / (tag + '.inc')
    part.write_text('\n'.join([method(n) for n in names] + [frame]), encoding='utf-8')
    objects = build / 'CMakeFiles/amr_unit_tests.dir/src/vita'
    units = ('scene_file', 'scene_batch', 'scene_lod', 'scene_lod_stream', 'camera')
    sp.run(['clang++', '-std=c++17', '-O3', '-DNDEBUG', '-ffp-contract=off', '-DAMR_TEST_SWITCHES',
            '-DAMR_WORK_COUNTS', '-DAMR_FIGHT_DIAGNOSTICS', f'-DMETHOD_FILE="{part}"',
            f'-DCANDIDATE={int(tag == "final")}', f'-I{source}', f'-I{ROOT}/src', f'-I{ROOT}/tools',
            f'-I{build}/generated', '-idirafter', sdk / 'arm-vita-eabi/include', HERE / 'probe.cpp',
            *(['-DCHECK_PIXELS', tmp / 'pixels.o'] if pixels else []),
            *(objects / (name + '.cpp.o') for name in units), build / 'libamr_core.a',
            build / 'libamr_skin.a', '-L/opt/homebrew/lib', '-llzo2', '-llz4', '-lzstd', '-lz',
            '-o', tmp / tag], check=True)


def cameras(log, checkpoint, out):
    with (log / 'play.tsv.cost.tsv').open(encoding='utf-8') as f:
        times = {int(row['frame']) for row in csv.DictReader(f, delimiter='\t')
                 if row['checkpoint'] == checkpoint}
    zones = collections.defaultdict(list)
    with (log / 'play.tsv.cameras.tsv').open(encoding='utf-8') as f:
        for line in f:
            if line.startswith('#'):
                continue
            zone, tick, *values = line.split()
            if int(tick[1:]) in times:
                zones[zone].append(' '.join([tick[1:], *values[:6]]))
    zone = max(zones, key=lambda z: len(zones[z]))
    poses = zones[zone]
    if len(poses) < 90:
        raise ValueError(checkpoint)
    start = (len(poses) - 90) // 2
    out.write_text('\n'.join(poses[start:start + 90]) + '\n', encoding='utf-8')
    return zone


def measure(tmp, scene, poses):
    reference = None
    samples = collections.defaultdict(list)
    for order in [('base', 'final'), ('final', 'base')] * 2:
        for tag in order:
            digest = tmp / 'frames.sha256'
            data = sp.check_output([tmp / tag, scene, poses, digest], text=True)
            rows = list(csv.DictReader(data.splitlines()))
            if len(rows) != 90 or digest.stat().st_size != 90 * 32:
                raise ValueError('incomplete run')
            fields = list(rows[0])[1:13]
            current = (digest.read_bytes(), [[r[k] for k in ['tick', *fields]] for r in rows])
            if reference is None:
                reference = current
            if current != reference:
                raise ValueError(f'command or counter mismatch on {tag} {scene}')
            if tag == 'final' and any(int(r['allocs']) or int(r['steady']) for r in rows):
                raise ValueError(f'allocation on {scene}')
            samples[tag].extend(rows)
    print(rows[0]['tick'], rows[-1]['tick'], hashlib.sha256(reference[0]).hexdigest())
    print({k: sum(int(r[k]) for r in rows) for k in fields})
    for tag, data in samples.items():
        print(tag, {k: sum(int(r[k]) for r in data[:90]) for k in ('allocs', 'steady')})
        for k in ('ins', 'cpu', 'cycles'):
            values = [int(r[k]) for r in data]
            runs = [statistics.median(values[i:i+90]) for i in range(0, 360, 90)]
            print(k, statistics.median(values), runs, flush=True)


def compile_pixels(tmp, build):
    preview = (ROOT / 'src/host/amr_meshes.cpp').read_text(encoding='utf-8')
    preview = preview[:preview.index('\nint main(')]
    start = preview.index('    std::vector<std::pair<float,size_t>> blended;', preview.index('void render_view('))
    end = preview.index('    if (overdraw_proof)', start)
    preview = preview[:start] + '    for (const auto& d : scene.draws) ordered.push_back(&d);\n' + preview[end:]
    sink = '    write_png(path, color.data(), w, h);'
    if preview.count(sink) != 1:
        raise ValueError('host preview sink changed')
    preview = preview.replace('void render_view(', 'static std::ostream* pixel_sink;\nvoid render_view(')
    preview = preview.replace(sink, '''
    if (std::none_of(owners.begin(), owners.end(), [](int i) { return i >= 0; }))
        throw std::runtime_error("empty frame");
    pixel_sink->write(reinterpret_cast<const char*>(color.data()), color.size());''')
    (tmp / 'preview.inc').write_text(preview, encoding='utf-8')
    sp.run(['clang++', '-std=c++17', '-O3', '-DNDEBUG', '-ffp-contract=off', '-DAMR_TEST_SWITCHES',
            '-DAMR_WORK_COUNTS', '-DAMR_FIGHT_DIAGNOSTICS', f'-I{tmp}', f'-I{ROOT}/src',
            f'-I{ROOT}/tools', f'-I{build}/generated', '-c', HERE / 'pixels.cpp', '-o', tmp / 'pixels.o'],
           check=True)


def compare_pixels(tmp, scene, poses):
    outputs = [tmp / (tag + '.rgba') for tag in ('base', 'final')]
    for tag, out in zip(('base', 'final'), outputs):
        sp.run([tmp / tag, scene, poses, out], stdout=sp.DEVNULL, check=True)
    digest = hashlib.sha256()
    size = 960 * 544 * 4
    with outputs[0].open('rb') as a, outputs[1].open('rb') as b:
        for frame in range(90):
            rgba = a.read(size)
            if len(rgba) != size or rgba != b.read(size):
                raise ValueError(f'pixel mismatch or missing frame {frame} on {scene}')
            digest.update(rgba)
        if a.read(1) or b.read(1):
            raise ValueError('unexpected trailing pixels')
    print('90 RGBA frames identical', digest.hexdigest(), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, required=True)
    parser.add_argument('--pixels', action='store_true', help='compare raw software frames instead of timing')
    parser.add_argument('--sdk', type=Path, default=Path.home() / 'vitasdk')
    parser.add_argument('--logs', type=Path, required=True, help='parent of base-parity-01b, 04, 05, 06')
    parser.add_argument('--stages', type=Path, required=True, help='parent of sp01b, sp04, sp05, sp06')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as work:
        tmp = Path(work)
        if args.pixels:
            compile_pixels(tmp, args.build)
        for tag in ('base', 'final'):
            compile_probe(tmp, args.build, args.sdk, tag, args.pixels)
        for chapter, name in SCENES:
            poses = tmp / 'poses'
            zone = cameras(args.logs / ('base-parity-' + chapter), name, poses)
            scene, = (args.stages / ('sp' + chapter) / zone / 'scene').glob('*.vsc')
            print(name, zone, flush=True)
            if args.pixels:
                compare_pixels(tmp, scene, poses)
            else:
                measure(tmp, scene, poses)


if __name__ == '__main__':
    main()
