// Pi だけで更新する機能 (#438) の、SD カードに書く部分。手順の決まりは platform/ota_apply.h。
// どの関数も、呼んだタスクの中で FatFs を使う (設定メニューの更新のタスクか、HTTP のタスク)。同時に 2 つは動かさない
// (呼ぶ側が OtaBusy() で守る。ota_net.h)。
#pragma once

#include <circle/types.h>

#include "config_switch.h"
#include "platform/ota_apply.h"

// 作業用の場所の大きさ (config.txt、書き換えの作業、ファイルを読む単位)
constexpr unsigned OTA_UPDATE_BUF = platform::CONFIG_TXT_MAX + CONFIG_SWITCH_BUF + 32 * 1024 + 256;

struct OtaWriteEnv {
    const char* drive;            // 起動したドライブ ("SD:" のときだけ書く)
    const char* const* sections;  // この機種に当てはまる config.txt の見出し
    const char* version;          // 動いている版とコミット
    const char* commit;
    bool tryboot;                 // 試してから切り替える (false なら、すぐ config.txt を書き換える)
    u8* buf;                      // OTA_UPDATE_BUF バイト
    void* ctx;
    void (*progress)(void* ctx, const char* stage, unsigned long long done, unsigned long long total); // なくてもよい
};

// 確かめ終えたカーネル (kernel、size バイト。中の版は version、コミットは commit) を SD カードに書き、次の再起動で使うようにする。
//   env.tryboot なら: カーネル、update-pending.txt、tryboot.txt を書く。再起動は呼ぶ側 (tryboot を頼んでから)
//   でなければ: カーネル、update.txt を書き、config.txt の kernel= を書き換える。再起動は呼ぶ側
// 成功なら nullptr。失敗なら理由 (env.buf の中か定数。"ERROR:" のあるものは config.txt が変わったか分からない)。
// 失敗したときは、書きかけの記録 (update-pending.txt、tryboot.txt) を消す
const char* OtaWriteUpdate(const OtaWriteEnv& env, const u8* kernel, unsigned size, const char* version, const char* commit);

// 起動したときに、試している途中の記録を見る (platform::otaResolveTrial())。pending には読めた記録を入れる
platform::OtaTrial OtaReadTrial(const OtaWriteEnv& env, platform::OtaPending& pending);
// 新しい版が動いた (SWITCH か FINISH): config.txt を書き換え (SWITCH のとき)、update.txt を書き、記録と tryboot.txt を消す。
// 成功なら nullptr
const char* OtaFinishTrial(const OtaWriteEnv& env, const platform::OtaPending& pending, platform::OtaTrial state);
// 記録と tryboot.txt を消す (新しい版が起動しなかったとき、tryboot を頼めなかったとき)
void OtaDropTrial(const OtaWriteEnv& env);
// 記録があるときだけ OtaDropTrial() と同じことをする (再起動を断られて、試すはずだった更新をやめるとき)。消したら true
bool OtaDropTrialIfPending(const OtaWriteEnv& env);
