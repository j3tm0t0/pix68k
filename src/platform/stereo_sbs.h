// 立体視端子 (3D スコープ) を使うソフトの左右の目の絵を、1 枚に左右に並べる (Half Side by Side。pix68k.cfg の stereo=sbs、#541)。
// HDMI につないだ HMD (頭に付ける表示機) や 3D 対応のテレビを Side by Side の表示にして、立体に見る。
//
// 本体の立体視端子は、システムポート $E8E003 の bit0 が右目 (3D-R)、bit1 が左目 (3D-L) のシャッター。ソフトは
// 1 フレームごとに開く目を入れ替え、開いている目の絵を出す。ここでは、表示期間の終わりのビット
// (x68k::Renderer::frameStereo()) で、そのフレームがどちらの目の絵かを決める:
//   1 (bit0 だけ 1) なら左目、2 (bit1 だけ 1) なら右目の絵。0 と 3 は、ふつうの絵
// ビットの向きは、Inside X68000 の中で 2 か所の説明が食い違う。PDF 522 ページの本文と図は「1 でシャッターが開く」、
// PDF 360 ページの図は「11 で左右とも閉じる、01 で左だけ開く、00 で左右とも開く」(0 で開く)。ここでは 360 ページの
// ほうを採った。調べたソフトは、$01 を書いたフレームで 2 枚の背景のスクロールを右目用
// より左へずらす (近い背景は 8 ドット、遠い背景は 16 ドットほど)。$01 のフレームを左目に見せると、遠い背景ほど
// 右目の絵が右にずれて奥に見え、得点の行 (ずれなし) がいちばん手前になる。逆にすると、遠い背景のほうが手前に飛び出す。
// 実機のめがねでは確かめていないので、左右を入れ替える設定 (stereo_swap=on、setSwap()) も置いた。
// 表示期間の途中 (得点などの行の下のラスタ割り込みなど) で書くソフトがあるので、表示期間の
// 始まりではなく終わりの値を使う。垂直帰線期間に書くソフトでも、終わりの値はその表示期間の値になる。
//
// 並べるか (StereoSbs::update() が true を返す):
//   - 左目の絵と右目の絵が両方あるとき (大きさは同じ)。来た絵でその目の絵を置き換え、もう片方は前のフレームのものを使う
//     (フレームは飛ばさない。どちらの目も、2 フレームに 1 回新しくなる)
//   - 同じ目の絵が kHoldFrames 回を超えて続いたら、もう片方の絵を捨てる (ソフトがビットを 1 か 2 にしたまま、立体視を
//     やめたとき。捨てるまでは、もう片方の目に古い絵が残る)
//     そのあと反対の目のフレームが来ても、続いていた目の絵は使わない (交互に 2 フレーム来てから並べる)
//   - ふつうの絵が来たら、両方の絵を捨てる。画面の大きさが変わったときも捨てる。ステートを読んだときは、
//     出す側が reset() を呼ぶ
//   並べないフレームは、今までどおり 1 枚で出す
//
// 並べ方 (stereoSbsLayout()): HMD は、画面の左半分と右半分をそれぞれ横に 2 倍に伸ばして、片目ずつに見せる。
//   並べた絵は、表示の幅いっぱいに写す (写す側が video_scale=full と同じ枠にする)。左右の半分の中で、目の絵が同じ位置に
//   来るよう、[余白][左目][余白][余白][右目][余白] と並べる。余白は左右で同じ幅にする。
//   video_scale=full なら余白なし (伸ばしたあと、目の絵が表示いっぱいになる)。それ以外は、伸ばしたあとの目の絵が
//   4:3 になる余白を付ける (1920x1080 なら、片目の半分 960x1080 の中の 720x1080。幅 320 の画面なら並べた絵は 854)。
//   並べた絵が置ける幅 (maxW) に入らなければ、目の絵の横を 1/2、1/4 に縮める (隣の画素と平均する)。
//   置ける高さ (maxH) に入らなければ (720 ラインの表示に 1024 ラインの画面など)、目の絵の縦を 1/2、1/4 に縮める
//   (上下の行と平均する)。伸ばしたあとの目の絵の縦横比は余白で決まるので、縦を縮めても 4:3 のまま。
//
// 並べている間の画面の隅の表示と設定メニューは、左右の目の両方に描く (osd.h の osdStereoHalf()、osdMirror())。
//
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace platform {

// stereo= の値 (立体視端子の絵の出し方)。左右の目の入れ替えは、別の設定 stereo_swap= で決める
enum StereoMode : int { STEREO_OFF = 0, STEREO_SBS = 1 };

struct StereoLayout {
    int div = 0;    // 目の絵の横を何分の 1 にするか (1、2、4)。0 なら並べられない
    int eyeW = 0;   // 並べた絵の中の、片目の絵の幅
    int slotW = 0;  // 並べた絵の半分の幅 (余白を含む)
    int margin = 0; // 半分の中の、目の絵の左の余白
    int vdiv = 1;   // 目の絵の縦を何分の 1 にするか (1、2、4)
    int eyeH = 0;   // 並べた絵の中の、片目の絵の高さ (元の画面の高さ / vdiv)
    int top = 0;    // 目の絵の上の余白 (4:3 より縦に長い表示のとき)
    int height = 0; // 並べた絵の高さ (上下の余白を含む)
    int width() const { return slotW * 2; }
    bool ok() const { return div != 0; }
};

// w x h の画面 (片目の絵) を、sw x sh の表示に並べて出すときの並べ方。
// fill が true なら余白なし、false なら伸ばしたあとの目の絵を 4:3 にする。
// maxW、maxH は並べた絵の幅と高さの上限 (ベアメタル版は、バッファの幅と表示の幅の小さいほうと、バッファの行数と
// 表示の高さの小さいほう。表示より大きい絵は縮めて写せないため)。
// 4:3 より縦に長い表示で fill でなければ、横の余白の代わりに上下に余白を付ける。
// 並べた絵の高さ (上下の余白を含む) が maxH を超えるときは、縦を 1/2 か 1/4 に縮める。1/4 にしても余白まで入らなければ、
// 目の絵が入るいちばん小さい縮め方にして、余白は maxH に入るだけ付ける (入りきらない分は、絵が縦に伸びる)。
// 目の絵も入らなければ並べない。ホスト版は余白を付けさせず (stereoWindowLayout())、ウィンドウの中の置き方で上下を空ける
// (縦に長いウィンドウでは、バッファの行数が足りなくなるため)
inline StereoLayout stereoSbsLayout(int w, int h, int sw, int sh, bool fill, int maxW, int maxH) {
    StereoLayout l;
    if (w <= 0 || h <= 0 || sw <= 0 || sh <= 0 || maxH <= 0) return l;
    const bool tall = !fill && (int64_t)sw * 3 < (int64_t)sh * 4;
    // 高さ eh の目の絵に上下の余白を付けた高さ (伸ばしたあとの絵の高さが sw * 3 / 4 になるよう、sh * 4 / (sw * 3) 倍)
    auto padded = [&](int eh) -> int64_t {
        return tall ? ((int64_t)eh * 4 * sh + (int64_t)3 * sw / 2) / ((int64_t)3 * sw) : eh;
    };
    int vdiv = 1;
    while (vdiv < 4 && padded(h / vdiv) > maxH) vdiv *= 2;
    if (padded(h / vdiv) > maxH) {
        vdiv = 1;
        while (vdiv < 4 && h / vdiv > maxH) vdiv *= 2;
    }
    const int eyeH = h / vdiv;
    if (eyeH < 1 || eyeH > maxH) return l;
    for (int div = 1; div <= 4; div *= 2) {
        const int eyeW = w / div;
        if (eyeW < 1) break;
        int slotW = eyeW;
        if (!fill) {
            // 伸ばしたあとの半分は sw x sh。その中で 4:3 (幅 sh * 4 / 3) になる割合の逆数を掛ける
            const int64_t s = ((int64_t)eyeW * 3 * sw + (int64_t)2 * sh) / ((int64_t)4 * sh);
            if (s > eyeW) slotW = (int)s;
        }
        if (slotW * 2 > maxW) continue;
        l.div = div;
        l.eyeW = eyeW;
        l.slotW = slotW;
        l.margin = (slotW - eyeW) / 2;
        l.vdiv = vdiv;
        l.eyeH = l.height = eyeH;
        if (tall) {
            int64_t slotH = padded(eyeH);
            if (slotH > maxH) slotH = maxH;
            if (slotH > eyeH) {
                l.height = (int)slotH;
                l.top = (l.height - eyeH) / 2;
            }
        }
        return l;
    }
    return l;
}

// ベアメタル版で、並べた絵を表示の幅いっぱいに写せるか (crt_effect.h の videoFrameScale() が video_scale=full で
// 表示と同じ大きさの枠を返す条件)。写せない表示 (3840x2160 など、高さが maxFillH を超えるもの。枠が 1200 ラインまでなので、
// 幅いっぱいにならず、左右の目の位置がずれる) では並べない。gx、gy は pix68k_gpu_scale の倍率
inline bool stereoSbsDisplayOk(int sw, int sh, int maxLine, int gx, int gy, int maxFillH) {
    if (sw <= 0 || sh <= 0 || gx < 1 || gy < 1 || gx != gy) return false;
    return sw <= maxLine && sh <= maxFillH / gy;
}

// ホスト版のウィンドウ (ow x oh 画素) で、並べた絵を写す高さ。4:3 より縦に長いウィンドウで fill でなければ、
// 幅 * 3 / 4 にして上下を空ける (HMD が左右の半分を横に伸ばしたあとの絵が 4:3 になる)。ほかはウィンドウの高さ
inline int stereoWindowHeight(int ow, int oh, bool fill) {
    if (ow <= 0 || oh <= 0) return 0;
    const int sh = !fill && (int64_t)ow * 3 < (int64_t)oh * 4 ? ow * 3 / 4 : oh;
    return sh > 0 ? sh : 1;
}

// ホスト版のウィンドウ (ow x oh 画素) に出す並べ方。並べた絵には上下の余白を入れない (縦に長いウィンドウでは、
// SdlVideo::present() と stereoToWindow() が、高さ stereoWindowHeight() に写して上下を空ける)。そこで、表示を
// ow x stereoWindowHeight() とみなして並べる (4:3 より縦に長くないので、余白は左右にだけ付き、縦も縮めない)
inline StereoLayout stereoWindowLayout(int w, int h, int ow, int oh, bool fill, int maxW) {
    return stereoSbsLayout(w, h, ow, stereoWindowHeight(ow, oh, fill), fill, maxW, h);
}

// 並べた絵 (src、1 行 pitch 画素、w x h) を、ホスト版のウィンドウ (ow x oh 画素) に出ているとおりに dst (ow x oh 画素、
// 1 行 ow 画素) に書く。幅いっぱい、高さ stereoWindowHeight() で上下の真ん中に置き、上下の余白は黒。いちばん近い画素を取る
// (--screenshot を、画面と同じ縦横比にするため)
inline void stereoToWindow(const uint32_t* src, int pitch, int w, int h, uint32_t* dst, int ow, int oh, bool fill) {
    const int sh = stereoWindowHeight(ow, oh, fill);
    if (src == nullptr || dst == nullptr || w <= 0 || h <= 0 || sh <= 0) return;
    const int top = (oh - sh) / 2;
    for (int y = 0; y < oh; y++) {
        uint32_t* d = dst + (size_t)y * ow;
        if (y < top || y >= top + sh) {
            for (int x = 0; x < ow; x++) d[x] = 0xff000000u;
            continue;
        }
        const uint32_t* r = src + (size_t)((int64_t)(y - top) * h / sh) * pitch;
        for (int x = 0; x < ow; x++) d[x] = r[(int64_t)x * w / ow];
    }
}

class StereoSbs {
public:
    static constexpr int kHoldFrames = 8; // 同じ目の絵がこれを超えて続いたら、もう片方の絵を捨てる
    enum Eye : int { LEFT = 0, RIGHT = 1 };
    // シャッターのビット ($E8E003 の bit1-0) から、どちらの目の絵か。ふつうの絵なら -1 (ファイルの先頭の説明)
    static int eyeOf(unsigned shutter) { return (shutter & 3) == 1 ? LEFT : (shutter & 3) == 2 ? RIGHT : -1; }
    // 左右の目を入れ替えて並べる (stereo_swap=on)。update() を呼ぶコアが、最初の update() の前に呼ぶ
    void setSwap(bool on) { swap_ = on; }

    StereoSbs() {}
    StereoSbs(const StereoSbs&) = delete;
    StereoSbs& operator=(const StereoSbs&) = delete;

    // 左目と右目の絵を置くメモリ (それぞれ maxW * maxH 画素。呼ぶ側が取り、このオブジェクトより長く持つ) と、
    // 片目の絵の大きさの上限を渡す。メモリは呼ぶ側が取る (ホスト版の new は取れないと例外で終わり、ベアメタル版には
    // malloc() のヘッダがないので、取り方を呼ぶ側に任せる)。どちらかが nullptr なら false (並べない)
    bool init(uint32_t* left, uint32_t* right, int maxW, int maxH) {
        if (left == nullptr || right == nullptr || maxW <= 0 || maxH <= 0) return false;
        eye_[0] = left;
        eye_[1] = right;
        maxW_ = maxW;
        maxH_ = maxH;
        return true;
    }
    // skip は、このあと絵として使わないフレームの数。ステートを読んだあとは 1 にする (読んだ時点で表示期間の途中なら、
    // 最初に終わるフレームの上のほうには、読む前のラインが残っている)
    void reset(int skip = 0) {
        valid_[0] = valid_[1] = false;
        last_ = -1;
        run_ = 0;
        skip_ = skip;
    }
    // 描き終えた 1 フレーム (src、1 行 pitch 画素、w x h) と、表示期間の終わりのシャッターのビットを渡す。
    // true なら、このフレームは左右を並べて出す (compose())
    bool update(unsigned shutter, const uint32_t* src, int pitch, int w, int h) {
        int eye = eyeOf(shutter);
        if (eye >= 0 && swap_) eye ^= 1;
        if (skip_ > 0) {
            skip_--;
            return false;
        }
        if (eye < 0 || eye_[0] == nullptr || eye_[1] == nullptr || w <= 0 || h <= 0 || w > maxW_ || h > maxH_) {
            reset();
            return false;
        }
        if (w != w_ || h != h_) {
            valid_[0] = valid_[1] = false;
            w_ = w;
            h_ = h;
        }
        if (eye == last_) {
            run_++;
        } else {
            // 前の目が kHoldFrames 回を超えて続いたあとの入れ替えは、交互に出しているのではない (ビットを片方から
            // もう片方に 1 回変えただけかもしれない)。続いていた目の絵は古いものとして捨てる
            if (last_ >= 0 && run_ > kHoldFrames) valid_[last_] = false;
            run_ = 1;
        }
        last_ = eye;
        for (int y = 0; y < h; y++) memcpy(eye_[eye] + (size_t)y * w, src + (size_t)y * pitch, (size_t)w * 4);
        valid_[eye] = true;
        if (run_ > kHoldFrames) valid_[eye ^ 1] = false;
        return valid_[0] && valid_[1];
    }
    int width() const { return w_; }
    int height() const { return h_; }

    // update() が true を返したあとに呼ぶ。dst (1 行 pitch 画素) に、l.width() x l.height の並べた絵を書く。
    // l は、update() に渡した大きさで作ったもの。dst は update() に渡した src と同じでもよい (絵は写してある)
    void compose(uint32_t* dst, int pitch, const StereoLayout& l) const {
        composePair(eye_[0], eye_[1], w_, w_, h_, dst, pitch, l);
    }

    // 左目の絵 left と右目の絵 right (どちらも w x h、1 行 srcPitch 画素) を、dst に l の並べ方で並べる。
    // l は w x h で作ったもの。ホスト版は、設定メニューを重ねた絵を左右の両方に出すのに使う (left と right が同じ)
    static void composePair(const uint32_t* left, const uint32_t* right, int srcPitch, int w, int h, uint32_t* dst,
                            int pitch, const StereoLayout& l) {
        const uint32_t* const eye[2] = {left, right};
        if (left == nullptr || right == nullptr || !l.ok() || l.eyeW * l.div > w || l.vdiv < 1 || l.eyeH < 1 ||
            l.eyeH != h / l.vdiv || l.top < 0 || l.top + l.eyeH > l.height)
            return;
        const int pad = l.slotW - l.eyeW - l.margin; // 目の絵の右の余白
        for (int y = 0; y < l.height; y++) {
            if (y >= l.top && y < l.top + l.eyeH) continue;
            uint32_t* d = dst + (size_t)y * pitch;
            for (int i = 0; i < l.width(); i++) d[i] = kBlack;
        }
        for (int y = 0; y < l.eyeH; y++) {
            uint32_t* d = dst + (size_t)(y + l.top) * pitch;
            for (int e = 0; e < 2; e++) {
                for (int i = 0; i < l.margin; i++) *d++ = kBlack;
                squeeze(d, eye[e] + (size_t)y * l.vdiv * srcPitch, srcPitch, l.eyeW, l.div, l.vdiv);
                d += l.eyeW;
                for (int i = 0; i < pad; i++) *d++ = kBlack;
            }
        }
    }

private:
    static constexpr uint32_t kBlack = 0xff000000u; // 余白 (フレームバッファの枠の外と同じ、不透明の黒)
    // src から横 div 画素 x 縦 vdiv 行 (1 行 pitch 画素) ずつを平均して、n 画素を書く (どちらも 1 ならそのまま写す)
    static void squeeze(uint32_t* dst, const uint32_t* src, int pitch, int n, int div, int vdiv) {
        if (div == 1 && vdiv == 1) {
            memcpy(dst, src, (size_t)n * 4);
            return;
        }
        const uint32_t cnt = (uint32_t)(div * vdiv);
        for (int i = 0; i < n; i++) {
            uint32_t r = 0, g = 0, b = 0;
            for (int v = 0; v < vdiv; v++) {
                const uint32_t* s = src + (size_t)v * pitch + (size_t)i * div;
                for (int k = 0; k < div; k++) {
                    const uint32_t p = s[k];
                    r += p >> 16 & 0xff;
                    g += p >> 8 & 0xff;
                    b += p & 0xff;
                }
            }
            dst[i] = kBlack | (r / cnt) << 16 | (g / cnt) << 8 | (b / cnt);
        }
    }

    uint32_t* eye_[2] = {nullptr, nullptr}; // 左目、右目の絵 (1 行 w_ 画素。メモリは init() を呼んだ側のもの)
    bool valid_[2] = {false, false};
    bool swap_ = false;
    int maxW_ = 0, maxH_ = 0;
    int w_ = 0, h_ = 0;
    int last_ = -1; // 前のフレームの目
    int run_ = 0;   // 同じ目が続いた回数
    int skip_ = 0;  // 絵として使わないフレームの残りの数 (reset())
};

} // namespace platform
