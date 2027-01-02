"""Every case of the bench, in parts at the same time, and one table. Started by all.sh.

    python run_all.py --out TABLE.tsv [--jobs 2] [--tables DIR-OR-TSV ...] [--before TABLE.tsv] [case ...]

A line of TABLE is: case, address, verdict (same, near, differs, hidden input, not run), what the tables expect, title, note.
A case that cannot run is red. So is a row of the older tables that says same or near and that no case answers here: its
address stands in the table with the verdict "not run". --before is the table of an earlier run: a case that was same or near
there and is not so here is listed, also when it is gone.
"""
import argparse, collections, concurrent.futures as futures, csv, pathlib, sys, time, traceback

GOOD = ('same', 'near')
HEAD = 'case address verdict expected seconds title ours inputs branches largest_difference first_failing_input note'.split()


def read(path):
    with open(path, encoding='utf-8', newline='') as f:
        return list(csv.DictReader(f, delimiter='\t', quoting=csv.QUOTE_NONE))


def one(name):
    """In a worker: one case, and whatever goes wrong as a row."""
    import bench
    from cases import CASES
    if not hasattr(one, 'loaded'):
        one.loaded = bench.Layout(), bench.Image()
    case = next(c for c in CASES if c.name == name)
    t0 = time.time()
    try:
        r = bench.run_case(case, *one.loaded, 4000)
        address, title, ours, inputs, branches, verdict, worst, first, note = bench.table_row(r)
    except Exception as e:  # any end of a case is a row
        text = str(e) if isinstance(e, bench.BenchFailure) else traceback.format_exc(limit=-2).strip()
        address, title, ours, inputs, branches, verdict, worst, first, note = f'0x{case.pc:08x}', case.title, case.ours, '0', '0/0', 'not run', '', '', text
    clean = lambda x: ' '.join(str(x).split())
    return dict(zip(HEAD, map(clean, (name, address, verdict, '', f'{time.time() - t0:.1f}', title, ours, inputs, branches, worst, first, note))))


def expected(tables):
    """(address, title) -> the best verdict in the older tables."""
    out = {}
    for path in [p for t in tables for p in (sorted(pathlib.Path(t).glob('*.tsv')) if pathlib.Path(t).is_dir() else [t])]:
        for r in read(path):
            key = r['address'], r['name']
            if key not in out or r['verdict'] == 'same':
                out[key] = r['verdict']
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('names', nargs='*')
    ap.add_argument('--out', required=True)
    ap.add_argument('--jobs', type=int, default=2)
    ap.add_argument('--tables', nargs='*', default=[])
    ap.add_argument('--before')
    a = ap.parse_args()
    from cases import CASES
    names = [c.name for c in CASES]
    twice = [n for n, k in collections.Counter(names).items() if k > 1]
    if twice:
        sys.exit(f'two cases have the same name: {twice}')
    if set(a.names) - set(names):
        sys.exit(f'no such case: {sorted(set(a.names) - set(names))}')
    todo, rows, t0 = a.names or names, {}, time.time()
    before = {r['case']: r for r in read(a.before)} if a.before else {}
    todo = sorted(todo, key=lambda n: -float(before.get(n, {}).get('seconds') or 0))  # the long ones first
    wanted = expected(a.tables)  # read first: a wrong path must not cost a run
    left = list(todo)
    seen = open(a.out + '.part', 'w', encoding='utf-8')  # what is red already, while the others run
    while left:  # a worker that dies takes the others of its pool with it: they start again, one at a time
        jobs = a.jobs if left == todo else 1
        with futures.ProcessPoolExecutor(jobs) as pool:
            running = {pool.submit(one, n): n for n in (left if jobs > 1 or len(left) == 1 else left[:1])}
            for f in futures.as_completed(running):
                try:
                    rows[running[f]] = r = f.result()
                    if r['verdict'] not in GOOD:
                        print(len(rows), r['case'], r['address'], r['verdict'], (r['largest_difference'] or r['note'])[:300], sep='\t', file=seen, flush=True)
                except futures.process.BrokenProcessPool:
                    if jobs == 1:
                        case = next(c for c in CASES if c.name == running[f])
                        rows[running[f]] = dict.fromkeys(HEAD, '') | dict(case=case.name, address=f'0x{case.pc:08x}', title=case.title, verdict='not run', note='the program of the bench died')
        left = [n for n in left if n not in rows]
    here = {(r['address'], r['title']) for r in rows.values()}
    addresses = {r['address'] for r in rows.values()}
    for r in rows.values():
        r['expected'] = wanted.get((r['address'], r['title']), '')
    table = [rows[n] for n in names if n in rows]
    if not a.names:
        by_name = {c.name: c for c in CASES}
        for (address, title), verdict in sorted(wanted.items()):
            if verdict in GOOD and (address, title) not in here:
                around = [n for n, c in by_name.items() if n in rows and any(lo <= int(address, 16) < hi for lo, hi in ((c.pc, c.end), *c.code))]
                if around and address not in addresses:  # it runs inside other cases: as good as the best of them
                    best = min(around, key=lambda n: (*GOOD, 'differs', 'hidden input', 'not run').index(rows[n]['verdict']))
                    table.append(dict.fromkeys(HEAD, '') | dict(case='-', address=address, title=title, verdict='inside' if rows[best]['verdict'] in GOOD else 'not run', expected=verdict, note=f'runs inside {best}, {rows[best]["verdict"]}'))
                    continue
                note = 'another title at this address has a case' if address in addresses else 'a row of the older tables, and no case for it'
                table.append(dict.fromkeys(HEAD, '') | dict(case='-', address=address, title=title, verdict='renamed' if address in addresses else 'not run', expected=verdict, note=note))
    pathlib.Path(a.out).write_text('\n'.join('\t'.join(r[h] for h in HEAD) for r in [dict(zip(HEAD, HEAD))] + table) + '\n', encoding='utf-8')
    count = collections.Counter(r['verdict'] for r in table if r['case'] != '-')
    print(f'{len(rows)} cases in {time.time() - t0:.0f} s:', ', '.join(f'{k} {v}' for k, v in count.most_common()),
          f'| rows without a case: {sum(r["case"] == "-" and r["verdict"] == "not run" for r in table)}')
    lost = [r for r in table if r['expected'] in GOOD and r['verdict'] not in (*GOOD, 'renamed', 'inside')]
    if a.before:
        lost += [dict(b, note='was ' + b['verdict'] + '; now ' + (rows[n]['verdict'] + ': ' + rows[n]['note'] if n in rows else 'gone')) for n, b in before.items()
                 if b['verdict'] in GOOD and n != '-' and (n in names or not a.names) and rows.get(n, {'verdict': 'gone' if not a.names else 'same'})['verdict'] not in GOOD]
    for title, some in (('RED, not same and not near', [r for r in table if r['case'] != '-' and r['verdict'] not in GOOD]), ('LOST against the older tables', lost)):
        print(f'{title}: {len(some)}')
        for r in some:
            print('  ', r['case'], r['address'], r['title'][:70], '|', r['verdict'], '|', (r['largest_difference'] or r['note'])[:160])
    sys.exit(1 if lost or any(v not in GOOD for v in count) else 0)


if __name__ == '__main__':
    main()
