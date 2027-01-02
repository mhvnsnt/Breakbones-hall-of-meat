#!/usr/bin/env python3
"""Summarize a SKATEIT_PROFILE file: per thread, then top functions.
usage: profile_report.py <profile> <skateit exe> <functions.json> [tail_fraction]"""
import sys, subprocess, bisect, json, collections
prof, exe, fj = sys.argv[1:4]
frac = float(sys.argv[4]) if len(sys.argv) > 4 else 1.0
lines = open(prof).read().split('\n')
hdr = lines[0].split(); base = int(hdr[1], 16); main_tid = int(hdr[3])
maps = []
import os
mapfiles = [prof + '.maps'] + ([prof + '.maps0'] if os.path.exists(prof + '.maps0') else [])
for l in (x for f in mapfiles for x in open(f)):
    p = l.rstrip('\n').split(None, 5)
    a, b = (int(x, 16) for x in p[0].split('-'))
    maps.append((a, b, p[5] if len(p) > 5 else '[anon]'))
syms = []
for l in subprocess.run(['nm', '-C', '--defined-only', exe], capture_output=True, text=True).stdout.splitlines():
    p = l.split(' ', 2)
    if len(p) == 3 and p[1] in 'tTwW': syms.append((int(p[0], 16), p[2]))
syms.sort(); addrs = [a for a, _ in syms]
names = {f['addr']: f.get('name') for f in json.load(open(fj))['functions']}
samples = [l.split() for l in lines[1:] if l]
samples = samples[int(len(samples) * (1 - frac)):]
def where(a):
    for lo, hi, n in maps:
        if lo <= a < hi:
            if n.endswith('/' + exe.split('/')[-1]):
                o = a - base
                i = bisect.bisect_right(addrs, o) - 1
                s = syms[i][1] if i >= 0 else '?'
                if s.startswith('sub_'):
                    s = 'guest ' + (names.get(int(s[4:12], 16)) or s)[:90]
                return s
            return n.split('/')[-1]
    return '?'
by_tid = collections.Counter(int(x[0]) for x in samples)
n = len(samples)
print('samples', n)
for t, k in by_tid.most_common(6): print('  tid %d%s %.1f%%' % (t, ' (main)' if t == main_tid else '', k * 100 / n))
c = collections.Counter(); m = 0
gt = collections.Counter(x[2] for x in samples if int(x[0]) == main_tid and len(x) > 2)
print('main thread by guest thread:')
for t, k in gt.most_common(12): print('  %s %.1f%%' % (t, k * 100 / max(1, sum(gt.values()))))
want = int(sys.argv[5]) if len(sys.argv) > 5 else main_tid
if want == 0: want = by_tid.most_common(2)[1][0] if len(by_tid) > 1 else main_tid
print('thread', want)
for t, a, *_ in samples:
    if int(t) != want: continue
    c[where(int(a, 16))] += 1; m += 1
print('main thread top:')
for s, k in c.most_common(40): print('%5.1f%% %s' % (k * 100 / m, s[:120]))
g = sum(k for s, k in c.items() if s.startswith('guest'))
print('main: guest code %.1f%%' % (g * 100 / m))
