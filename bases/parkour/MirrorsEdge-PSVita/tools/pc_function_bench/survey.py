"""How hard is each function of a list to run alone? Reads the code only, runs nothing.

    python survey.py LIST.tsv OUT.tsv      (LIST: td-native-198.tsv)
"""
import csv, sys
from pcfn import BenchFailure, Code, Image, Layout

layout, image, out = Layout(), Image(), []
for row in csv.DictReader(open(sys.argv[1], encoding='utf-8'), delimiter='\t'):
    at = int(row['address'], 16)
    try:
        c = Code(image, at, at + int(row['bytes']))
        direct = {t for _, t in c.calls if isinstance(t, int)}
        through = [t for _, t in c.calls if not isinstance(t, int)]
        kind = 'alone' if not c.calls else 'few calls' if len(c.calls) <= 3 else 'many calls'
        out.append([row['kind'], row['per_second'], row['address'], row['register_name'], kind, len(c.instructions), len(c.edges),
                    len(direct), len(through), len(c.estimates), ' '.join(sorted({n for _, n in c.library}))])
    except BenchFailure as e:
        out.append([row['kind'], row['per_second'], row['address'], row['register_name'], f'unread: {e}'] + [''] * 6)
with open(sys.argv[2], 'w', encoding='utf-8', newline='') as f:
    w = csv.writer(f, delimiter='\t', lineterminator='\n')
    w.writerow('list per_second address name class instructions branches direct_calls indirect_calls estimates x87_library'.split())
    w.writerows(out)
for kind in ('called-not-compared', 'called-and-lacking'):
    rows = [r for r in out if r[0] == kind]
    print(kind, len(rows), {k: sum(r[4].split(':')[0] == k for r in rows) for k in ('alone', 'few calls', 'many calls', 'unread')})
