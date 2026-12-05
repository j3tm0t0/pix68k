"""ファイルを入れた 2HD のフロッピーディスクのイメージ (XDF、1232KB、FAT12) を作る (#491 の KEYCHK.R、#508 の RATECHK.R を配るため)。

  python3 -I make_xdf.py out.xdf FILE...

起動ディスクではない (Human68k を起動したあと B: などに入れて使う)。このディスクから起動すると、
起動ディスクでないことを出して止まる。ファイルはルートディレクトリに、名前を大文字の 8.3 にして入れる。
並びは Human68k 3.02 の FORMAT で作った 2HD と同じ (1024 バイト / セクタ、1 クラスタ 1 セクタ、
FAT 2 本 x 2 セクタ、ルートディレクトリ 192 エントリ)。日付は再現できるよう決めた値にする。
"""
import os
import struct
import sys

SECTOR = 1024
TOTAL = 1232             # 77 シリンダ x 2 面 x 8 セクタ
FAT_SECTORS = 2
ROOT_ENTRIES = 192
ROOT_AT = 1 + 2 * FAT_SECTORS                 # 予約 1 + FAT 2 本
DATA_AT = ROOT_AT + ROOT_ENTRIES * 32 // SECTOR
MEDIA = 0xFE
DATE = ((2026 - 1980) << 9) | (12 << 5) | 2   # 2026-12-02
TIME = 0


def boot_sector():
    b = bytearray(SECTOR)
    b[0:2] = b'\x60\x3c'                      # bra.s $3E
    b[2:11] = b'\x90PIX68K  '
    # BPB (リトルエンディアン)
    struct.pack_into('<HBHBHHBHHH', b, 0x0B, SECTOR, 1, 1, 2, ROOT_ENTRIES, TOTAL, MEDIA, FAT_SECTORS, 8, 2)
    msg = b'\r\nNot a system disk (PIX68K data disk)\r\n\0'
    # $3E: lea msg(pc),a1 (msg は $48、PC は拡張語の $40) / moveq #$21,d0 (_B_PRINT) / trap #15 / bra.s *
    code = struct.pack('>HH', 0x43FA, 8) + b'\x70\x21\x4e\x4f\x60\xfe'
    b[0x3E:0x3E + len(code)] = code
    b[0x3E + len(code):0x3E + len(code) + len(msg)] = msg
    return b


NAME_CHARS = set('ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789!#$%&\'()-@^_`{}~')


def short_name(path):
    """ファイル名を、ディレクトリのエントリの 11 バイト (名前 8 + 拡張子 3、空白で埋める) にする"""
    base = os.path.basename(path).upper()
    stem, dot, ext = base.partition('.')
    if (not stem or len(stem) > 8 or len(ext) > 3 or (dot and not ext)
            or not set(stem + ext) <= NAME_CHARS):
        raise ValueError(f'8.3 の名前にできない: {os.path.basename(path)}')
    return stem.ljust(8).encode('ascii') + ext.ljust(3).encode('ascii')


def build(files):
    image = bytearray(SECTOR * TOTAL)
    image[0:SECTOR] = boot_sector()
    links = [0xFFE, 0xFFF] + [0] * (TOTAL - DATA_AT)
    root = bytearray(ROOT_ENTRIES * 32)
    cluster = 2
    if len(files) > ROOT_ENTRIES:
        raise ValueError(f'ルートディレクトリに入るのは {ROOT_ENTRIES} 個まで')
    names = [short_name(path) for path in files]
    if len(set(names)) != len(names):
        raise ValueError('大文字にすると同じ名前になるファイルがある')
    for n, path in enumerate(files):
        with open(path, 'rb') as f:
            data = f.read()
        count = -(-len(data) // SECTOR)       # 空のファイルはクラスタを使わない (最初のクラスタは 0)
        if cluster + count - 2 > TOTAL - DATA_AT:
            raise ValueError('ディスクに入りきらない')
        first = cluster if data else 0
        if data:
            for i in range(count):
                links[cluster + i] = cluster + i + 1 if i + 1 < count else 0xFFF
            at = (DATA_AT + cluster - 2) * SECTOR
            image[at:at + len(data)] = data
            cluster += count
        entry = names[n] + bytes([0x20]) + bytes(10) + struct.pack('<HHHI', TIME, DATE, first, len(data))
        root[n * 32:(n + 1) * 32] = entry
    if len(links) % 2:
        links.append(0)                     # FAT12 は 2 エントリを 3 バイトに詰めるので、偶数個にそろえる
    fat = bytearray(FAT_SECTORS * SECTOR)
    for i in range(0, len(links), 2):
        v = links[i] | links[i + 1] << 12
        fat[i // 2 * 3:i // 2 * 3 + 3] = v.to_bytes(3, 'little')
    for k in range(2):
        at = (1 + k * FAT_SECTORS) * SECTOR
        image[at:at + len(fat)] = fat
    image[ROOT_AT * SECTOR:ROOT_AT * SECTOR + len(root)] = root
    return image


def main():
    if len(sys.argv) < 3:
        sys.exit('usage: make_xdf.py out.xdf FILE...')
    image = build(sys.argv[2:])
    with open(sys.argv[1], 'wb') as f:
        f.write(image)


if __name__ == '__main__':
    main()
