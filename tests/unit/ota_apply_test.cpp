// platform/ota_apply.h (Pi だけで更新する機能 #438 の、SD カードに書く手順の決まり) のテスト
#include "platform/ota_apply.h"
#include "test_check.h"

#include <string>

using namespace platform;

namespace {
const char* const kPi4[] = {"pi4", nullptr};
const std::string kConfig = "arm_64bit=1\n[pi4]\nkernel=kernel8-rpi4.img\n[all]\n";
const std::string kShaA(64, 'a'), kShaB(64, 'b');

OtaPending pending() {
    OtaPending p;
    strcpy(p.from, "kernel8-rpi4.img");
    strcpy(p.to, "pix68k8-rpi4.img");
    strcpy(p.fromVersion, "v0.3.0");
    strcpy(p.fromCommit, "abc1234");
    strcpy(p.fromSha256, kShaA.c_str());
    strcpy(p.toVersion, "v0.3.1");
    strcpy(p.toCommit, "def5678");
    strcpy(p.toSha256, kShaB.c_str());
    return p;
}
OtaTrial resolve(const OtaPending& p, const char* config, const char* version, const char* commit) {
    return otaResolveTrial(&p, config, version, commit);
}
} // namespace

int main() {
    // 更新の計画: config.txt が指していないほうの名前に書く
    OtaApplyPlan plan;
    CHECK_EQ(planOtaApply(kConfig.data(), kConfig.size(), kPi4, 4, plan) == nullptr, true);
    CHECK_EQ(strcmp(plan.from, "kernel8-rpi4.img"), 0);
    CHECK_EQ(strcmp(plan.to, "pix68k8-rpi4.img"), 0);
    CHECK_EQ(kConfig.compare(plan.offset, 16, "kernel8-rpi4.img"), 0);
    // 前に更新していれば逆向き
    std::string other = kConfig;
    other.replace(plan.offset, 16, "pix68k8-rpi4.img");
    OtaApplyPlan back;
    CHECK_EQ(planOtaApply(other.data(), other.size(), kPi4, 4, back) == nullptr, true);
    CHECK_EQ(strcmp(back.to, "kernel8-rpi4.img"), 0);
    // 断るもの: 知らない機種、組にない名前、判断できない書き方、値がセクタをまたぐ
    CHECK_EQ(planOtaApply(kConfig.data(), kConfig.size(), nullptr, 4, plan) != nullptr, true);
    const std::string custom = "[pi4]\nkernel=mykernel.img\n";
    CHECK_EQ(planOtaApply(custom.data(), custom.size(), kPi4, 4, plan) != nullptr, true);
    const std::string cond = "[gpio4=1]\nkernel=kernel8-rpi4.img\n";
    CHECK_EQ(planOtaApply(cond.data(), cond.size(), kPi4, 4, plan) != nullptr, true);
    const std::string crossing = std::string(490, '#') + "\n[pi4]\nkernel=kernel8-rpi4.img\n";
    CHECK_EQ(planOtaApply(crossing.data(), crossing.size(), kPi4, 4, plan) != nullptr, true);
    CHECK_EQ(planOtaApply(kConfig.data(), kConfig.size(), kPi4, 3, plan) != nullptr, true); // Pi 3 の名前ではない

    // tryboot.txt: kernel= の値だけが違う
    CHECK_EQ(planOtaApply(kConfig.data(), kConfig.size(), kPi4, 4, plan) == nullptr, true);
    std::string tryboot(kConfig.size(), 0);
    otaTrybootText(kConfig.data(), kConfig.size(), plan, &tryboot[0]);
    CHECK_EQ(tryboot == other, true);
    CHECK_EQ(tryboot.size() == kConfig.size(), true);

    // 途中だという記録: 書いて読む
    const OtaPending p = pending();
    char text[OTA_PENDING_MAX];
    const size_t n = otaFormatPending(p, text, sizeof text);
    CHECK_EQ(n > 0, true);
    OtaPending q;
    CHECK_EQ(otaParsePending(text, n, 4, q), true);
    CHECK_EQ(strcmp(q.from, p.from) == 0 && strcmp(q.to, p.to) == 0 && strcmp(q.fromVersion, p.fromVersion) == 0 &&
                 strcmp(q.fromCommit, p.fromCommit) == 0 && strcmp(q.fromSha256, p.fromSha256) == 0 &&
                 strcmp(q.toVersion, p.toVersion) == 0 && strcmp(q.toCommit, p.toCommit) == 0 && strcmp(q.toSha256, p.toSha256) == 0,
             true);
    // 読めないもの: 途中で切れた、ほかの機種の名前、SHA-256 の形でない、同じ行が 2 つ
    const std::string full(text, n);
    char small[40];
    CHECK_EQ(otaFormatPending(p, small, sizeof small), 0u); // 入らない
    for (size_t cut = 0; cut < n; cut += 3) CHECK_EQ(otaParsePending(full.data(), cut, 4, q), false);
    CHECK_EQ(otaParsePending(full.data(), n, 3, q), false);
    std::string bad = full;
    bad.replace(bad.find(kShaB), 64, std::string(64, 'Z'));
    CHECK_EQ(otaParsePending(bad.data(), bad.size(), 4, q), false);
    const std::string twice = full + "to=pix68k8-rpi4.img\n";
    CHECK_EQ(otaParsePending(twice.data(), twice.size(), 4, q), false);
    std::string same = full;
    same.replace(same.find("to=pix68k8-rpi4.img"), 19, "to=kernel8-rpi4.img");
    CHECK_EQ(otaParsePending(same.data(), same.size(), 4, q), false);

    // update.txt: 前の版に戻す判定 (update_rollback.h) が読める
    char update[UPDATE_TXT_MAX];
    const size_t un = otaFormatUpdateTxt(p, update, sizeof update);
    CHECK_EQ(un > 0, true);
    RollbackPlan rb;
    CHECK_EQ(planRollback(other.data(), other.size(), update, un, kPi4, 4, "v0.3.1", "def5678", rb) == nullptr, true);
    CHECK_EQ(strcmp(rb.to, "kernel8-rpi4.img"), 0);
    CHECK_EQ(strcmp(rb.version, "v0.3.0"), 0);
    CHECK_EQ(kShaA == rb.sha256, true);
    // config.txt をまだ書き換えていない間は、戻す項目は出ない
    CHECK_EQ(planRollback(kConfig.data(), kConfig.size(), update, un, kPi4, 4, "v0.3.1", "def5678", rb) != nullptr, true);

    // 起動したときの判定
    CHECK_EQ(otaResolveTrial(nullptr, "kernel8-rpi4.img", "v0.3.1", "def5678") == OtaTrial::NONE, true);
    CHECK_EQ(resolve(p, "kernel8-rpi4.img", "v0.3.1", "def5678") == OtaTrial::SWITCH, true);  // 試しの起動で新しい版が動いた
    CHECK_EQ(resolve(p, "pix68k8-rpi4.img", "v0.3.1", "def5678") == OtaTrial::FINISH, true);  // 書き換えたあとで止まった
    CHECK_EQ(resolve(p, "kernel8-rpi4.img", "v0.3.0", "abc1234") == OtaTrial::FAILED, true);  // 新しい版は起動しなかった
    CHECK_EQ(resolve(p, "pix68k8-rpi4.img", "v0.3.0", "abc1234") == OtaTrial::FOREIGN, true); // ありえない組み合わせ
    CHECK_EQ(resolve(p, "kernel8-rpi4.img", "v0.2.9", "0000000") == OtaTrial::FOREIGN, true); // ほかの版 (LAN から起動した)
    CHECK_EQ(resolve(p, "kernel8-rpi4.img", "v0.3.1", "0000000") == OtaTrial::FOREIGN, true); // 同じ番号でコミットが違う
    CHECK_EQ(resolve(p, "mykernel.img", "v0.3.1", "def5678") == OtaTrial::FOREIGN, true);
    CHECK_EQ(resolve(p, nullptr, "v0.3.1", "def5678") == OtaTrial::FOREIGN, true);

    // カーネルが、試したあとの切り替えを知っているか
    const std::string knows = std::string(100, '\0') + "SD:/pix68k/update-pending.txt" + std::string(10, '\0');
    const std::string old = std::string(100, '\0') + "/pix68k/update.txt" + std::string(10, '\0');
    CHECK_EQ(otaKernelCanFinishTrial((const uint8_t*)knows.data(), knows.size()), true);
    CHECK_EQ(otaKernelCanFinishTrial((const uint8_t*)old.data(), old.size()), false);
    CHECK_EQ(otaKernelCanFinishTrial((const uint8_t*)knows.data(), 110), false);
    return finish();
}
