#!/usr/bin/env python3
# 設定メニュー (src/platform/menu_paint.h) の、縁のなめらかな英数字とアイコンの輪郭 (src/platform/menu_outline.h) を作る。
# 字は M PLUS 1p Medium (SIL OFL 1.1。external/mplus1p/README.md) から、アイコンは下の線と円から。どちらも折れ線にし、
# 塗るのは src/platform/menu_glyphs.h (起動したあとに、使う大きさで 1 回だけ)。
#   使い方: python3 tools/gen_menu_outline.py MPLUS1p-Medium.ttf > src/platform/menu_outline.h   (fontTools が要る)
import math
import re
import sys

from fontTools.pens.recordingPen import DecomposingRecordingPen
from fontTools.ttLib import TTFont

# ---- 字 ----
font = TTFont(sys.argv[1])
cmap, gs, hmtx = font.getBestCmap(), font.getGlyphSet(), font['hmtx']
CODES = list(range(0x20, 0x7f)) + [0x2026, 0x25cb, 0xd7]  # …、○、×


def flatten(cp):
    pen = DecomposingRecordingPen(gs)
    gs[cmap[cp]].draw(pen)
    contours, cur = [], []
    for op, a in pen.value:
        if op == 'moveTo':
            cur = [a[0]]
        elif op == 'lineTo':
            cur.append(a[0])
        elif op == 'qCurveTo':
            pts = list(a)
            if pts[-1] is None:  # 曲線の上の点がない輪郭: 最後と最初の制御点の真ん中から始める
                pts.pop()
                pts.append(((pts[-1][0] + pts[0][0]) / 2, (pts[-1][1] + pts[0][1]) / 2))
                cur = [pts[-1]]
            p0 = cur[-1]
            for i in range(len(pts) - 1):
                c = pts[i]
                e = pts[i + 1] if i == len(pts) - 2 else ((c[0] + pts[i + 1][0]) / 2, (c[1] + pts[i + 1][1]) / 2)
                dd = math.hypot(p0[0] - 2 * c[0] + e[0], p0[1] - 2 * c[1] + e[1])
                n = max(1, math.ceil(math.sqrt(dd / 4 / 2.5)))  # 折れ線とのずれを 1000 分の 2.5 までに
                for k in range(1, n + 1):
                    t = k / n
                    cur.append(tuple((1 - t) ** 2 * p0[j] + 2 * t * (1 - t) * c[j] + t * t * e[j] for j in (0, 1)))
                p0 = e
        elif op in ('closePath', 'endPath'):
            contours.append(cur)
        else:
            raise SystemExit(op)
    return contours


# ---- アイコン (一辺を 1 とする) ----
PI = math.pi
T = .088  # 線の太さ


def ring(cx, cy, r, a0=0.0, a1=2 * PI, rev=False):
    n = max(2, math.ceil((a1 - a0) / (2 * math.acos(1 - min(.5, .003 / r)))))
    p = [(cx + r * math.cos(a0 + (a1 - a0) * i / n), cy + r * math.sin(a0 + (a1 - a0) * i / n)) for i in range(n + 1)]
    return p[::-1] if rev else p


def rr(x, y, w, h, r, rev=False):
    r = max(0.0, min(r, w / 2, h / 2))
    if r < .004:
        p = [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]
    else:
        p = []
        for cx, cy, a in ((x + w - r, y + r, -PI / 2), (x + w - r, y + h - r, 0), (x + r, y + h - r, PI / 2), (x + r, y + r, PI)):
            p += ring(cx, cy, r, a, a + PI / 2)
    return p[::-1] if rev else p


class Icon:
    def __init__(self):
        self.shapes = []  # 形ごとの輪郭 (重なったところは、濃いほうを採る)

    def F(self, x, y, w, h, r, k=1):  # 枠
        t = T * k
        self.shapes.append([rr(x, y, w, h, r), rr(x + t, y + t, w - 2 * t, h - 2 * t, r - t, True)])

    def B(self, x, y, w, h, r=0):  # 塗った矩形
        self.shapes.append([rr(x, y, w, h, r)])

    def O(self, x, y, r):  # 円
        self.shapes.append([ring(x, y, r)[:-1]])

    def A(self, x, y, r, a0, a1, k=1):  # 弧
        t = T * k / 2
        if a1 - a0 > 6.28:
            self.shapes.append([ring(x, y, r + t)[:-1], ring(x, y, r - t, rev=True)[:-1]])
        else:
            self.shapes.append([ring(x, y, r + t, a0, a1) + ring(x, y, r - t, a0, a1, True)])

    def L(self, x0, y0, x1, y1, k=1):  # 両端の丸い線
        a, t = math.atan2(y1 - y0, x1 - x0), T * k / 2
        self.shapes.append([ring(x1, y1, t, a - PI / 2, a + PI / 2) + ring(x0, y0, t, a + PI / 2, a + PI * 3 / 2)])

    def T(self, *p):  # 三角
        self.shapes.append([[p[0:2], p[2:4], p[4:6]]])

    def D(self, rows, u):  # マス目の絵 (# を塗る。u はマスの一辺)。真ん中に置き、つながったマスは 1 つの輪郭にする (継ぎ目を薄くしない)
        on = {(x, y) for y, r in enumerate(rows) for x, c in enumerate(r) if c == '#'}
        x0, y0 = .5 - len(rows[0]) * u / 2, .5 - len(rows) * u / 2
        edge = {}  # 塗ったマスを右に見て回る辺
        for x, y in sorted(on):
            for out, a, b in (((x, y - 1), (x, y), (x + 1, y)), ((x + 1, y), (x + 1, y), (x + 1, y + 1)),
                              ((x, y + 1), (x + 1, y + 1), (x, y + 1)), ((x - 1, y), (x, y + 1), (x, y))):
                if out not in on:
                    edge.setdefault(a, []).append(b)
        contours = []
        while edge:
            at = first = min(edge)
            pts = []
            while True:
                to = edge[at].pop(0)
                if not edge[at]:
                    del edge[at]
                if len(pts) < 2 or (pts[-1][0] - pts[-2][0]) * (to[1] - at[1]) != (pts[-1][1] - pts[-2][1]) * (to[0] - at[0]):
                    pts.append(to)
                else:
                    pts[-1] = to
                at = to
                if at == first:
                    break
            contours.append([(x0 + x * u, y0 + y * u) for x, y in pts])
        self.shapes.append(contours)


def icons():
    def icon(name):
        c = Icon()
        table.append((name, c))
        return c.F, c.B, c.O, c.A, c.L, c.T
    table = []
    F, B, O, A, L, _ = icon('FLOPPY'); F(.14, .12, .72, .76, .06); B(.32, .12, .36, .22, .02); F(.28, .52, .44, .36, .03, .8)
    F, B, O, A, L, _ = icon('DISC'); A(.5, .5, .37, 0, 6.3); A(.5, .5, .11, 0, 6.3, .9); A(.5, .5, .24, PI, PI * 1.5, .8)
    F, B, O, A, L, _ = icon('DRIVE'); F(.1, .28, .8, .44, .08); O(.75, .5, .05); L(.22, .5, .5, .5)
    F, B, O, A, L, _ = icon('CPU'); F(.26, .26, .48, .48, .05)
    for i in range(3):
        u = .36 + i * .14
        L(u, .1, u, .22, .8); L(u, .78, u, .9, .8); L(.1, u, .22, u, .8); L(.78, u, .9, u, .8)
    F, B, O, A, L, _ = icon('CLOCK'); A(.5, .5, .36, 0, 6.3); L(.5, .5, .5, .27); L(.5, .5, .66, .6)
    F, B, O, A, L, _ = icon('MEMORY'); F(.08, .3, .84, .34, .04)
    for i in range(3): B(.2 + i * .22, .38, .14, .18)
    for i in range(5): L(.18 + i * .16, .68, .18 + i * .16, .78, .7)
    F, B, O, A, L, _ = icon('SPEED'); A(.5, .62, .36, PI, 2 * PI); L(.5, .62, .7, .38); O(.5, .62, .06)
    F, B, O, A, L, _ = icon('JOYSTICK'); F(.14, .66, .72, .2, .06); L(.5, .66, .5, .36, 1.2); O(.5, .28, .13); O(.74, .58, .05)
    F, B, O, A, L, _ = icon('BOARD'); F(.1, .2, .8, .6, .05); B(.22, .34, .24, .2); B(.56, .34, .2, .12)
    for i in range(4): L(.24 + i * .14, .8, .24 + i * .14, .9, .7)
    F, B, O, A, L, _ = icon('MONITOR'); F(.1, .16, .8, .54, .06); L(.5, .7, .5, .82); L(.32, .84, .68, .84)
    F, B, O, A, L, _ = icon('MIXER')
    for i, k in enumerate((.36, .62, .46)):
        u = .26 + i * .24
        L(u, .14, u, .86, .8); B(u - .08, k - .05, .16, .1, .03)
    F, B, O, A, L, _ = icon('SLOT'); F(.24, .12, .52, .76, .05); L(.36, .36, .64, .36); L(.36, .52, .64, .52)
    for name, tip, wing in (('SAVE', .66, .46), ('LOAD', .12, .3)):
        F, B, O, A, L, _ = icon(name)
        L(.14, .62, .14, .84); L(.14, .84, .86, .84); L(.86, .62, .86, .84); L(.5, .14, .5, .62)
        L(.5, tip, .32, wing); L(.5, tip, .68, wing)
    F, B, O, A, L, Tr = icon('RESET'); A(.5, .52, .32, -.5, 4.4); Tr(.58, .08, .82, .26, .56, .36)
    F, B, O, A, L, _ = icon('CHECK'); A(.5, .5, .38, 0, 6.3); L(.32, .52, .45, .65, 1.1); L(.45, .65, .7, .38, 1.1)
    F, B, O, A, L, _ = icon('POWER'); A(.5, .54, .32, -.87, 4.01); L(.5, .12, .5, .5)
    F, B, O, A, L, _ = icon('CLOSE'); L(.24, .24, .76, .76, 1.1); L(.76, .24, .24, .76, 1.1)
    F, B, O, A, L, _ = icon('BACK'); L(.6, .2, .3, .5, 1.1); L(.3, .5, .6, .8, 1.1)
    F, B, O, A, L, _ = icon('CHEVRON'); L(.4, .24, .66, .5); L(.66, .5, .4, .76)
    F, B, O, A, L, _ = icon('SCANLINE'); F(.1, .16, .8, .68, .06)
    for i in range(4): L(.22, .3 + i * .13, .78, .3 + i * .13, .6)
    F, B, O, A, L, _ = icon('CURVE'); A(.5, 1.1, .8, PI + .75, 2 * PI - .75); A(.5, 1.5, .8, PI + .75, 2 * PI - .75)
    F, B, O, A, L, _ = icon('MASK')
    for i in range(9): O(.24 + i % 3 * .26, .24 + i // 3 * .26, .07)
    # ARCADE: 昔の固定画面シューティング風の、ドット絵の宇宙人 (形は pix68k で考えたもの)
    F, B, O, A, L, _ = icon('ARCADE')
    table[-1][1].D(('#.........#',
                    '.#..###..#.',
                    '..#######..',
                    '.##..#..##.',
                    '.##..#..##.',
                    '###########',
                    '..#######..',
                    '.##..#..##.'), .08)
    F, B, O, A, L, _ = icon('FRAME'); F(.06, .12, .88, .76, .1); F(.2, .24, .6, .46, .04, .8)
    F, B, O, A, L, _ = icon('OSD'); F(.1, .16, .8, .68, .06); L(.54, .32, .76, .32, .8); L(.54, .46, .76, .46, .8)
    F, B, O, A, L, _ = icon('SWAP'); L(.16, .34, .8, .34); L(.8, .34, .64, .2); L(.84, .66, .2, .66); L(.2, .66, .36, .8)
    F, B, O, A, L, _ = icon('FOLDER'); F(.08, .28, .84, .56, .06); L(.1, .3, .12, .18); L(.12, .18, .38, .18); L(.38, .18, .46, .28)
    F, B, O, A, L, _ = icon('FILE'); F(.2, .1, .6, .8, .06); L(.32, .4, .68, .4, .8); L(.32, .56, .68, .56, .8); L(.32, .72, .56, .72, .8)
    F, B, O, A, L, _ = icon('UP'); L(.2, .62, .5, .32, 1.1); L(.5, .32, .8, .62, 1.1)
    F, B, O, A, L, Tr = icon('EJECT'); Tr(.5, .18, .84, .56, .16, .56); B(.16, .68, .68, .12, .03)
    F, B, O, A, L, Tr = icon('SOUND'); Tr(.12, .5, .46, .16, .46, .84); B(.12, .36, .16, .28); A(.46, .5, .18, -.9, .9, .9); A(.46, .5, .34, -.9, .9, .9)
    F, B, O, A, L, _ = icon('WIFI'); A(.5, .8, .58, PI * 1.25, PI * 1.75); A(.5, .8, .36, PI * 1.25, PI * 1.75); O(.5, .76, .08)
    F, B, O, A, L, _ = icon('BLUETOOTH'); L(.5, .1, .5, .9); L(.5, .1, .74, .3); L(.74, .3, .28, .7); L(.5, .9, .74, .7); L(.74, .7, .28, .3)
    return table


# ---- 出す ----
END, SHAPE = 32767, 32766  # x がこれなら、輪郭の終わり / 形の終わり
data = []


def emit(contours):
    for c in contours:
        q = []
        for x, y in c:
            p = (round(x), round(y))
            if not q or q[-1] != p:
                q.append(p)
        if len(q) > 1 and q[0] == q[-1]:
            q.pop()
        if len(q) < 3:
            continue
        for p in q:
            data.extend(p)
        data.append(END)


glyphs = []
for cp in CODES:
    at = len(data)
    emit([[(x, -y) for x, y in c] for c in flatten(cp)])
    data.append(SHAPE)
    glyphs.append((cp, hmtx[cmap[cp]][0], at))
split = len(data)
names = []
order = re.findall(r'\b([A-Z]+)\b', re.search(r'enum class MenuIcon[^{]*\{([^}]*)\}', open(__file__.replace('tools/gen_menu_outline.py', 'src/platform/menu_icons.h')).read()).group(1))
drawn = dict(icons())
for name in order:
    if name == 'COUNT':
        break
    at = len(data)
    for shape in (drawn[name].shapes if name in drawn else []):  # NONE と、三角で描く UPDOWN / LEFTRIGHT は空
        emit([[(x * 1000, y * 1000) for x, y in c] for c in shape])
        data.append(SHAPE)
    data.append(SHAPE)
    names.append((name, at))
hhea = font['hhea']
w = sys.stdout.write


def table(name, d):
    w('static const int16_t %s[] = {\n' % name)
    line = '   '
    for v in d:
        s = ' %d,' % v
        if len(line) + len(s) > 118:
            w(line + '\n')
            line = '   '
        line += s
    w(line + '\n};\n')


w('''// 設定メニュー (menu_paint.h) の、縁のなめらかな英数字とアイコンの輪郭。
// tools/gen_menu_outline.py が作った (手で直さない)。塗るのは menu_glyphs.h。
//
// kMenuGlyphPoints と kMenuGlyphs (字の部分) は、M PLUS 1p Medium から ASCII と「…」「○」「×」を抜き出し、折れ線にしたもの:
//   Copyright 2016 The M+ Project Authors.
//   SPDX-License-Identifier: OFL-1.1 (全文は external/mplus1p/OFL.txt と NOTICE)
// アイコンの部分は pix68k で描いたもの。
//
// 点は x, y の順 (下が正。字は 1/%d em、アイコンは一辺の 1/1000)。32767 は輪郭の終わり、32766 は形の終わり。
#pragma once

#include <stdint.h>

namespace platform {

static constexpr int MENU_OUTLINE_END = 32767, MENU_OUTLINE_SHAPE = 32766;
static constexpr int MENU_GLYPH_HEIGHT = %d; // 字の高さ (ascent + descent)。これを px 画素にする
struct MenuOutlineGlyph {
    uint16_t cp, adv, at; // at は kMenuGlyphPoints の添字
};
''' % (font['head'].unitsPerEm, hhea.ascent - hhea.descent))
table('kMenuGlyphPoints', data[:split])
w('static const MenuOutlineGlyph kMenuGlyphs[] = {\n')
for cp, adv, at in sorted(glyphs):
    w('    {0x%04x, %d, %d},\n' % (cp, adv, at))
w('};\n')
table('kMenuIconPoints', data[split:])
w('// MenuIcon の順\nstatic const uint16_t kMenuIconAt[] = {\n')
for n, at in names:
    w('    %d, // %s\n' % (at - split, n))
w('};\n\n} // namespace platform\n')
sys.stderr.write('glyph points %d bytes, icon points %d bytes\n' % (split * 2, (len(data) - split) * 2))
