// Pi だけで更新する機能 (#438) の、SD カードに書く手順の決まり。ここでは書かない (書くのは baremetal/ota_update.cpp)。
//
// 新しいカーネルは、config.txt の kernel= が指していないほうの名前 (kernel8.img と pix68k8.img の組など。config_kernel.h) に書く。
// 切り替え方は 2 つ:
//
//   試してから切り替える (tryboot。確かめてある機種だけ)
//     1. 新しいカーネルを書く  2. /pix68k/update-pending.txt (この手順の途中だという記録) を書く
//     3. tryboot.txt (config.txt の kernel= だけを新しい名前にした写し) を書く
//     4. ファームウェアに tryboot を頼んで再起動する。次の 1 回だけ tryboot.txt で (新しいカーネルで) 起動する
//     5. 新しいカーネルが動いたら、そのカーネルが config.txt の kernel= を書き換え (config_kernel.h の 1 セクタの書き換え)、
//        update.txt を書き、tryboot.txt と update-pending.txt を消す
//     新しいカーネルが起動しなければ、電源を入れ直すと config.txt のまま前の版で起動し、前の版が 2 と 3 を消す。
//     config.txt は、新しいカーネルが自分で動いたあとにしか変わらない
//
//   すぐ切り替える (pix68kcli update --no-tryboot と同じ。tryboot を確かめていない機種)
//     1. 新しいカーネルを書く  2. update.txt を書く  3. config.txt の kernel= を書き換える  4. 再起動する
//     新しいカーネルが起動しなければ、SD カードを PC に入れて config.txt を戻す
//
// update.txt (前の版に戻すための記録。update_rollback.h、pix68kcli update --rollback が読む) は、config.txt を書き換えた
// あとにしか書かないので、試している途中の状態を、それらが読むことはない。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include "platform/config_kernel.h"
#include "platform/update_rollback.h"

namespace platform {

constexpr size_t OTA_PENDING_MAX = 1024;
// 途中だという記録のファイルの名前。カーネルの中にこの文字列があれば、そのカーネルは手順の 5 ができる (otaKernelCanFinishTrial())
#define PIX68K_OTA_PENDING_NAME "update-pending.txt"

struct OtaApplyPlan {
    char from[24] = {}, to[24] = {}; // config.txt の kernel= の今の値と、新しいカーネルを書く名前
    size_t offset = 0;               // config.txt の中の、値の位置
};

// 更新してよいか。よければ nullptr を返して plan に入れる。config は config.txt。
// あとで 1 セクタの書き換えができること (値がセクタをまたがない、など) も、ここで確かめる
inline const char* planOtaApply(const char* config, size_t n, const char* const* sections, unsigned raspi, OtaApplyPlan& plan) {
    if (sections == nullptr) return "not supported on this model";
    const ConfigKernel k = findConfigKernel(config, n, sections);
    if (k.error != nullptr) return k.error;
    OtaApplyPlan p;
    if (k.length >= sizeof p.from) return "config.txt: not a kernel name used for updates";
    memcpy(p.from, config + k.offset, k.length);
    const char* other = otherKernelName(raspi, p.from);
    if (other == nullptr) return "config.txt: not a kernel name used for updates";
    strcpy(p.to, other);
    if (const char* e = planKernelSwitch(config, n, sections, raspi, p.from, p.to, p.offset)) return e;
    plan = p;
    return nullptr;
}

// tryboot.txt の中身: config.txt の kernel= の値だけを plan.to にした写し (2 つの名前は長さが同じ)。out は n バイト
inline void otaTrybootText(const char* config, size_t n, const OtaApplyPlan& plan, char* out) {
    memcpy(out, config, n);
    memcpy(out + plan.offset, plan.to, strlen(plan.to));
}

// 途中だという記録 (/pix68k/update-pending.txt)
struct OtaPending {
    char from[24] = {}, to[24] = {};
    char fromVersion[65] = {}, fromCommit[41] = {}, fromSha256[65] = {}; // 前の版 (始めたときに動いていた版と、そのファイル)
    char toVersion[65] = {}, toCommit[41] = {}, toSha256[65] = {};       // 新しい版
};

namespace ota_apply_detail {
inline bool isHex64(const char* s) {
    if (strlen(s) != 64) return false;
    for (const char* c = s; *c; c++)
        if (!((*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'f'))) return false;
    return true;
}
// 「key=value\n」を足す。入らなければ false
inline bool line(char* out, size_t size, size_t& pos, const char* key, const char* value) {
    const size_t kn = strlen(key), vn = strlen(value);
    if (pos + kn + vn + 2 >= size) return false;
    memcpy(out + pos, key, kn);
    out[pos + kn] = '=';
    memcpy(out + pos + kn + 1, value, vn);
    out[pos + kn + 1 + vn] = '\n';
    pos += kn + vn + 2;
    out[pos] = 0;
    return true;
}
} // namespace ota_apply_detail

// out に書いた長さを返す (入らなければ 0)
inline size_t otaFormatPending(const OtaPending& p, char* out, size_t size) {
    using ota_apply_detail::line;
    size_t pos = 0;
    return line(out, size, pos, "from", p.from) && line(out, size, pos, "to", p.to) && line(out, size, pos, "from_version", p.fromVersion) &&
                   line(out, size, pos, "from_commit", p.fromCommit) && line(out, size, pos, "from_sha256", p.fromSha256) &&
                   line(out, size, pos, "to_version", p.toVersion) && line(out, size, pos, "to_commit", p.toCommit) &&
                   line(out, size, pos, "to_sha256", p.toSha256)
               ? pos
               : 0;
}

// 読めれば true。行が足りない、2 つある、値が正しくない (名前の組でない、SHA-256 の形でない) なら false
inline bool otaParsePending(const char* text, size_t n, unsigned raspi, OtaPending& out) {
    using rollback_detail::value;
    OtaPending p;
    if (n > OTA_PENDING_MAX || !value(text, n, "from", p.from, sizeof p.from) || !value(text, n, "to", p.to, sizeof p.to) ||
        !value(text, n, "from_version", p.fromVersion, sizeof p.fromVersion) ||
        !value(text, n, "from_commit", p.fromCommit, sizeof p.fromCommit) ||
        !value(text, n, "from_sha256", p.fromSha256, sizeof p.fromSha256) ||
        !value(text, n, "to_version", p.toVersion, sizeof p.toVersion) || !value(text, n, "to_commit", p.toCommit, sizeof p.toCommit) ||
        !value(text, n, "to_sha256", p.toSha256, sizeof p.toSha256))
        return false;
    const char* other = otherKernelName(raspi, p.from);
    if (other == nullptr || strcmp(other, p.to) != 0) return false;
    if (!ota_apply_detail::isHex64(p.fromSha256) || !ota_apply_detail::isHex64(p.toSha256)) return false;
    out = p;
    return true;
}

// update.txt の中身 (pix68kcli の update_apply.go が書くものと同じ行。update_rollback.h が読む)。入らなければ 0
inline size_t otaFormatUpdateTxt(const OtaPending& p, char* out, size_t size) {
    using ota_apply_detail::line;
    size_t pos = 0;
    return line(out, size, pos, "previous", p.from) && line(out, size, pos, "previous_version", p.fromVersion) &&
                   line(out, size, pos, "previous_commit", p.fromCommit) && line(out, size, pos, "previous_sha256", p.fromSha256) &&
                   line(out, size, pos, "current", p.to) && line(out, size, pos, "current_version", p.toVersion) &&
                   line(out, size, pos, "current_sha256", p.toSha256)
               ? pos
               : 0;
}

// 起動したときに、途中だという記録があったら何をするか
enum class OtaTrial {
    NONE,    // 記録がない
    SWITCH,  // 新しい版が動いていて、config.txt はまだ前の名前: config.txt を書き換えてから FINISH と同じ
    FINISH,  // 新しい版が動いていて、config.txt も新しい名前 (書き換えたあとで止まった): update.txt を書き、記録と tryboot.txt を消す
    FAILED,  // 前の版が動いている: 新しい版は起動しなかったか、再起動する前に止まった。記録と tryboot.txt を消す
    FOREIGN, // どちらでもない版が動いている (LAN から起動した、など) か、config.txt が読めない: 何もしない
};

// p は読めた記録 (なければ nullptr)。configKernel は config.txt の kernel= の値 (読めなければ nullptr)。
// version と commit は、今動いている版
inline OtaTrial otaResolveTrial(const OtaPending* p, const char* configKernel, const char* version, const char* commit) {
    if (p == nullptr) return OtaTrial::NONE;
    if (configKernel == nullptr) return OtaTrial::FOREIGN;
    const bool isNew = strcmp(version, p->toVersion) == 0 && strcmp(commit, p->toCommit) == 0;
    const bool isOld = strcmp(version, p->fromVersion) == 0 && strcmp(commit, p->fromCommit) == 0;
    if (isNew == isOld) return OtaTrial::FOREIGN; // どちらでもない (同じ版どうしの記録は作らない)
    if (isNew) return strcmp(configKernel, p->from) == 0 ? OtaTrial::SWITCH : strcmp(configKernel, p->to) == 0 ? OtaTrial::FINISH : OtaTrial::FOREIGN;
    return strcmp(configKernel, p->from) == 0 ? OtaTrial::FAILED : OtaTrial::FOREIGN;
}

// カーネル (n バイト) が、試したあとの切り替え (手順の 5) を知っているか。知らないカーネルを tryboot で起動すると、
// 動いても config.txt が切り替わらない
inline bool otaKernelCanFinishTrial(const uint8_t* kernel, size_t n) {
    static const char kMark[] = "/pix68k/" PIX68K_OTA_PENDING_NAME;
    const size_t m = sizeof kMark - 1;
    for (size_t i = 0; i + m <= n; i++)
        if (kernel[i] == '/' && memcmp(kernel + i, kMark, m) == 0) return true;
    return false;
}

} // namespace platform
