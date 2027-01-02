// つながっている Wi-Fi の網のチャネルと帯域の幅を、AP が知らせている IE から読む (#796 の調査用)。
// HT Operation と VHT Operation の形は IEEE 802.11 (9.4.2.55、9.4.2.157)。分かるのは AP の幅で、この機械が使っている幅ではない。
#pragma once

#include <stdint.h>

namespace platform {

struct WifiChannel {
    int channel = 0;   // 主チャネルの番号 (0 は分からない)
    int freq = 0;      // その周波数 (MHz)
    int width = 0;     // 帯域の幅 (MHz。160 は 80+80 も含む。0 は分からない)
    int low = 0, high = 0; // 帯域の端 (MHz。80+80 は初めの 80MHz だけ)
};

inline int wifiChannelFreq(int channel) {
    if (channel == 14) return 2484;
    if (channel >= 1 && channel <= 13) return 2407 + channel * 5;
    return channel >= 32 && channel <= 177 ? 5000 + channel * 5 : 0;
}

// ht は HT Operation の初めの 2 バイト (なければ 0)、vht は VHT Operation の初めの 3 バイト (なければ nullptr)
inline WifiChannel wifiChannel(const uint8_t* ht, const uint8_t* vht) {
    WifiChannel c;
    c.freq = wifiChannelFreq(ht[0]);
    if (c.freq == 0) return c;
    c.channel = ht[0];
    int centre = c.freq;
    c.width = 20;
    const int side = ht[1] & 3; // 副チャネル: 1 は上、3 は下
    if ((ht[1] & 4) != 0 && (side == 1 || side == 3)) {
        c.width = 40;
        centre += side == 1 ? 10 : -10;
    }
    if (vht != nullptr && vht[0] != 0 && c.freq > 5000 && wifiChannelFreq(vht[1]) != 0) {
        const int apart = vht[2] > vht[1] ? vht[2] - vht[1] : vht[1] - vht[2];
        centre = wifiChannelFreq(vht[1]);
        c.width = 80;
        if (vht[0] == 2) c.width = 160; // 古い書き方。中心 0 が 160MHz の中心
        else if (vht[0] == 1 && vht[2] != 0 && apart == 8) c.width = 160, centre = wifiChannelFreq(vht[2]);
        else if (vht[0] == 3 || (vht[0] == 1 && vht[2] != 0 && apart > 16)) {
            c.width = 160;
            c.low = centre - 40, c.high = centre + 40;
            return c;
        }
    }
    c.low = centre - c.width / 2, c.high = centre + c.width / 2;
    return c;
}

} // namespace platform
