#!/usr/bin/env python3
"""FPUMEAS.TXT をいくつか並べる。使い方: fpumeas.py [--all] 名前=ファイル 名前=ファイル ...

時間は表にする (右の列は、はじめのファイルを 1 とした比)。値は、違う行の数と、違う行を出す (--all がなければ
項目ごとに 12 行まで)。"""
import re
import sys

args = [a for a in sys.argv[1:] if a != '--all']
limit = 10**9 if '--all' in sys.argv else 12
names, files = [], []
for a in args:
    n, f = a.split('=', 1)
    names.append(n)
    sec, cur = {}, 'header'
    for line in open(f, encoding='latin-1').read().replace('\r', '').split('\n'):
        m = re.match(r'\[(.*?)\]', line)
        if m:
            cur = m[1]
        elif line:
            sec.setdefault(cur, []).append(line)
    files.append(sec)
for n, s in zip(names, files):
    print(f'{n}:')
    print(''.join(f'  {line}\n' for line in s['header']), end='')
order = []
for s in files:
    order += [k for k in s if k not in order and k != 'header']
for k in order:
    if k.startswith(('TIME', 'FLOAT', 'END')):
        pat = r'(.{30})\s*([\d.]+) ns' if k.startswith('TIME') else r'(\w+)\s+([\d.]+)  '
        rows = {}
        for i, s in enumerate(files):
            for line in s.get(k, []):
                m = re.match(pat, line)
                if m:
                    rows.setdefault(m[1].strip(), {})[i] = float(m[2])
        if not rows:
            continue
        print(f"\n{k} ({'ns' if k.startswith('TIME') else '1/100 s'})")
        print(f"{'':28}" + ''.join(f'{n:>12}' for n in names) + ''.join(f"{n + '/' + names[0]:>16}" for n in names[1:]))
        for r, v in rows.items():
            print(f'{r:28}' + ''.join(f'{v[i]:12.1f}' if i in v else f"{'-':>12}" for i in range(len(files))) +
                  ''.join(f'{v[i] / v[0]:16.2f}' if i in v and v.get(0) else f"{'-':>16}" for i in range(1, len(files))))
        continue
    lines = [s.get(k, []) for s in files]
    count = max(map(len, lines))
    diff = [j for j in range(count) if len({x[j] if j < len(x) else None for x in lines}) > 1]
    print(f'\n{k}: {len(diff)} of {count} lines differ')
    for j in diff[:limit]:
        for n, x in zip(names, lines):
            print(f"  {n:8} {x[j] if j < len(x) else '-'}")
    if len(diff) > limit:
        print(f'  ... {len(diff) - limit} more (--all)')
