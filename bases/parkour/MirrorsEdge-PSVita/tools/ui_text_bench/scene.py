"""The texts of a whole scene, on its real widgets: every step again with the PC functions, from the same settings.

    ME_TEXTS=texts.json amr_me_ui <packages> open <width> <height> <scene>
    python scene.py <packages> texts.json [...]

For each text: the box that the widget leaves to it, the size and the lines after the layout, the origin, the drop
shadow, and the four sides of every character. Each step of the PC gets the answer of the PC to the step before.
The style of a text is taken as it is: the bench of the styles proves that one.
"""
import json, pathlib, sys
from bench import Bench, h, real, token


def floats(words):
    return [real(int(w, 16)) for w in words]


REAL = {'view', 'edges', 'padding', 'least', 'scale', 'box', 'size', 'origin', 'parts', 'under', 'spacing', 'at', 'glyphs'}


def reals(v, key=None):
    """A whole number in the file is still a float: the bench passes each kind in its own way."""
    if isinstance(v, dict):
        return {k: reals(x, k) for k, x in v.items()}
    if isinstance(v, list):
        return [reals(x, key) for x in v]
    return float(v) if key in REAL else v


def check(bench, t):
    """What differs, step by step, and how many characters were compared."""
    number = {v['Name'].split('.')[-1]: i for i, v in enumerate(bench.fonts)}
    clip, clip_align, scale, auto, resolved, whole = t['rules']
    *least, clamp, minimum = t['least']
    font, view, edges = number[t['font']], tuple(t['view']), t['edges']
    out = []

    def same(step, pc, ours):
        if pc != ours:
            out.append(f'{step}: PC {pc} ours {ours}')

    place = (font, view, edges, t['docked'], resolved, auto, least, clamp, tuple(t['padding']))
    *box, height = bench.run(('B', *place, (0., 0.))).split()
    same('box', box, h(*t['box']).split())
    if any(n['picture'] for n in t['nodes']):
        return out + ['a picture in the text: not compared'], 0
    nodes = [(number[n['font']] if n['font'] else font, *n['spacing'], *n['align'], n['end'], n['text']) for n in t['nodes']]
    layout = ('T', int(view[0]), font, clip, clip_align, t['align'][0], scale, minimum, *floats(box), *t['scale'], nodes)
    size = bench.run(layout).split()[:2]
    same('size', size, h(*t['size']).split())
    wide, tall = floats(size)
    # The height, then the width. When only the far side is docked the PC writes the near one, else it writes the size.
    faces = [i for i in (1, 0) if auto >> i & 1 and not (t['docked'][i] and t['docked'][i + 2])]
    if faces:
        for i, got in zip(faces, bench.run(('A', *place, (wide, tall))).split()):
            ours = edges[i] if t['docked'][i + 2] else edges[i + 2] - edges[i]
            if abs(real(int(got, 16)) - ours) > 1e-4:
                out.append(f'{"height" if i else "width"} of the widget: PC {real(int(got, 16))} ours {ours}')
    origin = bench.run(('O', *place, (wide, tall), tuple(t['align']))).split()
    same('origin', origin, h(*t['origin']).split())
    bench.drawn_at = floats(origin)
    try:
        words = bench.run(layout).split()
    finally:
        bench.drawn_at = None
    runs = t['runs']
    drawn = words[len(words) - 3 * len(runs):]
    same('runs', [str(len(runs))] + drawn, words[len(words) - 3 * len(runs) - 1:][:1] + [w for r in runs for w in (*h(*r['at']).split(), token(r['text']))])
    if t['shadow']:
        under = bench.run(('S', number[t['shadow']], real(int(height, 16)), tuple(t['parts']), whole, floats(origin[:2]))).split()
        same('shadow', under, h(*t['under'], *t['origin'][:2]).split())
    done = at = 0
    for r in runs:
        if not r['text']:
            continue
        # The nodes are drawn in their order, and one that is wrapped makes several runs.
        at = next(i for i, n in enumerate(t['nodes']) if i >= at and n['font'] and r['text'] in n['text'])
        node = t['nodes'][at]
        got = bench.run(('D', number[node['font']], int(view[0]), *r['scale'], *node['spacing'], *r['at'], bool(whole), r['text'])).split()
        same('characters', got, [str(len(r['glyphs']))] + [w for g in r['glyphs'] for w in h(*g).split()])
        done += len(r['glyphs'])
    return out, done


def main():
    bench, bad = Bench(pathlib.Path(sys.argv[1])), 0
    for file in sys.argv[2:]:
        texts = [reals(json.loads(line)) for line in pathlib.Path(file).read_text(encoding='utf-8').splitlines()]
        characters = wrong = 0
        for t in texts:
            try:
                out, n = check(bench, t)
            except (RuntimeError, KeyError, StopIteration) as e:
                out, n = [f'not run: {e!r}'], 0
            characters += n
            wrong += bool(out)
            for line in out:
                print(f"  {t['widget']} {''.join(n['text'] for n in t['nodes'])[:40]!r} {line[:400]}")
        bad += wrong
        print(f'{pathlib.Path(file).name}: {len(texts)} texts, {len(texts) - wrong} the same bit for bit, {characters} characters', flush=True)
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()
