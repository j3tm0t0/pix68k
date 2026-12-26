# キーボード

USB キーボード、Ctrl + Alt + Delete での再起動、Raspberry Pi 400 のキーボードのキーの置き換え、カーソルキーをテンキーとして使う設定、ZUIKI X68000 Z のキーボード。

## USB キーボードと Ctrl + Alt + Delete

USB キーボードは 4 台まで使える (Circle の `ukbd1`〜`ukbd8` のうち、つないだ順に 4 台)。

- すべてのキーボードの入力を合わせて X68000 に送る。同じキーを 2 台で押したときは、両方を離すまで押したまま
- あとからつないだり外したりしてもよい。外したキーボードで押していたキーは離したことにする (ほかのキーボードで押しているキーはそのまま)
- キーボードの種類 (Pi 400 の本体のキーボードか) はキーボードごとに決める。Pi 400 に外付けの USB キーボードをつなぐと、
  外付けのほうは普通の USB キーボードとして扱う (`pix68k.cfg` の `keyboard=` を `auto` 以外にしたときは、すべてのキーボードがその種類になる)
- LED は、つないでいるすべてのキーボードに送る (1 回の主ループで 1 台ずつ)。Circle の USB の制御転送 (Raspberry Pi 3 の DWHCI など) には
  タイムアウトがないので、LED の要求に答えないキーボードがあると主ループが回らなくなり、Ctrl + Alt + Delete も受け付けない (前からある制約)
- 合わせたあとの押しているキーが 6 つを超えても、すべて X68000 に送る。1 台のキーボードが ErrorRollOver (押しすぎ) を送ってきたときは、
  そのキーボードの前の状態のままにする
- 接続したときのログに `keyboard attached (0627:0001, country 0, rpi-country 0, layout usb, auto, ukbd1, keyboard 1, interface 0)` のように、
  Circle の装置の名前と、何台目の枠に入れたか、USB のインタフェースの番号を出す

USB キーボードの Ctrl + Alt + Delete で Raspberry Pi を再起動する (離れた場所にある pix68k 専用の Pi を、USB キーボードとして動く
マイコンなどから再起動するため)。

- Ctrl (左右どちらでも) と Alt (左右どちらでも) を押したまま Delete を押すと、メニューの Restart と同じく、書き戻していないディスクと
  SRAM を書いてから再起動する。Delete は X68000 に送らない。押していた Ctrl と Alt (X68000 の CTRL と XF1 / XF5) は、X68000 には
  離したことにし、一度離すまで送らない。3 つのキーは別々のキーボードで押してもよい
- 次のときは再起動せず、X68000 にそのまま送る:
  - Delete を先に押してから Ctrl と Alt を押したとき
  - GUI (Windows / Command のキー。X68000 の OPT.1 / OPT.2) も押しているとき。X68000 のリセット (ホットリスタート、CTRL + OPT.1 + DEL) は
    Ctrl + GUI (Windows / Command) + Delete で打つ。Pi 400 では Ctrl + ラズベリー + O + Delete (ラズベリー + O が OPT.1。O を Delete より先か同時に押す。
    OPT.1 を押している間は置き換えないので、Delete は INS にならない)
  - F11 か F20 (どちらも X68000 の XF1) も押しているとき。Ctrl + F11 + Delete と Ctrl + Alt + F11 + Delete は、X68000 に CTRL + XF1 + DEL として
    そのまま送る (Alt も XF1 になるが、F11 を押していなければ Pi の再起動になる)。X68000 のリセットにはならない (実機の Human68k では
    CTRL + XF1 で ASK68K (かな漢字変換) が動く)
  - Pi 400 でラズベリーのキーを押しているとき (ラズベリー + Delete は INS になる)。置き換えはキーボードごとなので、ラズベリーを本体で、
    Ctrl + Alt + Delete を外付けのキーボードで押したときは再起動する。`keyboard=pi400us` などに固定すると外付けのキーボードの左 GUI も
    ラズベリーのキー (切り替えのキー) になるので、外付けの Ctrl + GUI + Delete は X68000 のリセットにならない (Ctrl + 左 GUI + Delete は
    Ctrl + INS になる。Pi 400 の本体と同じく Ctrl + 左 GUI + O + Delete で打つ)
- 設定メニューを開いていても再起動する。ROM がないとき (M0 の動作) も再起動する
- ディスクか SRAM を書けないとき (SD カードに空きがないときなど) は再起動せず、ログに警告を出して X68000 を動かし続ける。
  断ったあと 60 秒以内にもう一度 Ctrl + Alt + Delete を押すと、書き戻しをもう一度試し、それでも書けなければ書かずに再起動する
  (メニューの Restart を 2 回選んだときと同じ)。書いている間 (最大で数秒) に押し直した分は、断ったときに捨てる (断ったあとの 2 回目と
  取り違えないため。`platform::RebootRequest`)。X68000 を動かしているコア 1 が 5 秒たっても止まらないときも、書けないときと同じに扱う
- `tools/deploy_pi.sh` で起動したときは、ログを `/pix68k/log.txt` に書いてから再起動する。tryboot は次の 1 回の起動だけなので、
  決めた秒数がたったときと同じく Linux に戻る
- ホスト版では何もしない
- 実機 (Raspberry Pi 3 Model B+) で、USB キーボードとして動かした Raspberry Pi Pico から Ctrl + Alt + Delete を送り、書き戻し、再起動、
  キーボードの見つけ直しまで動くことを確かめた

X68000 にキーが届いているか (スキャンコードと文字コード) は、X68000 の上で動かす確認プログラム `KEYCHK.R` で見られる
([tools/keycheck/README.md](../tools/keycheck/README.md))。

## カーソルキーをテンキーの 2 / 4 / 6 / 8 として使う

テンキーのない小さなキーボードで、テンキーの 2 / 4 / 6 / 8 で動かすゲームを遊ぶための設定 (#676)。`pix68k.cfg` に `cursor_numpad=on` と書くか、設定メニューの
Input のページの Cursor keys as numpad を on にすると、カーソルキーの入力をテンキーの入力として X68000 に送る (既定は `off`)。
メニューで変えるとすぐに反映する。次の起動でも使うには Save settings で保存する。ホスト版も同じで (Save settings で保存するには `--config` が要る)、起動オプションは `--cursor-numpad` / `--no-cursor-numpad`。

| カーソルキー | X68000 に送るキー |
| --- | --- |
| ↑ | テンキーの 8 |
| ↓ | テンキーの 2 |
| ← | テンキーの 4 |
| → | テンキーの 6 |

- 2 つ同時に押すと、両方を送る (↑ と → なら 8 と 6)。斜めの移動にテンキーの 7、9、1、3 を使うゲームには向かない
- この設定が on のときは、X68000 のカーソルキーを入力できない。Human68k のコマンドラインなどでカーソルキーを使うときは off に戻す
- 接続しているすべての USB キーボードに適用する
- テンキーの 8 と ↑ を同時に押したときは、両方を離すまで 8 を押したままになる (同じキーを 2 台のキーボードで押したときと同じ)
- 設定メニュー、ミキサー、Wi-Fi のパスワードの入力画面、起動の組み合わせを選ぶメニューでは、この設定が on でもカーソルキーをそのまま使える
- `keyboard=` のキーボードの種類に応じた置き換えを先に行う。Pi 400 のラズベリー + ↑ は、この設定が on でも ROLL DOWN になる。その置き換えのあともカーソルキーのままのものだけをテンキーにする
- VNC と `POST /key` から送ったカーソルキーは、キーボードの種類に応じた置き換えと同じく対象にしない。テンキーの入力を送るには、テンキーの usage ID (`down=60` など) を使う
- ホスト版で `--joy-keys` を付けたときは、カーソルキーをジョイスティックの入力にするので、テンキーにはしない

## Windows のホスト版の Windows キー

Windows のホスト版では、pix68k のウィンドウを選んでいる間、キーボードをつかむ (SDL の `SDL_SetWindowKeyboardGrab()`)。Windows キー (OPT.1 / OPT.2) は
スタートメニューを開かずに X68000 に届く。その間は Windows キーを使うショートカット (Windows + D など) も Windows に届かない。Windows の機能を使うときは、
Alt + Tab かマウスで、ほかのウィンドウに移る。Windows + L と Ctrl + Alt + Delete は Windows が先に受け取る。

## Pi 400 のキーボード

Pi 400 の本体のキーボードは、Pi の中では USB の HID キーボードとして見える (VID:PID は `04d9:0007`。US 版と日本語版で同じ)。
対応しているのは日本語版と英語 (US) 版で、ほかの国の配列 (英国版など) の Pi 400 は US 版として扱う (`keyboard=auto` では、`rpi-country-code` が 7 でなく、`bCountryCode` も 15 でなければ `pi400us` になる)。
X68000 にしかないキーを置ける余りのキーがないので、ラズベリーのキー (左 GUI) を押している間、ほかのキーを X68000 のキーに置き換える
(`src/platform/key_remap.h`)。Fn はキーボードの中で処理されて USB に出てこないので、切り替えには使えない。
置き換えた先は、普通の USB キーボードの F13〜F24 などと同じ usage ID なので、X68000 の側は区別しない。

| X68000 のキー | 普通の USB キーボード | Pi 400 (英語 (US) 版、日本語版) |
| --- | --- | --- |
| 設定メニュー | 左 Windows (Command) + M、Scroll Lock、Application、Menu | ラズベリー + M |
| 音を鳴らしたまま変えるミキサー (X68000 のキーではない) | Shift + 左 Windows + M、Shift + Scroll Lock、Application、Menu | Shift + ラズベリー + M |
| X68000 の画面と TS-6BGA の切り替え (X68000 のキーではない。TS-6BGA と画面を共有しているときだけ。[ts6bga.md](ts6bga.md)) | Ctrl + 左 Windows + M、Ctrl + Scroll Lock、Application、Menu | Ctrl + ラズベリー + M |
| XF1 | 左 Alt、F11、F20 | 左 Alt、F11、ラズベリー + 1 |
| XF2 | F12、無変換、F21 | F12、ラズベリー + 2 (日本語版は 無変換 も) |
| XF3 | 変換、F22 | ラズベリー + 3 (日本語版は 変換 も) |
| XF4 | カタカナひらがな、F23 | ラズベリー + 4 (日本語版は カタカナひらがな も) |
| XF5 | 右 Alt、F24 | 右 Alt、ラズベリー + 5 |
| かな | F16 | ラズベリー + K |
| ローマ字 | F17 | ラズベリー + R |
| コード入力 | F18 | ラズベリー + C |
| 記号入力 | F13 | ラズベリー + S |
| 登録 | F14 | ラズベリー + T |
| HELP | F15、Help | ラズベリー + H |
| ひらがな | Mac の かな (LANG1) | ラズベリー + G |
| 全角 | F19 | ラズベリー + Z (日本語版は 半角/全角 も) |
| OPT.1 | 左 GUI (Windows / Command) | ラズベリー + O |
| OPT.2 | 右 GUI | ラズベリー + P |
| COPY | Print Screen、Copy | ラズベリー + Y |
| BREAK | Pause、Stop | ラズベリー + B |
| UNDO | End、Undo | ラズベリー + U、ラズベリー + → |
| CLR | Num Lock (テンキーの左上) | ラズベリー + L |
| INS | Insert | ラズベリー + Delete |
| HOME | Home | ラズベリー + ← |
| ROLL UP | Page Down | ラズベリー + ↓ |
| ROLL DOWN | Page Up | ラズベリー + ↑ |
| _ (JIS の ろ) | ろ、ISO 配列の左 SHIFT の右 | ラズベリー + / (日本語版は ろ も) |
| ¥ | ` (JIS の 半角/全角 の位置)、¥ | US 版は `、日本語版は ¥ |
| テンキー | テンキー | Num Lock を点けたときのキーボードのテンキー (下を参照) |

ほかのキーは普通の USB キーボードと同じで、JIS 配列で同じ位置にある X68000 のキーになる。

`tests/unit/key_remap_test.cpp` で、Pi 400 にある (と分かっている) キーだけで X68000 のキーがテンキー以外すべて打てることを確かめている。

- ラズベリーのキーは、それだけでは何も送らない。Pi 400 では OPT.1 にならない
- ラズベリー + O / P (OPT.1 / OPT.2) を押している間は、ほかのキーを置き換えない (ラズベリー + O + C は OPT.1 + C になる)
- 置き換え先はキーを押した時点で決め、離すまで変えない。ラズベリー + K を押したままラズベリーを先に離しても、K を離すまで かな を押したまま。
  K を押したままラズベリーを押しても K のまま。ラズベリー + O + C のあと O を先に離しても、C は C のまま
- Raspberry Pi の説明書によると、Pi のキーボードは Num Lock がオンの間、一部の文字のキーがテンキーとして動く。
  X68000 の INS の状態に合わせて Num Lock をオンにすると文字が打てなくなるので、Pi 400 では INS の状態を Num Lock の LED に反映しない。
  Num Lock のキーは X68000 に送らず、Num Lock のオンとオフ (LED と、キーボードの中のテンキー) を切り替える。CLR はラズベリー + L で打つ
- Pi 400 の上で、接続したキーボードの VID:PID が `04d9:0007` なら Pi 400 のキーボードとして扱う (`04d9` は Holtek の VID でほかのキーボードにもあるので、ほかの機種では自動で切り替えない)。US 版と日本語版は VID:PID が同じで、日本語版の HID 記述子の
  `bCountryCode` (国のコード) も 0 だった。そこで、ファームウェアが device tree の `/chosen/rpi-country-code` に入れる配列の番号が 7 (日本) のとき、
  または `bCountryCode` が 15 (日本) のときに日本語版とする (#359)。Raspberry Pi OS の初回設定 (piwiz) も `rpi-country-code` で配列を決めていて、
  その表では 1 が英国、4 が米国、7 が日本 (0 は不明)。日本語版で処理が変わるのは、半角/全角 のキーを ¥ ではなく 全角 にすることだけ。
  自動で見分けられなければ、`pix68k.cfg` に `keyboard=pi400jp` と書いて選ぶ。`keyboard=usb` と書くと、ラズベリーのキーの置き換えをしない
  (普通の USB キーボードと同じく、ラズベリー + M だけは Menu キーにする。下の「左 Windows + M で設定メニューを開く」)
- 外付けの USB キーボードもいっしょに使える。ラズベリーのキーの置き換えをするのは、Pi 400 の本体のキーボード (`04d9:0007`) だけ (`keyboard=auto` のとき。上の「USB キーボードと Ctrl + Alt + Delete」を参照)
- 接続したときのログに `keyboard attached (04d9:0007, country 0, rpi-country 4, layout pi400us, auto, ukbd1, keyboard 1, interface 0)` のように、VID:PID、`bCountryCode`、`rpi-country-code` (読まなかったときとなかったときは 0。読むのは Pi 400 で `keyboard=auto` のときだけ)、選んだキーボードの種類を出す
- Ctrl + Alt + Delete は Raspberry Pi の再起動になる。X68000 のリセット (ホットリスタート、CTRL + OPT.1 + DEL) は Ctrl + ラズベリー + O + Delete で打つ (ラズベリー + O を押してから Delete。ラズベリーを押していても、OPT.1 を押している間は Delete を INS に置き換えない)

### 左 Windows + M で設定メニューを開く

普通の USB キーボードでも、左 Windows (Mac のキーボードは左 Command) + M で設定メニュー、Shift + 左 Windows + M でミキサー、Ctrl + 左 Windows + M で
X68000 の画面と TS-6BGA の切り替え (TS-6BGA と画面を共有していないときは設定メニュー) になる (#511)。`keyboard=` の設定によらない (`zuiki` を除く。Z のキーボードでは左 GUI が ひらがな なので、OPT.1 + OPT.2 + HELP で開く)。Scroll Lock も Menu もない US のコンパクトキーボードなどで、
設定を書かずにメニューを開けるようにするため。

- 左 Windows + M の M を Menu キーに置き換えている (`src/platform/key_remap.h`)。普通の USB キーボードでは、左 Windows は X68000 の
  OPT.1 のまま送るので、左 Windows 単体や、M 以外のキーとの組み合わせ (左 Windows + K は OPT.1 + K など) は前と同じ。
  `keyboard=pi400us` / `pi400jp` では、左 Windows はラズベリーのキーの代わりで、X68000 には送らない (前と同じ)
- 普通の USB キーボードでは、左 Windows を M より先に押すと、その時点で X68000 に OPT.1 (Shift や Ctrl もいっしょなら SHIFT、CTRL も) が届き、
  メニューやミキサーを開くときに離したことにする。OPT.1 の押下に反応するソフトでは、1 回押したことになる
  (キーボードが左 Windows と M を同じレポートで送ったときは、OPT.1 は届かない)
- その代わり、X68000 の OPT.1 + M は、左 Windows を先に押すと打てない。M を先に押してから左 Windows を押すと M は置き換えないが、
  その前に M 単体の押下が X68000 に届くので、OPT.1 を押しながら M を押したことにはならない。この設定を切る項目はない
- 左 Windows と M は同じキーボードで押す。キーボードを 2 台つないで、片方の左 Windows ともう片方の M を押しても置き換えない
  (左 Windows の側が普通の USB キーボードなら OPT.1 + M、`keyboard=pi400us` / `pi400jp` なら M だけが X68000 に届く)
- 置き換えるかは M を押した時点で決め、離すまで変えない。左 Windows を先に離しても、M を離すまで Menu キーのまま (X68000 に M は届かない)
- 右 Windows (OPT.2) + M は置き換えない
- VNC (#499) と `POST /key` から送るキーは置き換えない。メニューを開くには Scroll Lock (`down=47`) を送る
- ホスト版は前と同じ (F12、Scroll Lock、Application で開く。macOS では Command + M がウィンドウをしまうキーなので使わない)

### Pi 400 の配列をほかのキーボードで使う

ほかの機種でも、`pix68k.cfg` に `keyboard=pi400us` (日本語配列は `keyboard=pi400jp`) と書いて起動し直すと、左 Windows (Command) キーがラズベリーのキーの代わりになり、
上の表の Pi 400 の列のキーで X68000 にしかないキーを打てる (Pi 5 と、Scroll Lock などのないキーボードで `pi400us` を確かめた)。設定メニューを開くだけなら、この設定は要らない。

- つないだすべてのキーボードがこの扱いになる
- 左 Windows キー単体と Num Lock は X68000 に届かない。OPT.1 は左 Windows + O、CLR は左 Windows + L で打つ (ほかのキーも上の表の Pi 400 の列と同じ)
- X68000 のリセットは、Ctrl + 左 Windows + Delete ではなく Ctrl + 左 Windows + O + Delete で打つ

実機で確かめたこと:

- 日本語版の Pi 400 (c03130) のキーボードは VID:PID が `04d9:0007` で、`bCountryCode` は 0 だった。`bCountryCode` だけで見ていた前の版では US 版 (`pi400us`) と判定されたため、`pix68k.cfg` に `keyboard=pi400jp` と書く必要があった (#359)
- `rpi-country-code` は、日本語版 (400J) で 7、US 版 (400us) で 4 だった。どちらも `keyboard=auto` で正しい種類になった (#359)
- US 版のキーボードも VID:PID は `04d9:0007` だった
- US 版の Pi 400 で、Num Lock をオンにするとキーボードの中のテンキーを使えた
- 日本語版の Pi 400 (400J) で `keyboard=pi400jp` を指定し、Human68k 3.02 のコマンドラインで、半角/全角 のキーで 全角 になること、¥ のキーで ¥ が入ること、Shift + ろ で _ が入ることを確かめた
  (かなでないとき、X68000 の _ のキーは Shift なしでは文字にならない)

実機で確かめていないこと:

- ファームウェアが古いときに `rpi-country-code` が入るか。入らなければ 0 になり、`bCountryCode` が 15 でなければ US 版 (`pi400us`) と判定される
- 日本語版の Num Lock とキーボードの中のテンキー
- 日本語版の 無変換、変換、カタカナひらがな のキー
- Fn + Delete (Insert) 以外の Fn の組み合わせ (Home、Page Up など) で送られる usage ID。
  Fn の組み合わせを使わずに打てるよう、HOME、ROLL UP、ROLL DOWN、INS もラズベリーのキーとの組み合わせに割り当てた

## ZUIKI X68000 Z のキーボード

ZUIKI の X68000 Z に付いているキーボード (VID:PID `33dd:0011`) は、X68000 のキーをすべて持ち、普通の USB キーボードと同じ HID の usage ID で送ってくる (#565)。
`keyboard=auto` ではこのキーボードを見つけると `zuiki` の種類にし、キーの刻印どおりの X68000 のキーにして送る (`src/platform/key_remap.h`)。
`pix68k.cfg` に `keyboard=zuiki` と書くと、つないだすべてのキーボードをこの種類にする。背面のスイッチは X68 の側にしておく。

| Z のキー | Z が送ってくる usage | その usage は、普通の USB キーボードでは |
| --- | --- | --- |
| OPT.1 / OPT.2 | F11 / F12 | XF1 / XF2 |
| ひらがな / 全角 | 左 GUI / 右 GUI | OPT.1 / OPT.2 |
| XF1 / XF5 | 左 Alt / 右 Alt | 同じ |
| XF2 / XF3 / XF4 | 無変換 / 変換 / カタカナひらがな | 同じ |
| かな / ローマ字 / コード入力 | Print Screen / Scroll Lock / Pause | COPY / 設定メニュー / BREAK |
| 記号入力 / 登録 / HELP | Mute / Volume Down / Volume Up | なし |
| BREAK | ` (JIS の 半角/全角 の位置) | ¥ |
| COPY | Application | 設定メニュー |
| ROLL UP / ROLL DOWN | Page Up / Page Down | ROLL DOWN / ROLL UP |
| CAPS、INS、HOME、DEL、UNDO、CLR | Caps Lock、Insert、Home、Delete、End、Num Lock | 同じ |
| ¥、_、] | International3、International1、Non-US # | 同じ |
| テンキーの = と , | テンキーの = と , | 同じ |

ほかのキーは JIS 配列どおりで、普通の USB キーボードと同じ。X68000 のキーは kani7/USBKBD2X68K の `keymap_zuikey.h` (公開のコード) と同じにした
(`tests/unit/zuiki_kbd_test.cpp` で、その表のキーがすべて同じ X68000 のキーになることを確かめている)。

- 設定メニューは OPT.1 + OPT.2 + HELP の同時押しで開く (Scroll Lock と Application が X68000 のキーになるため)。OPT.1 + OPT.2 + HELP に Shift を足すとミキサー、Ctrl を足すと
  X68000 の画面と TS-6BGA の切り替え (普通の USB キーボードのメニューのキーと同じ)。開いているときに OPT.1 + OPT.2 + HELP をもう一度押すと閉じる。
  3 つがそろった時点で、この 3 つは X68000 に送らない (先に押した OPT.1 と OPT.2 は X68000 に届いていて、そろったときに離したことになる)。
  一度離したキーから、また X68000 に送る
- Ctrl + Alt + Delete での Pi の再起動は普通の USB キーボードと同じ。Z では CTRL + XF1 + DEL を X68000 に送れない (XF1 が左 Alt のため)。
  X68000 のリセット (CTRL + OPT.1 + DEL) は、そのまま X68000 に届く
- LED は 7 つ (かな、ローマ字、コード入力、CAPS、INS、ひらがな、全角) すべてを X68000 の状態に合わせて点け、X68000 の明るさの設定 ($54〜$57) も反映する。
  標準の LED の出力レポートではなく、interface 1 への HID の SET_REPORT (Feature、report ID 10、65 バイト) で送る (`src/platform/zuiki_kbd.h`)。
  Circle がつないだときに送る標準の LED のレポートも、このキーボードには送らない (`tools/circle_kbd_patch.sh`。送ると Z の LED が点かなくなることがあるという報告があるため)。
  LED の送り方は、`keyboard=` の設定によらず VID:PID で決める
- 明るさは $54 から順に 0xFF、0x80、0x40、0x20 で送る (XEiJ と同じ値)。明るさはステートに保存しないので、ステートを読み込んでも戻らない
- interface 1 は、Circle がゲームパッドとして扱うことがあるので、ジョイスティックには使わない (ログに `ZUIKI X68000 Z keyboard (interface 1); not used as a gamepad` と出る)
- 設定メニューでは、ROLL UP は普通のキーボードの Page Down と同じく先 (下) へ、ROLL DOWN は前 (上) へ動く (X68000 の ROLL UP は次のページを出すキーのため)
- Wi-Fi のパスワードを打つページは、Z のキーボードをつないでいると JIS 配列で始まる (Pi 400 の日本語版と同じ。ほかのキーボードで打つときは、ページの中で US に切り替える)

実機の Pi 5 に黒のキーボード (背面のスイッチは X68 の側) をつないで、キー、7 つの LED と明るさ、メニューの同時押し (開く、閉じる)、CTRL + OPT.1 + DEL、抜き差しを確かめた。
まだ確かめていないもの: Pi 3 (USB のポートが内蔵のハブの先にある)、Zero 2 W、USB ハブを通したときの LED の転送、背面のスイッチを逆の側にしたとき、黒以外の色のキーボード、OPT.1 + OPT.2 + HELP + Shift でのミキサー。
