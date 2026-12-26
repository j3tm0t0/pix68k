# M PLUS 1p

設定メニューの英数字は、M PLUS 1p Medium の輪郭から作る (`tools/gen_menu_outline.py` → `src/platform/menu_outline.h`)。
フォントのファイル (1.7MB) はここに置いていない。作り直すときは
<https://github.com/google/fonts/tree/main/ofl/mplus1p> の `MPLUS1p-Medium.ttf` を使う
(SHA-256 `28b2f52a40ae988064810b71d67e127df75a16e08d7df4e192d1006e4075394f`)。

ライセンスは `OFL.txt` (SIL Open Font License 1.1。Reserved Font Name の指定はない)。字を抜き出して形式を変えたもの
(`src/platform/menu_outline.h` の字の部分) も、同じライセンスで配る。
