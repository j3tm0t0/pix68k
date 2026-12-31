"""Pi 4 / 5 (V3D 4.2 / 7.1) 用の Arcade CRT の命令列。crt_qpu.py の shade() と同じ値を、少ない命令で計算する。

R と B は 0xff00ff でまとめて混ぜ、加算側と乗算側の ALU を同時に使う。命令の順番とレジスタは schedule() が
決める (乱数の種は固定)。出力の前に simulate() で、並べ終わった命令を 1 つずつ実行し、reference() と比べる。
"""
import random

M32 = 0xffffffff
ADD, MUL = 'add', 'mul'
EITHER = {'add', 'sub'}
ONLY_ADD = {'shl', 'shr', 'band', 'bor', 'imin', 'eidx', 'tmuwt'}
SMALL = set(range(-16, 16))
PAYLOAD = {6: 0, 7: 3}  # 組の番号が入ってくるレジスタ
SPECIAL = {'tmua', 'tmuau', 'tmud', 'unifa'}


class Op:
    def __init__(self, kind, dst=None, a=None, b=None, **k):
        self.kind, self.dst, self.a, self.b = kind, dst, a, b
        self.deps = []        # (op, その op から何命令あとに置けるか)
        self.__dict__.update(k)

    def __repr__(self):
        return f'{self.kind} {self.dst} {self.a} {self.b}'


def program():
    ops, by = [], {}

    def op(kind, dst=None, a=None, b=None, **k):
        o = Op(kind, dst, a, b, **k)
        for s in (a, b):
            if isinstance(s, str) and s != 'payload':
                o.deps.append((by[s], 1))
        ops.append(o)
        if dst and dst not in SPECIAL:
            by[dst] = o
        return o

    def after(o, *pairs):
        o.deps += pairs
        return o

    last = [None]

    def uniform(o, value):
        o.uniform = value
        if last[0]:
            after(o, (last[0], 1))
        last[0] = o
        return o

    def load(name, value):
        return uniform(op('ldunif', name), value)

    load('ys', 'ys')
    load('step', 'step')
    load('xs', 'xs')
    # 組の番号 (x は下位、y は上位 16 bit) と、レーンごとの位置
    op('shr', 'gy', 'payload', 16)
    op('shl', 'gx0', 'payload', 16)
    op('shr', 'gx64', 'gx0', 10)
    op('eidx', 'lane')
    op('shl', 'lane4', 'lane', 2)
    op('add', 'x4', 'gx64', 'lane4')
    op('shl', 'x16', 'x4', 2)
    askx = uniform(op('add', 'tmuau', 'xs', 'x16'), 0xfffffffc)  # 1 レーンに 4 語
    op('shl', 'gy16', 'gy', 4)
    asky = op('add', 'unifa', 'ys', 'gy16')
    t1 = after(op('thrsw'), (askx, 0), (asky, 1))
    load('dst', 'dst')
    op('mul', 'line', 'step', 'gy')
    op('add', 'out0', 'dst', 'line')
    op('add', 'out', 'out0', 'x4')
    for name, value in (('K', 0xff00ff), ('G', 0xff00), ('c256', 256), ('c255', 255), ('low', 0xffff), ('alpha', 0xff000000)):
        load(name, value)

    def fifo(names, thr, prev=None):
        out = []
        for n in names:
            o = op('ldtmu', n)
            after(o, (thr, 3))
            if prev:
                after(o, (prev, 1))
            out.append(o)
            prev = o
        return out

    x = fifo(['offset', 'right', 'ap', 'xglow'], t1)
    prev = None
    for n in ('top', 'bottom', 'beam', 'yglow'):
        o = after(op('ldunifa', n), (asky, 4), (t1, 3))  # Y の表は 16 レーンで共通
        if prev:
            after(o, (prev, 1))
        prev = o
    asks = []
    for row in ('top', 'bottom'):
        for right in range(2):
            if not right:
                op('add', row + 'p', row, 'offset')
                o = op('add', 'tmua' if asks else 'tmuau', row, 'offset')
            else:
                o = op('add', 'tmua', row + 'p', 4)
            if not asks:
                pixel = uniform(o, M32)  # ここから 1 レーンに 1 語
            else:
                after(o, (asks[-1], 1))
            after(o, (x[len(asks)], 1))  # 読み出しの待ち行列は 4 語まで
            asks.append(o)
    after(asks[0], (x[0], 1))
    t2 = after(op('thrsw'), (asks[-1], 0), (x[-1], 1))
    px = fifo(['a', 'b', 'c', 'd'], t2)
    askh = after(op('add', 'tmua', 'yglow', 'xglow'), (px[0], 1), (t2, 3))
    t3 = after(op('thrsw', last=True), (askh, 0), (px[-1], 1))
    fifo(['halo'], t3, px[-1])

    # 横に混ぜる
    op('sub', 'left', 'c256', 'right')
    for n, (l, r) in enumerate((('a', 'b'), ('c', 'd'))):
        for tag, mask in (('rb', 'K'), ('g', 'G')):
            op('band', f'{tag}l{n}', l, mask)
            op('band', f'{tag}r{n}', r, mask)
            op('mul', f'{tag}lw{n}', f'{tag}l{n}', 'left')
            op('mul', f'{tag}rw{n}', f'{tag}r{n}', 'right')
            op('add', f'{tag}s{n}', f'{tag}lw{n}', f'{tag}rw{n}')
        op('shr', f'rbh{n}', f'rbs{n}', 8)
        op('band', f'rbm{n}', f'rbh{n}', 'K')
        op('shr', f'gm{n}', f'gs{n}', 16)
    # 縦の光の強さを掛けて足す (1 色 16 bit に収まる)
    op('band', 'w0', 'beam', 'c255')
    op('shr', 'w1', 'beam', 8)
    for tag in ('rb', 'g'):
        for n in range(2):
            op('mul', f'{tag}v{n}', f'{tag}m{n}', f'w{n}')
        op('add', f'{tag}v', f'{tag}v0', f'{tag}v1')
    op('shr', 'rv', 'rbv', 16)
    op('band', 'bv', 'rbv', 'low')
    # 開口とにじみ。G は 8 bit 上に置いたまま掛け、その分だけ多く右にずらす
    op('shr', 'apr', 'ap', 16)
    op('band', 'apg', 'ap', 'G')
    op('band', 'apb', 'ap', 'c255')
    op('shr', 'hr', 'halo', 16)
    op('band', 'hg', 'halo', 'G')
    op('band', 'hb', 'halo', 'c255')
    for c in 'rgb':
        op('mul', c + '1', c + 'v', 'ap' + c)
        op('shr', c + '2', c + '1', 22 if c == 'g' else 14)
        op('imin', c + '3', c + '2', 'c255')
        op('sub', c + '4', 'c255', c + '3')
        op('mul', c + '5', c + '4', 'h' + c)
        op('shr', c + '6', c + '5', 16 if c == 'g' else 8)
        op('add', c + '7', c + '3', c + '6')
    op('shl', 'p0', 'r7', 8)
    op('add', 'p1', 'p0', 'g7')
    op('shl', 'p2', 'p1', 8)
    op('add', 'p3', 'b7', 'alpha')
    data = after(op('add', 'tmud', 'p2', 'p3'), (t3, 3))
    store = after(op('add', 'tmua', 'out', 0), (data, 1))
    done = after(op('tmuwt'), (store, 1))
    after(op('thrend'), (done, 0))
    return ops


def heights(ops):
    out, h = {o: [] for o in ops}, {}
    for o in ops:
        for d, lat in o.deps:
            out[d].append((o, lat))
    for o in reversed(ops):
        h[o] = max((h[u] + max(lat, 1) for u, lat in out[o]), default=0)
    return h


def schedule(ops, score, local, limit, vc):
    """score の大きい命令から順に、空いている ALU に置く。local は r0〜r4 に置いてよい値。"""
    readers = {}
    for o in ops:
        for s in dict.fromkeys((o.a, o.b)):
            if isinstance(s, str):
                readers.setdefault(s, []).append(o)
    left = {v: len(r) for v, r in readers.items()}
    # その値を読む命令が、何回目の切り替えのあとにしか置けないか
    stage = {}
    for o in ops:
        stage[o] = max((stage[d] + (d.kind == 'thrsw') for d, _ in o.deps), default=0)
    need = {v: max(stage[o] for o in r) for v, r in readers.items()}
    left['c256'], need['c256'] = 1000, 1000  # 掛け算で 8 bit ずらすときにも使う
    switched = 0
    # 7.1 には r0〜r4 がない。rf0 は合図が書くことがあるので使わない
    where = {'payload': ('rf', PAYLOAD[vc])}
    free_acc = [0, 1, 2, 3, 4] if vc == 6 else []
    free_rf = [i for i in range(31, 0, -1) if i != PAYLOAD[vc]]
    at, todo, rows, last_thr = {}, list(ops), [], -9
    pending_last = False
    while todo:
        t = len(rows)
        if t >= limit:
            return None
        row = dict(add=None, mul=None, sig=None, thrsw=False, small=None, raddr=set(), periph=0)
        slot = t - last_thr
        if pending_last:
            row['thrsw'], pending_last = True, False
        ready = [o for o in todo if all(d in at and at[d] + lat <= t for d, lat in o.deps)]
        ready.sort(key=lambda o: -score[o])
        released, issued = [], set()

        def reg(v):
            return where[v]

        def place(o, side, a, b, kind):
            nonlocal released
            small, raddr = row['small'], set(row['raddr'])
            if vc == 7 and small is not None and (isinstance(a, int) or isinstance(b, int)):
                return False  # 即値は 1 命令に 1 つ
            for s in (a, b):
                if s is None:
                    continue
                if isinstance(s, int):
                    s = s - 32 if s > 15 else s
                    assert s in SMALL
                    if small is not None and small != s:
                        return False
                    small = s
                elif reg(s)[0] == 'rf':
                    raddr.add(reg(s)[1])
            if vc == 6 and len(raddr) + (small is not None) > 2:
                return False
            if small is not None and (row['thrsw'] or row['sig'] and (vc == 7 or row['sig'][0] != 'ldtmu')):
                return False
            tmu = o.dst in ('tmua', 'tmuau', 'tmud')
            if tmu and row['periph']:
                return False
            if o.dst == 'unifa' and 0 <= slot <= 2:
                return False
            if hasattr(o, 'uniform') and row['sig'] and row['sig'][0] != 'ldtmu':
                return False
            dst = destination(o)
            if dst is False:
                return False
            row['small'], row['raddr'] = small, raddr
            row['periph'] += tmu
            row[side] = (kind, dst, None if a is None else a if isinstance(a, int) else reg(a),
                         None if b is None else b if isinstance(b, int) else reg(b))
            if hasattr(o, 'uniform'):
                row['uniform'] = o.uniform
            commit(o)
            return True

        def destination(o):
            if o.dst is None or o.dst in SPECIAL:
                return ('magic', o.dst)
            # スレッドの切り替えで r0〜r4 は消える
            if local[o.dst] and free_acc and need[o.dst] <= switched and slot > 2 and not row['thrsw']:
                where[o.dst] = ('acc', free_acc.pop())
            elif free_rf:
                where[o.dst] = ('rf', free_rf.pop())
            else:
                return False
            return where[o.dst]

        def commit(o):
            at[o] = t
            issued.add(o)
            for s in dict.fromkeys((o.a, o.b)):
                if isinstance(s, str):
                    left[s] -= 1
                    if not left[s]:
                        released.append(s)

        def live_acc():
            return any(w[0] == 'acc' and left.get(v, 0) for v, w in where.items())

        for o in ready:
            if o in issued:
                continue
            k = o.kind
            if k == 'thrsw':
                continue
            if k == 'thrend':
                continue
            if k in ('ldunif', 'ldunifa', 'ldtmu'):
                if row['sig'] or vc == 7 and row['small'] is not None or k != 'ldtmu' and (row['small'] is not None or 'uniform' in row or k == 'ldunifa' and row['thrsw']):
                    continue
                if k == 'ldtmu' and row['periph']:
                    continue
                dst = destination(o)
                if dst is False:
                    continue
                row['sig'] = (k, dst)
                if k == 'ldtmu':
                    row['periph'] += 1
                if k == 'ldunif':
                    row['uniform'] = o.uniform
                commit(o)
                continue
            if k == 'mul':
                if not row['mul']:
                    place(o, 'mul', o.a, o.b, 'mul')
            elif k in EITHER:
                sides = [s for s in ('mul', 'add') if not row[s]]
                if sides:
                    place(o, sides[0], o.a, o.b, k)
            elif k == 'shl' and not row['mul'] and (o.b <= 3 or o.b == 8 and 'c256' in where and by_time(at, ops, 'c256', t)):
                place(o, 'mul', o.a, 1 << o.b if o.b <= 3 else 'c256', 'mul') or not row['add'] and place(o, 'add', o.a, o.b, k)
            elif not row['add']:
                place(o, 'add', o.a, o.b, k)
        # スレッドの切り替えは、この命令に合図だけを足す
        for o in ops:
            if o.kind == 'thrsw' and o not in at and slot > 2 and all(d in at and at[d] + lat <= t for d, lat in o.deps):
                writes_acc = any(where.get(i.dst, ('',))[0] == 'acc' for i in issued)
                sig_ok = row['small'] is None and (not row['sig'] or row['sig'][0] != 'ldunifa') and not live_acc() and not writes_acc
                if sig_ok:
                    row['thrsw'], last_thr = True, t
                    switched += 1
                    at[o] = t
                    issued.add(o)
                    pending_last = getattr(o, 'last', False)
                break
        if len(todo) == 1 and todo[0].kind == 'thrend' or len(todo) - len(issued) == 1 and todo[-1].kind == 'thrend' and slot > 2:
            if row['add'] and row['add'][0] == 'tmuwt' and slot > 2 and row['small'] is None:
                end = todo[-1]
                row['thrsw'] = True
                at[end] = t
                issued.add(end)
        for v in released:
            if v != 'payload':  # 番号の小さいレジスタは、終わりの命令で読めないことがあるので使い回さない
                (free_acc if where[v][0] == 'acc' else free_rf).append(where[v][1])
        todo = [o for o in todo if o not in issued]
        rows.append(row)
    empty = dict(add=None, mul=None, sig=None, thrsw=False, small=None, raddr=set(), periph=0)
    return rows + [dict(empty), dict(empty)]


def by_time(at, ops, name, t):
    return any(o.dst == name and o in at and at[o] < t for o in ops)


def uniforms(rows):
    return [r['uniform'] for r in rows if 'uniform' in r]


def simulate(rows, payload, uniform, memory, vc):
    """並べた命令を 16 レーンで実行する。同じ命令の中の読み出しは、書き込みより前の値を見る。"""
    rf = {PAYLOAD[vc]: [payload] * 16}
    acc, fifo, stream, unifa, data, stores = {}, [], list(uniform), [None, -9], None, {}
    config, last_thr, thr = None, -9, []

    def get(s):
        if isinstance(s, int):
            return [s & M32] * 16
        return list((rf if s[0] == 'rf' else acc)[s[1]])

    for t, r in enumerate(rows):
        slot = t - last_thr
        if slot == 3:
            acc = {}
        writes = []
        uses = {s[1] for i in ('add', 'mul') if r[i] for s in r[i][2:] if isinstance(s, tuple) and s[0] == 'rf'}
        smalls = [s if s < 16 else s - 32 for i in ('add', 'mul') if r[i] for s in r[i][2:] if isinstance(s, int)]
        if vc == 6:
            smalls = list(set(smalls))
            assert len(uses) + len(smalls) <= 2, 'raddr'
        assert len(smalls) <= 1, 'small immediate'
        sig = r['sig'][0] if r['sig'] else None
        assert not (smalls and (r['thrsw'] or sig and (vc == 7 or sig != 'ldtmu'))), 'signal'
        periph = (sig == 'ldtmu') + sum(bool(r[i]) and r[i][1][1] in ('tmua', 'tmuau', 'tmud') for i in ('add', 'mul'))
        assert periph <= 1, 'peripheral'
        implicit = stream.pop(0) if 'uniform' in r else None
        if sig == 'ldtmu':
            assert slot > 2 and fifo and fifo[0][0] < last_thr + 3, 'ldtmu would stall'
            writes.append((r['sig'][1], fifo.pop(0)[1]))
        elif sig == 'ldunif':
            writes.append((r['sig'][1], [implicit] * 16))
        elif sig == 'ldunifa':
            assert t - unifa[1] > 3, 'unifa'
            writes.append((r['sig'][1], [memory(unifa[0])] * 16))
            unifa[0] += 4
        for i in ('add', 'mul'):
            if not r[i]:
                continue
            kind, dst, a, b = r[i]
            assert i == 'add' or kind in ('add', 'sub', 'mul')
            if kind == 'eidx':
                v = list(range(16))
            elif kind == 'tmuwt':
                assert data is None
                continue
            else:
                f = {'add': lambda p, q: p + q, 'sub': lambda p, q: p - q, 'mul': lambda p, q: (p & 0xffffff) * (q & 0xffffff),
                     'shl': lambda p, q: p << (q & 31), 'shr': lambda p, q: p >> (q & 31), 'band': lambda p, q: p & q,
                     'bor': lambda p, q: p | q, 'imin': lambda p, q: min(p, q)}[kind]
                if kind == 'imin':
                    assert max(get(a) + get(b)) < 1 << 31
                v = [f(p, q) & M32 for p, q in zip(get(a), get(b))]
            if dst[0] != 'magic':
                writes.append((dst, v))
            elif dst[1] == 'unifa':
                assert len(set(v)) == 1 and slot > 2
                unifa = [v[0], t]
            elif dst[1] == 'tmud':
                data = v
            else:
                if dst[1] == 'tmuau':
                    config = implicit
                assert slot > 2, 'TMU request in a delay slot'
                if data is not None:
                    assert config == M32
                    stores.update(zip(v, data))
                    data = None
                else:
                    for k in range({M32: 1, 0xfffffffc: 4}[config]):
                        fifo.append((t, [memory(p + 4 * k) for p in v]))
                    assert len(fifo) <= 4, 'TMU FIFO'
        assert len({w[0] for w in writes}) == len(writes)
        for (kind, n), v in writes:
            assert kind == 'rf' and n < 32 or vc == 6 and not (r['thrsw'] or slot <= 2), 'accumulator across a thread switch'
            (rf if kind == 'rf' else acc)[n] = v
        if r['thrsw']:
            thr.append(t)
            if slot != 1:
                assert slot > 2
                last_thr = t
    assert not fifo and not stream and data is None
    assert len(thr) == 5 and thr[3] == thr[2] + 1 and thr[4] == len(rows) - 3
    for r in rows[-3:]:
        assert not r['mul'] and not r['sig'] and (not r['add'] or r['add'][0] == 'tmuwt')
    assert not rows[-1]['add']
    return stores


def reference(col, row, memory):
    """crt_gpu_reference.h と同じ式 (1 画素)"""
    offset, right, aperture, glow = col
    top, bottom, beam, yglow = row
    halo = memory(yglow + glow)
    rgb = 0xff000000
    for c in (0, 8, 16):
        def mix(p):
            return ((memory(p + offset) >> c & 255) * (256 - right) + (memory(p + offset + 4) >> c & 255) * right) >> 8
        v = min(255, (mix(top) * (beam & 255) + mix(bottom) * (beam >> 8)) * (aperture >> c & 255) >> 14)
        v += (255 - v) * (halo >> c & 255) >> 8
        rgb |= v << c
    return rgb


def check(rows, times, vc, seed=1):
    rng = random.Random(seed)
    byte = lambda: rng.choice((0, 1, 127, 128, 254, 255, rng.randrange(256), rng.randrange(256)))
    word = lambda top: byte() << 16 | byte() << 8 | byte() | top << 24
    for _ in range(times):
        gx, gy = rng.choice((0, 1, rng.randrange(256))), rng.choice((0, 1, rng.randrange(4096)))
        xs, ys, dst, step = 0x10000000, 0x10100000, rng.choice((0x20000000, 0x3e000000)), rng.randrange(1, 4096) * 64
        cols = [(4 * rng.randrange(1024), rng.choice((0, 256, rng.randrange(257))), word(0), 4 * rng.randrange(400)) for _ in range(16)]
        row = (0x11000000 + 4 * rng.randrange(1 << 20), 0x11000000 + 4 * rng.randrange(1 << 20), rng.randrange(122) | rng.randrange(122) << 8,
               0x12000000 + 4 * rng.randrange(1 << 16))
        store = {}

        def memory(p):
            assert not p & 3
            if p not in store:
                store[p] = word(0) if 0x12000000 <= p < 0x13000000 else word(rng.randrange(256))
            return store[p]
        for i, c in enumerate(cols):
            for k in range(4):
                store[xs + (gx * 16 + i) * 16 + 4 * k] = c[k]
        for k in range(4):
            store[ys + gy * 16 + 4 * k] = row[k]
        values = [{'xs': xs, 'ys': ys, 'dst': dst, 'step': step}.get(u, u) for u in uniforms(rows)]
        got = simulate(rows, gx | gy << 16, values, memory, vc)
        want = {dst + step * gy + 4 * (gx * 16 + i): reference(c, row, memory) for i, c in enumerate(cols)}
        assert got == want


def best(vc, tries=24000, seed=20261231):
    """優先順位を少しずつ変えて、短くなるものを残す。"""
    ops, rng = program(), random.Random(seed)
    base, dsts, top = heights(ops), [o.dst for o in ops if o.dst], None
    for _ in range(6):
        score, local, rows = {o: base[o] + rng.random() * 3 for o in ops}, {d: rng.random() < .8 for d in dsts}, None
        for i in range(tries // 6):
            s, l = dict(score), dict(local)
            for _ in range(rng.choice((1, 2, 4, 8))):
                if rng.random() < .7:
                    s[rng.choice(ops)] += rng.gauss(0, 6)
                else:
                    d = rng.choice(dsts)
                    l[d] = not l[d]
            r = schedule(ops, s, l, len(rows) - 1 if rows else 120, vc)
            if r and (not rows or len(r) <= len(rows)):
                score, local, rows = s, l, r
        if rows and (not top or len(rows) < len(top)):
            top = rows
    check(top, 1000, vc)
    return top


def emit(rows, qpu, assemble):
    @qpu
    def body(asm):
        g = globals()  # 命令の名前は、呼ばれている間だけここに入る

        def r(s):
            if isinstance(s, int):
                return s if s < 16 else s - 32
            kind, n = s
            return g['null'] if n is None else g['rf'][n] if kind == 'rf' else g['r%d' % n] if kind == 'acc' else g[n]

        for row in rows:
            sig = []
            if row['sig']:
                sig.append(g[{'ldunif': 'ldunifrf', 'ldunifa': 'ldunifarf', 'ldtmu': 'ldtmu'}[row['sig'][0]]](r(row['sig'][1])))
            if row['thrsw']:
                sig.append(g['thrsw'])
            k = dict(sig=sig) if sig else {}
            kind, dst, x, y = row['add'] or ('nop', None, None, None)
            args = [] if kind == 'nop' else [r(dst)] if kind in ('eidx', 'tmuwt') else [r(dst), r(x), r(y)]
            i = g[kind](*args, **k)
            if row['mul']:
                kind, dst, x, y = row['mul']
                getattr(i, 'umul24' if kind == 'mul' else kind)(r(dst), r(x), r(y))
    return assemble(body)
