#!/bin/sh
# Circle の FatFs の読み込み (addon/fatfs/ff.c の f_read()) を pix68k 用に書き換える (#801)。
#   使い方: tools/fatfs_run_patch.sh <元の ff.c> <書き出す先>
# ベアメタル版のビルド (tools/build_baremetal.sh) と、ホストの試験 (fatfs_run_test など) が使う。書き換える行が
# f_read() の中に 1 つずつ見つからなければ失敗し、書き出す先には触らない (Circle を上げたときに気づく。同じ行が f_write() にも
# あるので、f_read() の終わりで数を確かめる)。
#
# 元の f_read() は、クラスタの境目で必ず読み込みを分ける。クラスタが 512 バイト (Raspberry Pi OS の boot の
# パーティション) だと、ディスクのイメージの 1 チャンク (16KB) を読むのに、SD カードや USB メモリの読み込みの命令を
# 32 回出す。USB メモリでは 1 回の命令に転送が 3 回 (命令、データ、結果) 要るので、小さい命令の数がそのまま時間になる。
# fast seek の表 (fp->cltbl) のあるファイルなら、FAT を読まずに次のクラスタが分かるので、ディスクの上で続いている間は
# 1 回の命令にまとめる。表のないファイルは元のまま。まとめるのは次の範囲だけ:
#   - 16KB まで (イメージのチャンクの大きさ)。1 つのクラスタの中なら、元と同じく 16KB より長くても 1 回で読む。16KB 以上の
#     クラスタでは、16KB にそろったチャンクの読み込みは変わらない (クラスタの途中から次のクラスタにかかるときだけ、16KB まで
#     まとめる)。USB メモリのドライバは長さを 16 ビットの
#     セクタ数で送り、xHCI の 1 つの TRB は 64KB までなので、いくらでも長くしてよいわけではない
#   - 64 バイトの境目にそろったバッファ (Circle のヒープの単位) で、64KB の境目をまたがない所まで。Circle の xHCI の
#     ドライバは転送を 1 つの TRB で頼むが、TRB の指すバッファは 64KB の境目をまたげない (xHCI の仕様)。そろっていない
#     バッファは USB のドライバが別の場所を使い、またぐかどうかがここでは分からない
set -eu
[ $# -eq 2 ] || { echo "usage: $0 <ff.c> <out.c>" >&2; exit 2; }
awk '
  $0 == "FRESULT f_read (" && !f {
    print "#if FF_USE_FASTSEEK"
    print "/* pix68k (#801): sectors that can be read by one command from fp->fptr. have: up to the end of the cluster */"
    print "static UINT pix68k_run (FIL* fp, UINT have, UINT want, const BYTE* buf)"
    print "{"
    print "\tFATFS *fs = fp->obj.fs;"
    print "\tDWORD clst = fp->clust;"
    print "\tUINT room = (0x10000 - (UINT)((uintptr_t)buf & 0xFFFF)) / SS(fs);"
    print ""
    print "\tif (!fp->cltbl || ((uintptr_t)buf & 63) != 0) return have;"
    print "\tif (want > 16384 / SS(fs)) want = 16384 / SS(fs);"
    print "\tif (want > room) want = room;"
    print "\tif (have >= want) return have;"
    print "\twhile (have < want && clmt_clust(fp, fp->fptr + (FSIZE_t)have * SS(fs)) == ++clst) have += fs->csize;"
    print "\treturn have < want ? have : want;"
    print "}"
    print "#endif"
    print ""
    f = on = 1
  }
  on && $0 == "\t\t\t\t\tcc = fs->csize - csect;" {
    print "#if FF_USE_FASTSEEK"
    print "\t\t\t\t\tcc = pix68k_run(fp, fs->csize - csect, cc, rbuff);\t/* pix68k (#801): go on while the clusters are contiguous */"
    print "#else"
    print
    print "#endif"
    c++; next
  }
  on && index($0, "\t\t\t\trcnt = SS(fs) * cc;") == 1 {
    print "\t\t\t\tfp->clust += (csect + cc - 1) / fs->csize;\t/* pix68k (#801): the cluster of the last sector read */"
    r++
  }
  on && $0 == "}" { on = 0; if (c != 1 || r != 1) exit; done = 1 }
  { print }
  END { if (!done) exit 1 }' "$1" > "$2.new" ||
  { rm -f "$2.new"; echo "$1: the lines to patch were not found (f_read)" >&2; exit 1; }
mv "$2.new" "$2"
