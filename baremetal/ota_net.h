// Pi だけで更新する機能 (#438): Pi が、配っている場所 (GitHub の Releases) に HTTPS でつなぎ、最新の版を調べる。
// 新しければ取って SD カードに書く。設定メニューの「Check for update」「Update」と POST /update/check、/update/apply が使う。
// SD カードに書く部分
// は ota_update.h。PIX68K_OTA=0 でビルドすると入らない。
#pragma once

#include <circle/net/netsubsystem.h>
#include <circle/string.h>

#include "platform/ota_release.h"

#include "ota_update.h"

struct OtaCheckResult {
    char latest[platform::OTA_TAG_MAX] = {}; // 最新の版 (取れたとき)
    platform::OtaOrder order = platform::OtaOrder::Unknown; // 動いている版から見て、latest が新しいか
    bool written = false;                    // SD カードに書き終えた (再起動すれば新しい版になる)
    char version[65] = {};                   // 書いた版
    char error[200] = {};                    // 失敗の理由 (成功なら空)
};

// 呼ぶ側に頼むこと (どれもなくてよい)
struct OtaEnv {
    void* ctx;
    // 待つ前に呼ぶ (設定メニューから呼ぶと主ループが止まるので、deploy のときのウォッチドッグを延ばす)。1 回の待ちは 10 秒まで。
    // ただし TCP の接続だけは Circle が諦めるまで戻らない (下の説明)。その間は呼ばれないので、deploy で起動していて
    // 接続が 15 秒より長く止まると、ウォッチドッグで Pi がリセットされる
    void (*keepAlive)(void* ctx);
    // 大きい置き場 (zip、カーネル) を確保する前に、bytes を確保してよいかを聞く (Circle は足りないと止まるので、先に確かめる)
    bool (*canAllocate)(void* ctx, size_t bytes);
    // 進み具合。stage は "time"、"latest"、"sums"、"zip"、"unpack"、"check"、"write"、"verify"。total は分からなければ 0
    void (*progress)(void* ctx, const char* stage, unsigned long long done, unsigned long long total);
};

enum class OtaMode {
    CHECK,  // 最新の版を調べるだけ
    FETCH,  // その版の zip を取って確かめ、カーネルを取り出す (書かない)
    UPDATE, // 動いている版より新しければ、取り出したカーネルを SD カードに書き、次の再起動で使うようにする
};

// 動いている間は true (設定メニューのタスクと HTTP のタスクが重ならないように。置き場と SD カードを分け合っている)
bool OtaBusy();

// 最新の版を調べ、mode に応じて取り、書く。report があれば、かかった時間などを 名前=値 で 1 行ずつ足す。
// kernelName は zip の中の、この機種のカーネルの名前 (CHECK なら要らない)。write は UPDATE のときの書き方。
// unixTime は証明書の期限を確かめる時刻 (0 なら NTP に聞く。UPDATE では 0 だけ)。時刻が分からないか、このカーネルを作った
// 時刻より前なら、つながずに失敗する。終わるまで戻らない (ふつう数秒)。締め切りは CHECK で 30 秒、FETCH で 3 分、UPDATE で
// 5 分で、過ぎたら次の接続や受信をせずに失敗する。ただし Circle の TCP の接続 (CSocket::Connect()) は途中でやめられない:
// 相手が返事をせずに接続の要求を捨てるネットワーク (名前は引けるのに 443 番だけ通らない) では、Circle が送り直しを
// 諦めるまで約 3 分戻らない (設定メニューは別のタスクで動かすので、メニューは止まらない)。
// ほかで動いている間に呼ぶと、すぐ失敗する (busy)
bool OtaRun(CNetSubSystem* net, OtaMode mode, const char* kernelName, unsigned unixTime, const OtaWriteEnv* write,
            OtaCheckResult& result, CString* report, const OtaEnv* env = nullptr);

// SD カードに置いたカーネルのファイル (path。起動したドライブの中の絶対パス) で更新する (ネットワークを使わない。試験用)。
// ファイルの SHA-256 が sha256 (小文字の 16 進 64 桁) と違えば書かない。中の版の文字列を版の名前にする。
// 版の前後は見ない (頼んだ人が決める)。名前が .zip で終われば配布の zip とみなし、中の kernelName (platform::releaseKernelName())
// を取り出して使う (#444。sha256 は zip のもの)
bool OtaApplyFile(const char* path, const char* sha256, const char* kernelName, const OtaWriteEnv& write, OtaCheckResult& result,
                  CString* report, const OtaEnv* env = nullptr);
