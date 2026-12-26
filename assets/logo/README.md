# pix68k のロゴ

上から見た基板 (上端に 2 列のピンヘッダ、真ん中にチップ、右端にコネクタ) の絵と、「pix68k」の文字。
Raspberry Pi で動くことを表す。文字は線と四角で描いてあり、フォントは使っていない。

| ファイル | 中身 | 使っている所 |
| --- | --- | --- |
| `icon.svg` | 正方形のアイコン (64×64 の単位) | - |
| `icon-small.svg` | 16・32px 用に細部を省いたアイコン (ピンを 3 本 × 2 列の四角にした) | - |
| `wordmark.svg` | 横長のロゴ (アイコンと文字)。明るい背景用 | README の見出し |
| `wordmark-dark.svg` | 同じ。暗い背景用 | README の見出し (GitHub を暗い配色で見たとき) |
| `png/icon-16.png` 〜 `png/icon-512.png` | アイコンの PNG (16、32、48、64、128、256、512)。16 と 32 は `icon-small.svg` と同じ形 | - |
| `pix68k.ico` | Windows のアイコン (16、32、48、256 を 1 つにまとめたもの) | - |
| `social-preview.png` | GitHub の social preview (1280×640。暗い背景の真ん中に横長のロゴ) | 下の「GitHub の social preview」 |
| `../../host/window_icon.h` | ホスト版 (SDL2) のウィンドウのアイコン (64×64 の RGBA を埋め込んだもの。変わるのはウィンドウのアイコンだけで、Windows の exe のアイコンは既定のまま。SDL2 の Wayland ではアイコンが出ないことがある) | `host/main.cpp` |

## ライセンス

ロゴの絵は [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) で配る。表示の名義は「pix68k project」。

- CC BY 4.0 のもの: このディレクトリの SVG、PNG、ICO と、`tools/gen_logo.py` が書き出す絵の全部
  (`host/window_icon.h` の中の画素のデータを含む)
- GPLv3 のもの (repo のほかのコードと同じ): `tools/gen_logo.py` のコードと、ロゴを使う側のコード (`host/main.cpp` など)

使うときは「pix68k project」の名前と、CC BY 4.0 であること (上のリンク) を示し、絵を変えたならそのことも書く。
ホスト版の `pix68k` にはウィンドウのアイコンとしてこの絵が入っている。バイナリを配るときに一緒に置く `NOTICE` に、同じ表示を書いてある。

## 作り直す

どのファイルも `tools/gen_logo.py` が書き出す。手で直さず、形を変えるときはスクリプトを直して作り直す。

```sh
python3 tools/gen_logo.py    # Pillow が要る (apt install python3-pil か pip install pillow)
```

SVG と PNG は、スクリプトの中の同じ形の一覧から別々に作る。PNG は大きく描いてから縮める (アイコンは 8 倍、social preview は 4 倍)。
Pillow の版が違うと、PNG の縁の画素の値が少し変わることがある (コミットしてあるものは Pillow 12.3 で作った)。
`pix68k.ico` の中の 4 つの絵は、どれも PNG の形式で入っている (Pillow の既定)。古い `windres` や `rc` は、
小さい大きさの PNG を受け付けないことがある。いまは repo の中に `pix68k.ico` を使う所はない。

## GitHub の social preview

social preview はリポジトリのファイルからは設定されない。GitHub のリポジトリの Settings → General → Social preview で、
`social-preview.png` を手でアップロードする。

## RetroArch と RetroPie

RetroArch のコア情報ファイル (`libretro/pix68k_libretro.info`) には、コアごとのアイコンを指定する項目がない
(RetroArch に付いてくる 291 個の情報ファイルのどれにも、アイコンのキーはなかった)。
RetroPie のモジュール (`retropie/lr-pix68k.sh`) にも、アイコンを渡す所はない。EmulationStation がエミュレータごとの絵を
出せるかは確かめていない。そのため、どちらにもロゴを入れていない。フロントエンドのテーマやプレイリストに絵を付けたいときは、
`png/` のファイルを使う。
