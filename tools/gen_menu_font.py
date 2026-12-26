#!/usr/bin/env python3
# 8x16 のドットの字 (src/platform/menu_font.h。OSD、画面のメッセージ、起動メニュー、240 本の設定メニューの英数字) を、
# Spleen 8x16 (external/spleen/、BSD 2-Clause) から作る。
#   使い方: python3 -I tools/gen_menu_font.py > src/platform/menu_font.h
import os
import re
import sys

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
text = open(os.path.join(root, 'external', 'spleen', 'spleen-8x16-ascii.bdf'), encoding='ascii').read()
glyphs = {}
for c in text.split('STARTCHAR')[1:]:
    code = int(re.search(r'ENCODING (\d+)', c).group(1))
    if re.search(r'BBX (.*)', c).group(1).split()[:2] != ['8', '16']:
        sys.exit('unexpected size: 0x%02X' % code)
    glyphs[code] = [int(v, 16) for v in c.split('BITMAP\n')[1].split('ENDCHAR')[0].split()]
out = sys.stdout
out.write('// 8x16 のドットの字 (ASCII の 0x20-0x7E、1 バイトが 1 行で bit7 が左)。\n')
out.write('// tools/gen_menu_font.py が external/spleen/spleen-8x16-ascii.bdf から作った (手で直さない)。\n')
out.write('//\n// Spleen 8x16: Copyright (c) 2018-2026, Frederic Cambus\n// SPDX-License-Identifier: BSD-2-Clause (全文は external/spleen/LICENSE と NOTICE)\n')
out.write('#pragma once\n\n#include <stdint.h>\n\nnamespace platform {\n\n')
out.write('static constexpr int MENU_FONT_FIRST = 0x20, MENU_FONT_LAST = 0x7e;\n')
out.write('static const uint8_t kMenuFont[MENU_FONT_LAST - MENU_FONT_FIRST + 1][16] = {\n')
for code in range(0x20, 0x7f):
    if len(glyphs.get(code, [])) != 16:
        sys.exit('missing glyph 0x%02X' % code)
    note = {0x20: 'space', 0x5c: 'backslash'}.get(code, chr(code))
    out.write('    {%s}, // %s\n' % (', '.join('0x%02x' % v for v in glyphs[code]), note))
out.write('};\n\n} // namespace platform\n')
