#!/usr/bin/env python3
# pix68k のロゴ (上から見た基板の絵と「pix68k」の文字) を作る。形はこのファイルの中の数値だけで決まり、
# 外部のフォントや画像は使わない。文字も線と四角で描く。
#   使い方: python3 tools/gen_logo.py   (Pillow が要る。python3-pil か pip install pillow。Pillow 12.3 で作った)
# 書き出すもの (どれも手で直さない。形を変えるときはこのファイルを直して作り直す):
#   assets/logo/icon.svg、icon-small.svg         正方形のアイコン。small は 16・32px 用に細部を省いた版
#   assets/logo/wordmark.svg、wordmark-dark.svg  横長のロゴ (アイコンと文字)。明るい背景用と暗い背景用
#   assets/logo/png/icon-<大きさ>.png            16・32 は small、48 以上は通常の版
#   assets/logo/pix68k.ico                       Windows のアイコン (16・32・48・256)
#   assets/logo/social-preview.png               GitHub の social preview (1280x640)
#   host/window_icon.h                           ホスト版のウィンドウのアイコン (64x64 の RGBA)
# ライセンス: このスクリプトのコードは GPLv3 (repo のほかのコードと同じ)。書き出す絵 (SVG、PNG、ICO、host/window_icon.h の
# 画素のデータ) は CC BY 4.0 (https://creativecommons.org/licenses/by/4.0/)。表示の名義は「pix68k project」。
# SVG と PNG は同じ形の一覧から別々に作る (SVG を読んで描くのではない)。PNG は大きく描いてから縮める (アイコンは 8 倍、social preview は 4 倍)。
import math
import os
import sys

try:
    from PIL import Image, ImageDraw
except ImportError:
    sys.exit('Pillow が要る (apt install python3-pil か pip install pillow)')

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, 'assets', 'logo')

BOARD = '#b8234f'    # 基板
DARK = '#2a0a14'     # ピンヘッダの台とチップの縁
GOLD = '#f2c14e'     # ピンとねじ穴
SILVER = '#dfe3ea'   # チップとコネクタ
FG_LIGHT = '#161a22'  # 明るい背景の上の文字
FG_DARK = '#f4f5f7'   # 暗い背景の上の文字
PI_LIGHT = '#b8234f'  # 先頭の「pi」の色 (明るい背景)
PI_DARK = '#ff6b9a'   # 同 (暗い背景)
SOCIAL_BG = '#15181e'
SS = 8                # PNG を描くときの倍率


def num(v):
    s = ('%.2f' % v).rstrip('0').rstrip('.')
    return '0' if s in ('-0', '') else s


# ---------------------------------------------------------------- 形の一覧
# ('rect', x, y, w, h, rx, 色) / ('circle', cx, cy, r, 色) / ('stroke', [部分の線...], 太さ, 色)
# 部分の線は (点の一覧を作る命令の一覧, 閉じるか)。命令は ('M', x, y)、('L', x, y)、
# ('A', cx, cy, r, a0, a1) (中心と半径と角度。角度は y が下向きの座標で、a0 から a1 へ増える向き)。
def icon_shapes(small=False):
    if small:
        # 16・32px 用。ピンを 3 本 x 2 列の四角にして、4 単位の格子 (16px で 1 画素) にそろえる
        s = [('rect', 0, 0, 64, 64, 10, BOARD), ('rect', 8, 4, 48, 20, 0, DARK)]
        for x in (12, 28, 44):
            s += [('rect', x, 8, 8, 4, 0, GOLD), ('rect', x, 16, 8, 4, 0, GOLD)]
        s += [('rect', 12, 32, 20, 20, 0, SILVER),
              ('rect', 48, 28, 16, 8, 0, SILVER), ('rect', 48, 44, 16, 8, 0, SILVER)]
        return s
    # 上端に 2 列のピンヘッダ、真ん中に銀色のチップ、右端にコネクタ 2 つ、下にねじ穴 2 つ
    s = [('rect', 2, 2, 60, 60, 10, BOARD), ('rect', 9, 8, 46, 14, 2, DARK)]
    for i in range(7):
        x = 14 + i * 6
        s += [('circle', x, 12, 1.8, GOLD), ('circle', x, 18, 1.8, GOLD)]
    s += [('rect', 14, 30, 22, 22, 2, DARK), ('rect', 17, 33, 16, 16, 1, SILVER),
          ('rect', 46, 28, 16, 10, 1, SILVER), ('rect', 46, 42, 16, 10, 1, SILVER),
          ('circle', 9, 55, 2.2, GOLD), ('circle', 40, 57, 2.2, GOLD)]
    return s


def round_box(x0, y0, x1, y1, r):
    """角の丸い四角を 1 周する線。"""
    r = min(r, (x1 - x0) / 2, (y1 - y0) / 2)
    q = math.pi / 2
    return ([('M', x0 + r, y0), ('L', x1 - r, y0), ('A', x1 - r, y0 + r, r, 3 * q, 4 * q),
             ('L', x1, y1 - r), ('A', x1 - r, y1 - r, r, 0, q),
             ('L', x0 + r, y1), ('A', x0 + r, y1 - r, r, q, 2 * q),
             ('L', x0, y0 + r), ('A', x0 + r, y0 + r, r, 2 * q, 3 * q)], True)


# 文字の骨組み。原点は小文字の高さの上端、ベースラインは y=H。線の太さは SW
H, W, R, TAIL_R, SW, TRACK = 22, 21, 7, 9, 8, 5
ASC, DESC = 0.7 * H, 0.45 * H
SKEW = math.tan(math.radians(12))   # 右に 12 度倒す (ベースラインが軸)


def glyph(ch):
    """戻り値: (部分の線の一覧, 点 (i の上の四角) の一覧, 字の幅)。"""
    if ch == 'p':
        return [round_box(0, 0, W, H, R), ([('M', 0, 0), ('L', 0, H + DESC)], False)], [], W
    if ch == 'i':
        return [([('M', 0, 0), ('L', 0, H)], False)], [(0, -0.42 * H)], 0
    if ch == 'x':
        wx = 0.9 * W
        return [([('M', 0, 0), ('L', wx, H)], False), ([('M', wx, 0), ('L', 0, H)], False)], [], wx
    if ch == '6':
        tail = [('M', 0, H / 2), ('L', 0, -ASC + TAIL_R),
                ('A', TAIL_R, -ASC + TAIL_R, TAIL_R, math.pi, 1.5 * math.pi),
                ('L', max(TAIL_R, 0.82 * W), -ASC)]
        return [round_box(0, 0, W, H, R), (tail, False)], [], W
    if ch == '8':
        ins = 0.07 * W
        return [round_box(0, H - 0.9 * H, W, H, R), round_box(ins, -ASC, W - ins, -ASC + 0.8 * H, R)], [], W
    if ch == 'k':
        wk, yj, t = 0.85 * W, 0.62 * H, 0.6
        return [([('M', 0, -ASC), ('L', 0, H)], False), ([('M', wk, 0), ('L', 0, yj)], False),
                ([('M', wk * (1 - t), yj * t), ('L', wk, H)], False)], [], wk
    raise ValueError(ch)


def text_shapes(dark):
    """「pix68k」の形の一覧と幅。傾ける前の形 (傾きは SVG では skewX、PNG では画像の変形で掛ける)。"""
    fg = FG_DARK if dark else FG_LIGHT
    pi = PI_DARK if dark else PI_LIGHT
    shapes, x = [], SW / 2
    for ch, col in zip('pix68k', (pi, pi, fg, fg, fg, fg)):
        subs, dots, adv = glyph(ch)
        moved = []
        for ops, closed in subs:
            moved.append(([(o[0], o[1] + x) + tuple(o[2:]) for o in ops], closed))
        shapes.append(('stroke', moved, SW, col))
        for dx, dy in dots:
            shapes.append(('rect', x + dx - SW / 2, dy - SW / 2, SW, SW, 0, col))
        x += adv + SW + TRACK
    return shapes, x - TRACK - SW / 2


TEXT_X, TEXT_Y = 82, 14 + ASC       # 横長のロゴの中での文字の位置
TEXT_W = text_shapes(False)[1] + 6  # 傾けた分の幅を足す
WORD_W, WORD_H = TEXT_X + TEXT_W + 4, 64


# ---------------------------------------------------------------- SVG
def ops_d(ops, closed):
    out = []
    for o in ops:
        if o[0] in 'ML':
            out.append('%s%s,%s' % (o[0], num(o[1]), num(o[2])))
        else:
            _, cx, cy, r, a0, a1 = o
            out.append('A%s,%s 0 0 1 %s,%s' % (num(r), num(r), num(cx + r * math.cos(a1)), num(cy + r * math.sin(a1))))
    return ' '.join(out) + (' Z' if closed else '')


def svg_shapes(shapes):
    out = []
    for s in shapes:
        if s[0] == 'rect':
            _, x, y, w, h, rx, col = s
            r = ' rx="%s"' % num(rx) if rx else ''
            out.append('<rect x="%s" y="%s" width="%s" height="%s"%s fill="%s"/>' % (num(x), num(y), num(w), num(h), r, col))
        elif s[0] == 'circle':
            out.append('<circle cx="%s" cy="%s" r="%s" fill="%s"/>' % (num(s[1]), num(s[2]), num(s[3]), s[4]))
        else:
            _, subs, sw, col = s
            d = ' '.join(ops_d(ops, closed) for ops, closed in subs)
            out.append('<path d="%s" fill="none" stroke="%s" stroke-width="%s" stroke-linecap="butt" '
                       'stroke-linejoin="round"/>' % (d, col, num(sw)))
    return '\n'.join('  ' + o for o in out)


LICENSE_URL = 'https://creativecommons.org/licenses/by/4.0/'
NOTE = ('<!-- pix68k のロゴ。(c) pix68k project、CC BY 4.0 (%s)。tools/gen_logo.py が作った (手で直さない) -->'
        % LICENSE_URL)


def icon_svg(small):
    return ('<svg xmlns="http://www.w3.org/2000/svg" width="64" height="64" viewBox="0 0 64 64" role="img" '
            'aria-label="pix68k">\n%s\n%s\n</svg>\n' % (NOTE, svg_shapes(icon_shapes(small))))


def wordmark_svg(dark):
    text, _ = text_shapes(dark)
    inner = svg_shapes(text).replace('\n', '\n  ')
    return ('<svg xmlns="http://www.w3.org/2000/svg" width="%s" height="%d" viewBox="0 0 %s %d" role="img" '
            'aria-label="pix68k">\n%s\n%s\n  <g transform="translate(%d,%s) translate(0,%d) skewX(-12) translate(0,%d)">\n'
            '  %s\n  </g>\n</svg>\n'
            % (num(WORD_W), WORD_H, num(WORD_W), WORD_H, NOTE, svg_shapes(icon_shapes()),
               TEXT_X, num(TEXT_Y), H, -H, inner))


# ---------------------------------------------------------------- PNG (Pillow)
def flatten(ops):
    pts = []
    for o in ops:
        if o[0] in 'ML':
            pts.append((o[1], o[2]))
        else:
            _, cx, cy, r, a0, a1 = o
            n = 24
            for i in range(1, n + 1):
                a = a0 + (a1 - a0) * i / n
                pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
    return pts


def draw_shapes(img, shapes, k, ox=0.0, oy=0.0):
    """shapes を k 倍にして (ox, oy) だけずらし、img に描く。重なりは上書き (どの形も不透明)。"""
    d = ImageDraw.Draw(img)

    def P(x, y):
        return ((x + ox) * k, (y + oy) * k)

    for s in shapes:
        if s[0] == 'rect':
            _, x, y, w, h, rx, col = s
            x0, y0 = P(x, y)
            x1, y1 = P(x + w, y + h)
            # Pillow の四角は右下の画素を含むので 1 引く
            if rx:
                d.rounded_rectangle([x0, y0, x1 - 1, y1 - 1], radius=rx * k, fill=col)
            else:
                d.rectangle([x0, y0, x1 - 1, y1 - 1], fill=col)
        elif s[0] == 'circle':
            _, cx, cy, r, col = s
            x0, y0 = P(cx - r, cy - r)
            x1, y1 = P(cx + r, cy + r)
            d.ellipse([x0, y0, x1 - 1, y1 - 1], fill=col)
        else:
            _, subs, sw, col = s
            hw = sw / 2
            for ops, closed in subs:
                pts = flatten(ops)
                if closed:
                    pts.append(pts[0])
                for (ax, ay), (bx, by) in zip(pts, pts[1:]):
                    L = math.hypot(bx - ax, by - ay)
                    if L < 1e-9:
                        continue
                    nx, ny = -(by - ay) / L * hw, (bx - ax) / L * hw
                    d.polygon([P(ax + nx, ay + ny), P(bx + nx, by + ny), P(bx - nx, by - ny), P(ax - nx, ay - ny)], fill=col)
                # 丸い継ぎ目。端 (開いた線の最初と最後) は切りっぱなしなので丸を置かない
                joints = pts[:-1] if closed else pts[1:-1]
                for jx, jy in joints:
                    x0, y0 = P(jx - hw, jy - hw)
                    x1, y1 = P(jx + hw, jy + hw)
                    d.ellipse([x0, y0, x1 - 1, y1 - 1], fill=col)


def shrink(img, n):
    """n 分の 1 に縮める (n x n の画素の平均)。透明な画素の色が混ざらないよう、アルファを掛けた形で平均する。"""
    return img.convert('RGBa').reduce(n).convert('RGBA')


def icon_png(size):
    """size x size のアイコン。16・32 は small。"""
    k = size * SS / 64
    img = Image.new('RGBA', (size * SS, size * SS), (0, 0, 0, 0))
    draw_shapes(img, icon_shapes(small=size <= 32), k)
    return shrink(img, SS)


def wordmark_big(dark, k):
    """横長のロゴを k 倍で描いた画像 (縮める前)。"""
    w, h = round(WORD_W * k), round(WORD_H * k)
    img = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    draw_shapes(img, icon_shapes(), k)
    layer = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    draw_shapes(layer, text_shapes(dark)[0], k, TEXT_X, TEXT_Y)
    # 文字だけ右に倒す。出力の (x, y) には、倒す前の (x + SKEW * (y - ベースライン), y) の画素が来る
    base = (TEXT_Y + H) * k
    layer = layer.convert('RGBa').transform((w, h), Image.Transform.AFFINE, (1, SKEW, -SKEW * base, 0, 1, 0),
                                            resample=Image.Resampling.BICUBIC).convert('RGBA')
    img.alpha_composite(layer)
    return img


def social_png():
    """GitHub の social preview。不透明な暗い背景の真ん中に、暗い背景用の横長のロゴを置く。"""
    width, height = 1280, 640
    scale = 3.0                               # ロゴの倍率。左右に 240px ほど余白が残る
    logo = shrink(wordmark_big(True, scale * 4), 4)
    img = Image.new('RGBA', (width, height), SOCIAL_BG)
    img.alpha_composite(logo, ((width - logo.width) // 2, (height - logo.height) // 2))
    return img.convert('RGB')


def window_icon_h(img):
    raw = img.tobytes()
    px = [tuple(raw[i:i + 4]) for i in range(0, len(raw), 4)]
    out = ['// ホスト版 (SDL2) のウィンドウのアイコン。%dx%d、1 画素が 0xRRGGBBAA。' % img.size,
           '// tools/gen_logo.py が作った (手で直さない)。元の形は assets/logo/icon.svg と同じ。',
           '// この絵 (下の画素のデータ) は pix68k のロゴで、(c) pix68k project、CC BY 4.0 (%s)。' % LICENSE_URL,
           '#pragma once', '', '#include <stdint.h>', '',
           'static constexpr int kWindowIconSize = %d;' % img.size[0],
           'static const uint32_t kWindowIcon[kWindowIconSize * kWindowIconSize] = {']
    for i in range(0, len(px), 8):
        out.append('    ' + ', '.join('0x%02x%02x%02x%02x' % p for p in px[i:i + 8]) + ',')
    out += ['};', '']
    return '\n'.join(out)


def main():
    os.makedirs(os.path.join(OUT, 'png'), exist_ok=True)
    for name, text in (('icon.svg', icon_svg(False)), ('icon-small.svg', icon_svg(True)),
                       ('wordmark.svg', wordmark_svg(False)), ('wordmark-dark.svg', wordmark_svg(True))):
        with open(os.path.join(OUT, name), 'w', encoding='utf-8') as fh:
            fh.write(text)
    icons = {size: icon_png(size) for size in (16, 32, 48, 64, 128, 256, 512)}
    for size, img in icons.items():
        img.save(os.path.join(OUT, 'png', 'icon-%d.png' % size), optimize=True)
    # ICO は大きさごとに別の絵を入れる (Pillow に任せると 256px を縮めた絵になり、16・32px が small にならない)
    ico = [icons[s] for s in (16, 32, 48, 256)]
    ico[-1].save(os.path.join(OUT, 'pix68k.ico'), format='ICO', sizes=[(i.width, i.height) for i in ico],
                 append_images=ico[:-1])
    social_png().save(os.path.join(OUT, 'social-preview.png'), optimize=True)
    with open(os.path.join(ROOT, 'host', 'window_icon.h'), 'w', encoding='utf-8') as fh:
        fh.write(window_icon_h(icons[64]))


if __name__ == '__main__':
    main()
