// 設定メニューから再起動する前の手順 (Restart と、起動の組み合わせを替える Boot profile。#696)。
// 実際の読み書きは Ops に任せる (ベアメタル版は CKernel、試験は作り物)。
// ベアメタルでも使えるよう、例外、RTTI、STL、stdio は使わない (ヘッダだけ)。
#pragma once

#include "platform/menu.h"

namespace platform {

// ディスクと SRAM を書き戻す。どちらかを書けなければ 1 回は断り (false)、続けてもう一度同じ操作 (action) を選んだら、
// 書き戻さずに進む (SD カードに空きがないときに抜けられるように)。1 回目と違うものを書けなかったときは、まだ知らせて
// いないので、もう 1 回断る。again は断る文に出す、もう一度選ぶもの。
// 片方が失敗しても、もう片方は書いておく。Ops が持つもの: bool flushDisks()、bool flushSram() (書くものがなければ true)
template <class Ops>
bool flushForRestart(Ops& ops, MenuDiscardConfirm& discard, int action, const char* again, MenuText& msg) {
    enum : unsigned { DISKS = 1, SRAM = 2 };
    unsigned failed = 0;
    if (!ops.flushDisks()) failed |= DISKS;
    if (!ops.flushSram()) failed |= SRAM;
    if (failed == 0 || discard.confirmed(failed)) return true;
    msg.add("cannot save ").add(failed == DISKS ? "disks" : failed == SRAM ? "SRAM" : "disks+SRAM").add("; ").add(again).add(" again to discard");
    discard.arm(action, failed);
    return false;
}

enum class ProfileRestart { OK, NOT_FOUND, NOT_FLUSHED, SETTINGS_FAILED, CHOICE_FAILED };

// 組み合わせを替えて再起動する前の手順。どこで失敗しても、電源が切れても、設定を保存し終えるまでは次の起動の組み合わせが
// 変わらないよう、profile.sel を最後に書く (残りうるのは「設定は保存したが、切り替わっていない」だけ)。
// Ops が持つもの: bool exists() (選んだ組み合わせがある)、bool flush() (flushForRestart())、bool saveSettings()、
// bool choose() (profile.sel を書く)
template <class Ops> ProfileRestart prepareProfileRestart(Ops& ops) {
    if (!ops.exists()) return ProfileRestart::NOT_FOUND;
    if (!ops.flush()) return ProfileRestart::NOT_FLUSHED;
    if (!ops.saveSettings()) return ProfileRestart::SETTINGS_FAILED;
    if (!ops.choose()) return ProfileRestart::CHOICE_FAILED;
    return ProfileRestart::OK;
}

} // namespace platform
