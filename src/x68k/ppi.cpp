#include "x68k/ppi.h"

namespace x68k {

// 速さごとの時間 (ns)。a、b、c と周期は「XE-1AP 資料」の表 (1/4 の c は、周期の 192 から逆算した 88。実測も 88)。
// start と lh は実測の値
const Ppi::Timing Ppi::kTiming[4] = {
    {71000, 12000, 4000, 12000, 50000, 0},
    {77000, 26000, 8000, 40000, 96000, 4000},
    {78000, 50000, 8000, 64000, 144000, 4000},
    {86000, 74000, 8000, 88000, 192000, 4000},
};

namespace {

// 8 番ピンの線の値。ポート C の上位が入力 (制御の bit3 = 1) のときは、線を引っ張っていないので 1 とする
bool reqLevel(uint8_t control, uint8_t portC, int port) {
    if (control & 0x08) return true;
    return (portC & (port == 0 ? 0x10 : 0x20)) != 0;
}

} // namespace

void Ppi::reset(uint64_t now) {
    // 本体のリセットではスティックの電源は切れないので、速さは残す。8 番ピンは 1 に戻る。転送の途中なら、そのまま最後まで出す
    for (int port = 0; port < 2; port++)
        if (device_[port] == CYBER) sampleReq(stick_[port], reqLevel(control_, portC_, port), now);
    portC_ = 0;
    control_ = 0x9b;
}

void Ppi::powerOn() {
    for (int port = 0; port < 2; port++) {
        md_[port] = MdCounter();
        stick_[port] = Stick();
        transfers_[port] = 0;
    }
}

void Ppi::setDevice(int port, Device d) {
    if (port < 0 || port > 1) return;
    device_[port] = (uint8_t)d;
    md_[port] = MdCounter();
    stick_[port] = Stick();
    transfers_[port] = 0;
}

void Ppi::setAnalog(int port, const Analog& a) {
    if (port < 0 || port > 1) return;
    analog_[port] = a;
    analog_[port].buttons &= BTN_MASK;
}

uint8_t Ppi::nibble(const Analog& a, int n) {
    const uint16_t b = a.buttons;
    auto bit = [b](uint16_t m, uint8_t v) -> uint8_t { return (b & m) ? 0 : v; }; // 押すと 0
    switch (n) {
    case 0: return (uint8_t)(bit(BTN_A | BTN_A2, 8) | bit(BTN_B | BTN_B2, 4) | bit(BTN_C, 2) | bit(BTN_D, 1));
    case 1: return (uint8_t)(bit(BTN_E1, 8) | bit(BTN_E2, 4) | bit(BTN_START, 2) | bit(BTN_SELECT, 1));
    case 2: case 3: case 4: case 5: return (uint8_t)(a.ch[n - 2] >> 4);
    case 6: case 7: case 8: case 9: return (uint8_t)(a.ch[n - 6] & 0x0f);
    case 10: return (uint8_t)(bit(BTN_A, 8) | bit(BTN_B, 4) | bit(BTN_A2, 2) | bit(BTN_B2, 1));
    default: return 0x0f;
    }
}

uint64_t Ppi::toNs(uint64_t cycles) const {
    // 1 秒を超える長さは区別しなくてよい (転送は 2 ミリ秒もかからない)。掛け算があふれないよう、先に切る
    if (cycles >= cpuHz_) return 1000000000ull;
    return cycles * 1000000000ull / cpuHz_;
}

// 速さを選ぶために REQ を見る。2、4、6、8 個目の ACK の立ち下がりの REQ_SAMPLE_NS あとに見て、最初に 1 だったのが
// 何回目かを覚える (1 回目なら最高速)。now までに過ぎた分を、その間の REQ の値 level で調べる
// (REQ が変わる直前と、次の転送を始める直前に呼ぶ)
void Ppi::sampleReq(Stick& st, bool level, uint64_t now) {
    if (!st.busy || now < st.fall) return;
    const Timing& t = kTiming[st.speed & 3];
    const uint64_t ns = toNs(now - st.fall);
    while (st.sampled < 4) {
        const uint64_t at = (uint64_t)t.start + (uint64_t)st.sampled * t.cycle + t.a + t.b + REQ_SAMPLE_NS;
        if (at > ns) break;
        if (level && st.picked == PICK_NONE) st.picked = st.sampled;
        st.sampled++;
    }
}

// 8 番ピンが変わった (level は変わったあとの値)
void Ppi::reqEdge(int port, bool level, uint64_t now) {
    Stick& st = stick_[port];
    sampleReq(st, !level, now);
    if (level) return;
    if (st.busy) {
        const Timing& t = kTiming[st.speed & 3];
        // 最後 (12 個目) の ACK が 1 に戻り、L/H も 0 に戻ったら、線は何もしていないときと同じになる (stickPins())。
        // そこからは次の要求を受ける (それを見てすぐ REQ を下げる読み方を、取りこぼさないように)
        const uint64_t end = (uint64_t)t.start + 5ull * t.cycle + t.a + t.b + t.c + LH_HOLD_NS;
        // 転送の途中: 新しい転送にはしない
        if (now >= st.fall && toNs(now - st.fall) < end) return;
        // 終わった転送で選んだ速さを、次の転送から使う。どこでも 0 だったら変えない。いまより遅くはならない
        if (st.picked != PICK_NONE && st.picked < st.speed) st.speed = st.picked;
    }
    st.fall = now;
    st.sampled = 0;
    st.picked = PICK_NONE;
    st.busy = 1;
    st.latched = analog_[port];
    transfers_[port]++;
}

// サイバースティックの線 (bit0-3 データ、bit5 L/H、bit6 ACK。ほかのビットは 1)
uint8_t Ppi::stickPins(int port, uint64_t now) {
    const uint8_t idle = 0xdf; // ACK = 1、L/H = 0、データ = 1111
    const Stick& st = stick_[port];
    if (!st.busy || now < st.fall) return idle;
    const Timing& t = kTiming[st.speed & 3];
    const uint64_t ns = toNs(now - st.fall);
    if (ns + DATA_SETUP_NS < t.start) return idle;
    if (ns < t.start) return (uint8_t)(0xd0 | nibble(st.latched, 0)); // 最初のデータは ACK の前に出ている
    const uint64_t rel = ns - t.start;
    const uint64_t k = rel / t.cycle;
    if (k >= 6) return idle;
    const uint32_t x = (uint32_t)(rel % t.cycle);
    const int n = (int)k * 2;
    const uint32_t ab = t.a + t.b, abc = ab + t.c;
    bool ack = true, lh = false;
    int data = n;
    if (x < t.a) {
        ack = false;
    } else if (x < ab) {
        // ACK が 1 に戻り、lh ns あとに L/H が 1 になって 2 個目のデータに変わる
        if (x - t.a >= t.lh) lh = true, data = n + 1;
    } else if (x < abc) {
        ack = false, lh = true, data = n + 1;
    } else {
        // ACK が 1 に戻り、4 マイクロ秒ほどで L/H が 0 に戻る。次のデータは ACK の DATA_SETUP_NS 前に出る
        const uint32_t y = x - abc;
        lh = y < LH_HOLD_NS;
        data = n + 1;
        if (x + DATA_SETUP_NS >= t.cycle) data = n + 2;
    }
    uint8_t v = (uint8_t)(0x90 | (data < NIBBLES ? nibble(st.latched, data) : 0x0f));
    if (lh) v |= 0x20;
    if (ack) v |= 0x40;
    return v;
}

uint8_t Ppi::portValue(uint8_t bits) {
    uint8_t v = 0xff;
    v &= (uint8_t)~(bits & 0x0f);           // 上下左右 → bit0-3
    if (bits & JOY_A) v &= (uint8_t)~0x20;  // トリガ A → bit5
    if (bits & JOY_B) v &= (uint8_t)~0x40;  // トリガ B → bit6
    return v;
}

uint8_t Ppi::capcomPins(uint16_t bits, bool pin8) {
    if (!pin8) return portValue((uint8_t)(bits & 0x3f));
    uint8_t v = 0xff;
    if (bits & JOY_R) v &= (uint8_t)~0x01;
    if (bits & JOY_Y) v &= (uint8_t)~0x02;
    if (bits & JOY_X) v &= (uint8_t)~0x04;
    if (bits & JOY_SELECT) v &= (uint8_t)~0x08;
    if (bits & JOY_L) v &= (uint8_t)~0x20;
    if (bits & JOY_START) v &= (uint8_t)~0x40;
    return v;
}

// ゲームパッドのボタンは位置で割り当てる: 下の段の左から A、B、C = 下、右、R、上の段の左から X、Y、Z = 左、上、L
uint8_t Ppi::megaDrivePins(uint16_t bits, bool pin8, int rises) {
    uint8_t v = 0xff;
    if (pin8) {
        if (bits & JOY_A) v &= (uint8_t)~0x20; // B
        if (bits & JOY_R) v &= (uint8_t)~0x40; // C
        if (rises == 3) {
            if (bits & JOY_L) v &= (uint8_t)~0x01;      // Z
            if (bits & JOY_X) v &= (uint8_t)~0x02;      // Y
            if (bits & JOY_Y) v &= (uint8_t)~0x04;      // X
            if (bits & JOY_SELECT) v &= (uint8_t)~0x08; // MODE
        } else {
            v &= (uint8_t)~(bits & 0x0f);
        }
        return v;
    }
    if (bits & JOY_B) v &= (uint8_t)~0x20; // A
    if (bits & JOY_START) v &= (uint8_t)~0x40;
    if (rises == 2) v &= 0xf0;
    else if (rises != 3) v &= (uint8_t)~(0x0c | (bits & 0x03));
    return v;
}

// 最初に上がってから MD_WINDOW_NS たっていれば、数え始めに戻す。今より後の時刻が入っていれば (壊れたステートなど)、それも戻す
void Ppi::expireMd(MdCounter& c, uint64_t now) const {
    if (c.rises && (now < c.first || toNs(now - c.first) >= MD_WINDOW_NS)) c = MdCounter();
}

uint8_t Ppi::pins(int port, uint64_t now) {
    const uint16_t bits = (uint16_t)(joyHigh_[port] << 8 | joy_[port]);
    switch (device_[port]) {
    case CYBER: return stickPins(port, now);
    case CAPCOM: return capcomPins(bits, reqLevel(control_, portC_, port));
    case MEGADRIVE:
        expireMd(md_[port], now);
        return megaDrivePins(bits, reqLevel(control_, portC_, port), md_[port].rises);
    default: return portValue((uint8_t)(bits & 0x3f));
    }
}

void Ppi::setJoystick(int port, uint16_t bits) {
    if (port < 0 || port > 1) return;
    // 上と下、左と右を同時に押すことはできない (ゲームが混乱する) ので、両方なら両方離したことにする
    if ((bits & (JOY_UP | JOY_DOWN)) == (JOY_UP | JOY_DOWN)) bits &= (uint16_t)~(JOY_UP | JOY_DOWN);
    if ((bits & (JOY_LEFT | JOY_RIGHT)) == (JOY_LEFT | JOY_RIGHT)) bits &= (uint16_t)~(JOY_LEFT | JOY_RIGHT);
    bits &= JOY_MASK;
    joy_[port] = (uint8_t)bits;
    joyHigh_[port] = (uint8_t)(bits >> 8);
}

uint8_t Ppi::read(uint32_t offset, uint64_t now) {
    switch (offset & 7) {
    case 1: {
        uint8_t v = pins(0, now);
        // ポート C の bit6 / bit7 でジョイスティック 1 のトリガ A / B の線を L にできる
        v &= (uint8_t)~((portC_ >> 1) & 0x60);
        return v;
    }
    case 3: return pins(1, now);
    case 5: return portC_;
    default: return 0xff;
    }
}

void Ppi::write(uint32_t offset, uint8_t v, uint64_t now) {
    const uint8_t oldC = portC_, oldCtl = control_;
    switch (offset & 7) {
    case 5:
        portC_ = v;
        break;
    case 7:
        if (v & 0x80) {
            // モードの設定: 出力のラッチは 0 になる
            control_ = v;
            portC_ = 0;
        } else {
            int b = (v >> 1) & 7;
            if (v & 1) portC_ |= (uint8_t)(1u << b);
            else portC_ &= (uint8_t)~(1u << b);
        }
        break;
    default: // ポート A / B は入力なので、書いても何も起きない
        break;
    }
    for (int port = 0; port < 2; port++) {
        if (device_[port] != CYBER && device_[port] != MEGADRIVE) continue;
        const bool was = reqLevel(oldCtl, oldC, port), is = reqLevel(control_, portC_, port);
        if (was == is) continue;
        if (device_[port] == CYBER) {
            reqEdge(port, is, now);
            continue;
        }
        MdCounter& c = md_[port];
        expireMd(c, now);
        if (!is) continue;
        if (c.rises == 0) c.first = now;
        if (c.rises < MD_RISES_MAX) c.rises++;
    }
}

} // namespace x68k
