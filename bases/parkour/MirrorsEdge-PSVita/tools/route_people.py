"""Guards who should be in the picture and are not, from tables of ME_ROUTE_PEOPLE (tools/me_route_people.h).

A guard is lost when he is not hidden, the middle of his body is inside the picture, no wall stands before him, and he is not drawn. One line per run of ticks."""
import csv
import sys
from collections import defaultdict



def read(path):
    ticks = defaultdict(list)
    with open(path, encoding='utf-8') as table:
        for row in csv.DictReader(table, delimiter='\t'):
            row = {k: v if k == 'person' else float(v) for k, v in row.items()}
            ticks[int(row['frame'])].append(row)
    return ticks


def in_view(row):
    return bool(not row['hidden'] and row['view'] == 2 and row['clear'])


def lost(ticks):
    """[(first tick, last tick, ticks lost, person, without a row, nearest distance, alive)]"""
    runs, last = [], {}
    for frame in sorted(ticks):
        for row in ticks[frame]:
            if not in_view(row) or row['drawn']:
                continue
            name = row['person']
            if name in last and frame - last[name][1] <= 5:
                run = last[name]
            else:
                run = last[name] = [frame, frame, 0, name, 0, row['distance'], row['health'] > 0]
                runs.append(run)
            run[1] = frame
            run[2] += 1
            run[4] += row['row'] < 0
            run[5] = min(run[5], row['distance'])
    return runs


def main():
    bad = 0
    for path in sys.argv[1:]:
        ticks = read(path)
        shown = [sum(not r['hidden'] for r in rows) for rows in ticks.values()]
        seen = [sum(map(in_view, rows)) for rows in ticks.values()]
        near = [sum(not r['hidden'] and r['view'] > 0 for r in rows) for rows in ticks.values()]
        print(f'{path}: {len(ticks)} ticks with guards, at most {max(map(len, ticks.values()))} of them, '
              f'{max(shown)} not hidden, {max(near)} touching the picture, {max(seen)} in view')
        for first, end, count, name, rowless, distance, alive in lost(ticks):
            bad += count
            print(f'  lost: ticks {first} to {end}, {count} of them, {name}, {rowless} without a row, '
                  f'from {distance:.0f} units, {"alive" if alive else "dead"}')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
