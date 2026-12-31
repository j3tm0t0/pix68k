# Bluetooth のゲームパッド

ベアメタル版で、Raspberry Pi の内蔵の Bluetooth を使って、ゲームパッドをケーブルなしでつなぐ。**試作 (#525)**。

- 使える機種: Raspberry Pi 3 Model B、3 Model B+、3 Model A+、Zero 2 W (Pi 3 用のカーネル。#553)、Raspberry Pi 4 Model B、Raspberry Pi 400 (Pi 4 用のカーネル)、Raspberry Pi 5。実機で確かめたのは Pi 3 Model B+、Zero 2 W (BCM43430A1 の個体)、Pi 400、Pi 5 (1GB) (どれも DualShock 4 の登録と操作まで。DualSense は Pi 5 で確かめた)。Pi 3 Model B、3 Model A+、Pi 4 Model B と、Zero 2 W の BCM43430B0 の個体は試していない。Pi 2 では使えない (設定メニューに Bluetooth の項目が出ない)。
- 使えるゲームパッド: DualShock 4 (PS4 のコントローラ) と DualSense (PS5 のコントローラ、#548)。ほかのゲームパッドは試していない。Xbox のワイヤレスコントローラは、いまのものが BLE (Bluetooth Low Energy) でつなぐので使えない。
- 同時につなげるのは 2 台まで (ジョイスティック 1 と 2)。USB のゲームパッドと合わせて 2 台。

## 用意するもの

Bluetooth のチップのファームウェアは、配布の zip に入っていない。次のファイルを、SD カードの `/pix68k/bt/` (なければ `/pix68k/` の直下) に置く。

| 機種 | ファイル |
|---|---|
| Raspberry Pi 3 Model B | `BCM43430A1.hcd` |
| Raspberry Pi 3 Model B+、3 Model A+ | `BCM4345C0.hcd` |
| Raspberry Pi Zero 2 W | `BCM43430A1.raspberrypi,model-zero-2-w.hcd` か `BCM43430B0.hcd` (チップが 2 種類ある。両方置いてよい) |
| Raspberry Pi 400 | `BCM4345C5.hcd` |
| Raspberry Pi 4 Model B | `BCM4345C0.hcd` |
| Raspberry Pi 5 | `BCM4345C0.hcd` |

Zero 2 W の `BCM43430A1` は、3B の `BCM43430A1.hcd` と中身が違う。名前のとおりのファイルを置く (機種ごとの名前のファイルが無ければ `BCM43430A1.hcd` を読むが、それで動くかは試していない)。
ファイルは、Raspberry Pi OS の `/lib/firmware/brcm/` にある (パッケージは `bluez-firmware`。もとは <https://github.com/RPi-Distro/bluez-firmware>)。

有線か Wi-Fi で動いている機械なら、SD カードを PC に挿さなくても HTTP の PUT で置ける (`/pix68k/bt/` がなければ作る。[network-api.md](network-api.md))。

```sh
curl -T BCM4345C5.hcd -H "X-Pix68k-Token: ..." http://<アドレス>/files/pix68k/bt/BCM4345C5.hcd
```

どのファイルが要るか分からないときは、置かずに `bluetooth = on` で起動する。ログに `Bluetooth: chip BCM4345C5: put BCM4345C5.hcd in /pix68k/bt/ on the boot drive` と出て、設定メニューの Bluetooth のページにも同じ名前が出る。

## 使い方

1. `pix68k.cfg` に `bluetooth = on` と書く (設定メニューの Bluetooth のページで on にして Restart でもよい)。起動の組み合わせ (`pix68k-<名前>.cfg`) にも受け継がれる。
2. 設定メニューを開き、Bluetooth のページに入る。2 行目に `ready, address ...` と出ていれば使える。
3. ゲームパッドをペアリングの状態にする。DualShock 4 は PS ボタンと SHARE ボタン、DualSense は PS ボタンと CREATE ボタンを、ライトバーが速く 2 回ずつ点滅するまで押し続ける。
4. `Find a pad` を選ぶ。約 60 秒探し、見つけたゲームパッドを登録する。登録できると一覧にアドレスが出て、ライトバーが点灯する (1 台目は青、2 台目は赤)。DualSense は、タッチパッドの下のプレイヤーの LED も点く (1 台目は真ん中の 1 つ、2 台目はその両隣の 2 つ)。
5. 次からは、PS ボタンを押すだけでつながる。

つながったゲームパッドは、USB のゲームパッドと同じに使える (空いているジョイスティックのポートに入る。PS ボタンで設定メニューを開く。OPTIONS を押しながら SHARE で X68000 をリセット、SHARE を押しながら OPTIONS でステートの保存。[settings-menu.md](settings-menu.md))。ボタンの並びはソニーの配置で、○ がトリガ A (決定)、× がトリガ B、△ と □ がその連射 ([baremetal.md](baremetal.md))。DualSense の CREATE は SHARE と同じ扱い。タッチパッドは X68000 のマウスになる ([baremetal.md](baremetal.md) の「タッチパッドのマウス」)。`joy1=cyber` / `joy2=cyber` にしたポートでは、サイバースティックのスロットルになる ([cyberstick.md](cyberstick.md))。DualSense のマイクのミュートボタンは使わない。

登録を消すには、Bluetooth のページの一覧でそのゲームパッドを選び、Enter を 2 回押す。登録は SD カードの `/pix68k/bt_keys.txt` に入っている (8 台まで。HTTP からは読むことも書くこともできない)。

## 気をつけること

- **シリアルのログが止まる**: Pi 3 / Zero 2 W、Pi 4 / Pi 400 では、Bluetooth のチップが、GPIO 14 / 15 にログを出しているのと同じ UART (UART0) につながっている。`bluetooth = on` の間、GPIO 14 のログは出ない (画面、ネットワークの `/log`、syslog には出る)。Pi 5 では、チップが別の UART につながっているので、ログ (3 ピンの UART の端子) は止まらない。
- **`midi_out = uart` と同時に使えないことがある**: `midi_uart = 0` (GPIO 14) で MIDI を出しているときは、Bluetooth を始めない。Pi 3 / Zero 2 W では `midi_uart` は 0 しか選べないので、`midi_out = uart` と Bluetooth のどちらかになる。Pi 4 / Pi 400 では `midi_uart` を 2〜5 にすれば両方使える。Pi 5 では、どの `midi_uart` でも両方使える (`midi_uart = 10` は 3 ピンの UART の端子で、Bluetooth とは関係なく、その端子のログが止まる)。`midi_out = usb` は UART を使わないので、Bluetooth と同時に使える。
- **電池**: 電池が空に近い DualShock 4 は、つながって 1 秒ほどで自分から切れて電源が落ちる。充電してから使う。
  DualSense でも、電池の不足と見られる切断があった (Pi 400)。つながって 3〜32 秒で切れるのを繰り返し、ログには `closed (13)` (ゲームパッドのほうから切った) と出た。充電しながら使うと安定した。
- **USB のケーブル**: DualShock 4 や DualSense を、動いている Raspberry Pi に USB のケーブルでつなぐと、USB のゲームパッドになる。Bluetooth の接続が残っていても、同じゲームパッドなら USB だけを使う (#736)。
  - Bluetooth で使っている途中でケーブルをつなぐと、USB に切り替わる。USB の登録が済むまで Bluetooth がつながったままなら、ジョイスティックの番号は変わらない。ゲームパッドが先に Bluetooth を切ると、つなぎ直したのと同じになり、空いている番号のうち小さいほうに入る。ケーブルを抜いたとき、Bluetooth がつながったままなら、同じ番号のまま Bluetooth に戻る。切れていたら、PS ボタンでつなぎ直す。
  - USB と Bluetooth の両方でつながっている間、設定メニューの Bluetooth のページには `joystick 1 (USB)` と出る。
  - 操作は USB でも同じ。タッチパッドも同じに使える。サイバースティックのスロットルのとき、タッチパッドで決めた位置は、上のように番号を引き継いだときは変わらない。先に Bluetooth が切れたときは中央に戻る。ライトバーとプレイヤーの LED の色や点き方は、USB では pix68k が決めない。
  - 同じゲームパッドかどうかは、USB から読んだゲームパッドの Bluetooth のアドレスで見分けるので、同じ機種を 2 台つないでも、2 台とも使える。アドレスを読めないとき (互換品など) は別のゲームパッドとして扱い、両方でつなぐと 2 台分になる。そのときはログに `cannot read the Bluetooth address over USB` と出る。ケーブルを抜くか、Bluetooth の登録を消す。
  - `pads.txt` に書いた割り当ては、USB でつないでいる間だけ使う。そのため、USB と Bluetooth が切り替わると割り当てが変わる。切り替わったときに押していたボタンと方向は、それぞれ一度離すまで使わない。
- **PS4 / PS5 本体**: 本体に登録し直したゲームパッドは、pix68k の登録を忘れる。もう一度 `Find a pad` で登録する。
- Wi-Fi (`wifi = on`) と同時に使える。Pi 400 で、両方を入れて起動し、ゲームパッドが使えることを確かめた。

## うまくいかないとき

設定メニューの Bluetooth のページの 2 行目と、ログの `bt:` の行を見る。

| 出るもの | 意味 |
|---|---|
| `Bluetooth is off (bluetooth=off)` | `pix68k.cfg` で on にしていない |
| `pix68k_bt=off in cmdline.txt` | `cmdline.txt` で止めている |
| `UART 0 is used by midi_out=uart` | 上の「同時に使えないことがある」 |
| `put BCM4345C5.hcd in /pix68k/bt/` | ファームウェアのファイルが無い |
| `the firmware file is damaged` | ファイルが途中で切れている。置き直す |
| `the chip does not answer`、`the chip stopped answering` | チップが応答しない。電源を入れ直す |
| `starting...` のまま | ファームウェアを読ませている (起動して数秒) |

`Find a pad` で見つからないときは、ゲームパッドがペアリングの状態になっているか (ライトバーが速く点滅) を確かめ、近づけてもう一度選ぶ。

つながると、ログに `Bluetooth: pad 1 is a DualSense` (または `DualShock 4`) と出る。パッドの種類は、つないだあとに届く全部入りのレポートの番号 (DualShock 4 は 0x11、DualSense は 0x31) で見分ける。

## しくみ

Bluetooth の処理は、外のライブラリを使わずに書いてある (`src/platform/bt_host.h` など。Bluetooth Classic の HID ホストだけで、BLE と音声は無い)。ペアリングは古い方式 (PIN は 0000) で行う。DualShock 4 は、新しい方式 (Secure Simple Pairing) では途中で進まなかった (原因は調べていない)。DualSense は古い方式でも通る。

Pi 3 Model B だけは、チップとの間に CTS / RTS の線が無い。Linux と同じく 921600bps でフロー制御なしで使う (ほかの機種は 3Mbps)。
Pi 3 系のチップは、ファームウェアを読ませるとどの個体も同じ既定のアドレスになる。有線の MAC アドレスから、起動のファームウェアと同じ式で
作った値 (Linux で見えるアドレスと同じになる) を書き込む。

Pi 5 の Bluetooth のチップは、40 ピンのヘッダの GPIO (RP1) ではなく、SoC の UART (16550 系) につながっている (`baremetal/bt_uart_2712.cpp`)。チップのアドレスは、起動のファームウェアが device tree に入れた値を書き込む。

Linux の上で同じ処理を動かして確かめる道具が `tools/bt_probe` にある (開発用)。
