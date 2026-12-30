// 内蔵の Bluetooth でゲームパッドをつなぐ (#525)。bt_pads.h を参照
#include "bt_pads.h"

#include <circle/string.h>
#include <circle/synchronize.h>
#include <circle/timer.h>
#include <circle/util.h>
#include <fatfs/ff.h>

#include "platform/bt_keys.h"

static const char FromBt[] = "bt";

// 増えていく時刻 (ミリ秒)。32 ビットのマイクロ秒の時計は 71 分で 0 に戻るので、64 ビットのほうから作る
static u32 NowMs() { return (u32)(CTimer::GetClockTicks64() / 1000); }

CBtPads::CBtPads(CInterruptSystem* interrupt, CLogger* logger)
    : m_pInterrupt(interrupt), m_pLogger(logger), m_Setup(*this), m_Host(*this, *this) {}

bool CBtPads::Start(const char* bootDrive) {
    if (m_State != State::OFF && m_State != State::FAILED) return true;
    m_BootDrive = bootDrive != nullptr ? bootDrive : "";
    LoadKeys();
    if (m_Ring == nullptr) m_Ring = new u8[RX_RING];
    if (m_Ring == nullptr) {
        Fail("out of memory");
        return false;
    }
    RingTailStore(RingHeadLoad());
    m_Parser.reset();
    m_Restarts = 0;
    if (!HwOpen()) {
        m_pLogger->Write(FromBt, LogWarning, "Bluetooth: not supported on this model yet");
        Fail("not supported on this model");
        return false;
    }
    m_Since = NowMs();
    m_State = State::POWER;
    m_Why = "";
    m_WhyText = "";
    m_RestartPending = false;
    m_FlushWanted = false;
    return true;
}

bool CBtPads::btSend(uint8_t type, const uint8_t* data, size_t size) { return HwWrite(&type, 1) && HwWrite(data, size); }

void CBtPads::btSetBaud(uint32_t baud) {
    HwSetBaud(baud);
    // 速さを変える前に受けていたものは、もう読めない (違う速さのバイト列)。捨てて、パケットの区切りを最初からにする。
    // Service() が受けたものをパーサーに渡している途中から呼ばれたときは、読む位置を Service() に進めさせる。
    // そうでなければ (時間切れの処理から呼ばれたとき)、ここで捨てる。あとに回すと、次に来る答えまで捨ててしまう
    if (m_InFeed) {
        m_FlushWanted = true;
    } else {
        RingTailStore(RingHeadLoad());
        m_Parser.reset();
    }
    m_pLogger->Write(FromBt, LogNotice, "Bluetooth: UART at %u bps", (unsigned)baud);
}

void CBtPads::btReady(const platform::BtAddr& local) {
    char text[18];
    local.format(text);
    m_State = State::READY;
    m_ReadyAt = NowMs();
    m_Restarts = 0; // やり直しの回数は、続けて失敗したときだけ数える
    m_pLogger->Write(FromBt, LogNotice, "Bluetooth: ready, address %s", text);
    if (m_PairWanted) StartPairing(m_PairMaxRounds);
}

// ---- 登録済みのパッドの鍵 ----

static const char kKeyFile[] = "/pix68k/bt_keys.txt";

int CBtPads::FindKey(const platform::BtAddr& addr) const {
    for (int i = 0; i < MAX_KEYS; i++)
        if (m_Keys[i].used && m_Keys[i].addr == addr) return i;
    return -1;
}

static const char kKeyFileNew[] = "/pix68k/bt_keys.new";

void CBtPads::LoadKeys() {
    for (Key& k : m_Keys) k.used = false;
    m_KeysUnreadable = false;
    CString path, fresh;
    path.Format("%s%s", m_BootDrive, kKeyFile);
    fresh.Format("%s%s", m_BootDrive, kKeyFileNew);
    FIL f;
    FRESULT r = f_open(&f, path, FA_READ | FA_OPEN_EXISTING);
    if (r == FR_NO_FILE) {
        // 書き換えの途中 (古いファイルを消して、新しいファイルの名前を変える前) で止まっていたら、新しいほうを使う。
        // 名前を直せなくても、中身は読む
        r = f_rename(fresh, path) == FR_OK ? f_open(&f, path, FA_READ | FA_OPEN_EXISTING) : f_open(&f, fresh, FA_READ | FA_OPEN_EXISTING);
    }
    if (r == FR_NO_FILE || r == FR_NO_PATH) return; // まだ 1 台も登録していない
    if (r != FR_OK) {
        m_KeysUnreadable = true;
        m_pLogger->Write(FromBt, LogWarning, "Bluetooth: cannot read %s (error %d); the paired pads are not changed", (const char*)path, (int)r);
        return;
    }
    char line[96];
    int count = 0;
    while (count < MAX_KEYS && f_gets(line, sizeof line, &f) != nullptr) {
        Key k;
        if (!platform::btKeyParseLine(line, k.addr, k.key, k.type)) continue; // 形の合わない行は読み飛ばす
        k.used = true;
        const int old = FindKey(k.addr);
        m_Keys[old >= 0 ? old : count++] = k; // 同じアドレスの行は、後の行が勝つ
    }
    if (f_error(&f)) { // 途中までしか読めていない。このまま書き戻すと、読めなかった分の登録が消える
        m_KeysUnreadable = true;
        m_pLogger->Write(FromBt, LogWarning, "Bluetooth: cannot read all of %s; the paired pads are not changed", (const char*)path);
    }
    f_close(&f);
    m_pLogger->Write(FromBt, LogNotice, "Bluetooth: %d paired pad(s) in %s", count, (const char*)path);
}

// 登録を書く。新しいファイルを最後まで書いてから、古いファイルと入れ替える (途中で止まっても、どちらかは残る)
bool CBtPads::SaveKeys() {
    if (!m_IoAllowed) { // 今は書けない。次に書けるときに Service() が書く
        m_KeysDirty = true;
        return true;
    }
    m_KeysDirty = false;
    CString path, fresh;
    path.Format("%s%s", m_BootDrive, kKeyFile);
    fresh.Format("%s%s", m_BootDrive, kKeyFileNew);
    if (m_KeysUnreadable) {
        m_pLogger->Write(FromBt, LogWarning, "Bluetooth: %s was not readable; not writing it", (const char*)path);
        return false;
    }
    // 前の書き換えが、古いファイルを消したあと名前を変えられずに終わっていたら、先にそれを済ませる。済ませられなければ、
    // 1 つだけ残っている写しを書きつぶさない
    FILINFO info;
    if (f_stat(path, &info) == FR_NO_FILE && f_stat(fresh, &info) == FR_OK && f_rename(fresh, path) != FR_OK) {
        m_pLogger->Write(FromBt, LogWarning, "Bluetooth: cannot rename %s; not writing", (const char*)fresh);
        return false;
    }
    FIL f;
    bool ok = f_open(&f, fresh, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK;
    if (ok) {
        for (const Key& k : m_Keys) {
            if (!k.used) continue;
            char line[platform::BT_KEY_LINE_MAX];
            const size_t len = platform::btKeyFormatLine(line, k.addr, k.key, k.type);
            UINT wrote = 0;
            if (f_write(&f, line, (UINT)len, &wrote) != FR_OK || wrote != len) ok = false;
        }
        if (f_close(&f) != FR_OK) ok = false;
    }
    if (!ok) {
        f_unlink(fresh);
        m_pLogger->Write(FromBt, LogWarning, "Bluetooth: cannot write %s", (const char*)path);
        return false;
    }
    const FRESULT r = f_unlink(path);
    if (r != FR_OK && r != FR_NO_FILE) { // 古いファイルが残っている。新しいほうは捨てる
        f_unlink(fresh);
        m_pLogger->Write(FromBt, LogWarning, "Bluetooth: cannot replace %s", (const char*)path);
        return false;
    }
    // ここからは、新しい中身が残る (名前を変えられなくても、次の起動か次の書き換えで bt_keys.new から直す)
    if (f_rename(fresh, path) != FR_OK) m_pLogger->Write(FromBt, LogWarning, "Bluetooth: cannot rename %s yet", (const char*)fresh);
    return true;
}

bool CBtPads::btAcceptConnection(const platform::BtAddr& addr, uint32_t cod) {
    const bool known = FindKey(addr) >= 0;
    char text[18];
    addr.format(text);
    m_pLogger->Write(FromBt, LogNotice, "Bluetooth: connection from %s (class %06x): %s", text, (unsigned)cod,
                     known ? "paired" : "not paired; refused");
    return known;
}

bool CBtPads::btLoadLinkKey(const platform::BtAddr& addr, uint8_t* key) {
    const int i = FindKey(addr);
    if (i < 0) return false;
    memcpy(key, m_Keys[i].key, 16);
    return true;
}

void CBtPads::btStoreLinkKey(const platform::BtAddr& addr, const uint8_t* key, uint8_t keyType) {
    int i = FindKey(addr);
    if (i < 0)
        for (int n = 0; n < MAX_KEYS && i < 0; n++)
            if (!m_Keys[n].used) i = n;
    if (i < 0) { // 空きが無ければ、順に書きつぶす。いまつながっているパッドの登録は残す
        for (int n = 0; n < MAX_KEYS && i < 0; n++) {
            const int c = (m_NextKey + n) % MAX_KEYS;
            if (m_Host.linkOf(m_Keys[c].addr) < 0) i = c;
        }
        if (i < 0) i = m_NextKey;
        m_NextKey = (i + 1) % MAX_KEYS;
    }
    m_Keys[i].used = true;
    m_Keys[i].addr = addr;
    memcpy(m_Keys[i].key, key, 16);
    m_Keys[i].type = keyType;
    char text[18];
    addr.format(text);
    if (SaveKeys())
        m_pLogger->Write(FromBt, LogNotice, "Bluetooth: paired with %s", text);
    else
        m_pLogger->Write(FromBt, LogWarning, "Bluetooth: paired with %s, but the pad must be paired again after a restart", text);
}

void CBtPads::btForgetLinkKey(const platform::BtAddr& addr) {
    const int i = FindKey(addr);
    if (i < 0) return;
    m_Keys[i].used = false;
    SaveKeys();
    char text[18];
    addr.format(text);
    m_pLogger->Write(FromBt, LogNotice, "Bluetooth: %s is no longer paired (its key did not match)", text);
}

// ---- 探して登録する ----

void CBtPads::StartPairing(int rounds) {
    m_PairMaxRounds = rounds > 0 ? rounds : 6;
    if (m_Pairing) return;
    if (m_State != State::READY) { // READY になったら始める
        m_PairWanted = true;
        return;
    }
    m_PairWanted = false;
    m_PairStopping = false;
    m_HaveTarget = false;
    m_PairLink = -1;
    m_PairRounds = 0;
    if (!m_Host.startInquiry(8)) {
        m_pLogger->Write(FromBt, LogWarning, "Bluetooth: cannot search now");
        return;
    }
    m_Pairing = true;
    m_pLogger->Write(FromBt, LogNotice, "Bluetooth: searching for a pad (DualShock 4: hold PS + SHARE until the light bar flashes)");
}

void CBtPads::StopPairing() {
    if (!m_Pairing) {
        m_PairWanted = false;
        return;
    }
    if (m_PairLink >= 0) return; // つなぎ始めている
    m_PairRounds = m_PairMaxRounds; // 今の探索が終わったら、次を始めない
    m_HaveTarget = false;
    m_PairStopping = true;
    m_Host.cancelInquiry();
}

bool CBtPads::GetPairedPad(int index, platform::BtAddr& addr, int& link) const {
    for (const Key& k : m_Keys) {
        if (!k.used || index-- != 0) continue;
        addr = k.addr;
        link = -1;
        for (int i = 0; i < platform::BtHost::MAX_LINKS; i++)
            if (m_LinkUp[i] && m_LinkAddr[i] == addr) link = i;
        return true;
    }
    return false;
}

bool CBtPads::Forget(const platform::BtAddr& addr) {
    const int i = FindKey(addr);
    if (i < 0) return false;
    const Key old = m_Keys[i];
    m_Keys[i].used = false;
    if (!SaveKeys()) { // 書けなければ、消したことにしない (再起動すると元に戻ってしまう)
        m_Keys[i] = old;
        return false;
    }
    // つながっている途中のものも含めて切る
    if (m_State == State::READY) { // チップとのやりとりをやり直している間は、リンクはもう無い
        const int link = m_Host.linkOf(addr);
        m_Host.touch(NowMs()); // ファイルを書くのに時間がかかっても、切断の完了を待つ時間は今から数える
        if (link >= 0) m_Host.disconnect(link);
    }
    char text[18];
    addr.format(text);
    m_pLogger->Write(FromBt, LogNotice, "Bluetooth: %s removed from the paired pads", text);
    return true;
}

void CBtPads::btInquiryResult(const platform::BtInquiryResult& r) {
    char text[18];
    r.addr.format(text);
    char name[40]; // 近くの機器が付けた名前。印字できる字だけにして出す
    platform::btPrintableName(r.name, name, sizeof name);
    m_pLogger->Write(FromBt, LogNotice, "Bluetooth: found %s class %06x%s%s", text, (unsigned)r.cod, name[0] ? " " : "", name);
    if (m_Pairing && !m_PairStopping && !m_HaveTarget && platform::btCodIsGamepad(r.cod)) {
        m_Target = r;
        m_Target.name = nullptr;
        m_HaveTarget = true;
    }
}

void CBtPads::btInquiryDone() {
    if (!m_Pairing) return;
    if (m_HaveTarget) {
        m_PairLink = m_Host.connect(m_Target.addr, m_Target.pageScanMode, m_Target.clockOffset, true);
        if (m_PairLink >= 0) return;
        m_pLogger->Write(FromBt, LogWarning, "Bluetooth: cannot connect to the pad now");
    } else if (++m_PairRounds < m_PairMaxRounds && m_Host.startInquiry(8)) {
        return;
    } else {
        m_pLogger->Write(FromBt, LogNotice, "Bluetooth: no pad found");
    }
    m_Pairing = false;
}

// ---- パッド ----

void CBtPads::btLinkState(int link, const platform::BtAddr& addr, platform::BtLinkState state, uint16_t reason) {
    char text[18];
    addr.format(text);
    static const char* const kNames[] = {"connected", "ready", "closed"};
    m_pLogger->Write(FromBt, LogNotice, "Bluetooth: pad %d %s: %s (%x)", link + 1, text, kNames[state], (unsigned)reason);
    if (link < 0 || link >= platform::BtHost::MAX_LINKS) return;
    if (state == platform::BT_LINK_READY) {
        m_LinkUp[link] = true;
        m_LinkAddr[link] = addr;
        m_Pad[link].reset();
        m_OutputKind[link] = platform::BT_PAD_UNKNOWN;
        m_Ds5Seq[link] = 0;
        m_Ds5SetupSent[link] = false;
        m_FeatureSent[link] = false;
        // 全部入りのレポートに切り替えさせる (DualShock 4 は 0x11、DualSense は 0x31)。どちらのパッドかは、その番号で分かる。
        // ライトバーの色は、分かってから決める (SendPadOutput())
        RequestFullReports(link);
        if (link == m_PairLink) m_Pairing = false;
    } else if (state == platform::BT_LINK_CLOSED) {
        m_LinkUp[link] = false;
        if (m_Pad[link].valid() && m_pPadHandler != nullptr) (*m_pPadHandler)(m_pPadContext, link, nullptr);
        m_Pad[link].drop();
        if (link == m_PairLink) {
            m_Pairing = false;
            m_PairLink = -1;
        }
    }
}

void CBtPads::btHidInput(int link, const uint8_t* data, size_t size) {
    if (link < 0 || link >= platform::BtHost::MAX_LINKS) return;
    platform::Ds4State s = m_Pad[link].last(); // タッチパッドの記録が無いレポートでは、前の位置が残る
    if (!platform::btPadParse(data, size, s)) return;
    if (s.kind != m_Pad[link].last().kind)
        m_pLogger->Write(FromBt, LogNotice, "Bluetooth: pad %d is a %s", link + 1, s.kind == platform::BT_PAD_DUALSENSE ? "DualSense" : "DualShock 4");
    if (!m_FeatureSent[link]) RequestFullReports(link); // 待ち行列が埋まっていて送れなかった
    if (s.kind != platform::BT_PAD_UNKNOWN) {
        // DualSense は、つないだ直後のライトバーの動きが終わってから (センサーの時刻が DS5_LED_READY_TIME を過ぎてから)
        const bool ledReady = s.kind != platform::BT_PAD_DUALSENSE || platform::dualSenseSensorTime(data, size) >= platform::DS5_LED_READY_TIME;
        if (m_OutputKind[link] != s.kind && ledReady) SendPadOutput(link, s.kind);
    } else if (m_FeatureSent[link] && m_OutputKind[link] == platform::BT_PAD_UNKNOWN && NowMs() - m_LinkReadyAt[link] >= OUTPUT_FALLBACK_MS) {
        // 短いレポートのまま切り替わらない: DualShock 4 として、全部入りにさせる出力を送る (#525 のときと同じ)
        SendPadOutput(link, platform::BT_PAD_DS4);
    }
    // 送っている最中にチップとのやりとりが止まると (btFault())、リンクはもう無い。このレポートは使わない
    if (!m_LinkUp[link]) return;
    if (!m_Pad[link].update(s)) return;
    if (m_pPadHandler != nullptr) (*m_pPadHandler)(m_pPadContext, link, &m_Pad[link].last());
}

// フィーチャーレポート 0x05 を読み、全部入りのレポートに切り替えさせる。送れたら、その時刻から OUTPUT_FALLBACK_MS を数える
void CBtPads::RequestFullReports(int link) {
    if (!m_Host.hidGetReport(link, 3, platform::DS4_FEATURE_CALIBRATION_BT)) return;
    m_FeatureSent[link] = true;
    m_LinkReadyAt[link] = NowMs();
}

// ライトバーをパッドごとの色にする (1 台目は青、2 台目は赤)。DualShock 4 は、レポートを送る間隔も 4 ミリ秒にする。
// DualSense は、つないだ直後の青い点滅を消してから、色とプレイヤーの LED を決める。
// 送れなかったら (待ち行列が埋まっていたら)、次の入力レポートのときにもう一度送る
void CBtPads::SendPadOutput(int link, platform::BtPadKind kind) {
    const u8 red = link == 0 ? 0 : 64, blue = link == 0 ? 64 : 0;
    if (kind == platform::BT_PAD_DUALSENSE) {
        u8 out[platform::DS5_REPORT_FULL_SIZE];
        if (!m_Ds5SetupSent[link]) {
            platform::dualSenseBuildOutput(out, m_Ds5Seq[link], true);
            if (!m_Host.hidSendOutput(link, out, sizeof out)) return;
            m_Ds5Seq[link]++;
            m_Ds5SetupSent[link] = true;
        }
        platform::dualSenseBuildOutput(out, m_Ds5Seq[link], false, red, 0, blue,
                                       link == 0 ? platform::DS5_PLAYER_LED_1 : platform::DS5_PLAYER_LED_2);
        if (!m_Host.hidSendOutput(link, out, sizeof out)) return;
        m_Ds5Seq[link]++;
        m_OutputKind[link] = kind;
    } else {
        u8 out[platform::DS4_REPORT_FULL_SIZE];
        platform::ds4BuildOutput(out, red, 0, blue);
        if (m_Host.hidSendOutput(link, out, sizeof out)) m_OutputKind[link] = kind;
    }
}

void CBtPads::btHidControl(int, const uint8_t*, size_t) {}

void CBtPads::WaitForReport(int link) {
    if (link >= 0 && link < platform::BtHost::MAX_LINKS) m_Pad[link].waitForReport();
}

void CBtPads::ResendPads() {
    if (m_pPadHandler == nullptr) return;
    for (int link = 0; link < platform::BtHost::MAX_LINKS; link++)
        if (m_Pad[link].current()) (*m_pPadHandler)(m_pPadContext, link, &m_Pad[link].last());
}

// UART の受信を取りこぼした。HCI のパケットの区切りがずれて、ボタンを離した知らせや切断の知らせを失っているかも
// しれないので、つながっているパッドを外したことにして、チップとのやりとりを最初からやり直す (登録済みのパッドは、
// PS ボタンでつなぎ直せる)。何度も続くなら、やめる
void CBtPads::Restart(const char* why) {
    for (int link = 0; link < platform::BtHost::MAX_LINKS; link++) {
        if (m_Pad[link].valid() && m_pPadHandler != nullptr) (*m_pPadHandler)(m_pPadContext, link, nullptr);
        m_Pad[link].drop();
        m_LinkUp[link] = false;
    }
    m_Pairing = false;
    m_PairWanted = false;
    m_PairLink = -1;
    if (++m_Restarts > 5) {
        m_pLogger->Write(FromBt, LogWarning, "Bluetooth: stopped: %s too many times", why);
        Fail("UART overrun");
        return;
    }
    m_pLogger->Write(FromBt, LogWarning, "Bluetooth: %s; starting again (%u)", why, m_Restarts);
    // まず今の速さのまま HCI Reset を送る。チップはパッドとの接続を切って、入力のレポートを送ってこなくなる。
    // (送り続けている所へ UART の速さを変えると、ずれた速さで受けたバイト列をパケットとして読んでしまう)
    // 少し待ってから (Service() の POWER の所で) UART を始めの速さに戻し、受けたものを捨てて、確かめてある
    // 「電源を切らずに再起動したあと」と同じ手順 (115200bps で答えが無い → 上げた速さで HCI Reset →
    // ファームウェアは読ませ直さない) を通る
    static const u8 kReset[3] = {0x03, 0x0C, 0x00};
    const u8 type = platform::BT_H4_COMMAND;
    if (HwWrite(&type, 1)) HwWrite(kReset, sizeof kReset);
    m_RestartPending = true;
    m_Since = m_RestartAt = NowMs();
    m_State = State::POWER;
}

void CBtPads::btFault(const char* what, uint32_t value) {
    m_pLogger->Write(FromBt, LogWarning, "Bluetooth: stopped: %s (%x)", what, (unsigned)value);
    // つながっていたパッドは、もう使えない
    for (int link = 0; link < platform::BtHost::MAX_LINKS; link++) {
        if (m_Pad[link].valid() && m_pPadHandler != nullptr) (*m_pPadHandler)(m_pPadContext, link, nullptr);
        m_Pad[link].drop();
        m_LinkUp[link] = false;
    }
    m_Pairing = false;
    Fail(what);
}

void CBtPads::btLog(const char* text, uint32_t a, uint32_t b) {
    m_pLogger->Write(FromBt, LogNotice, "Bluetooth: %s (%x, %x)", text, (unsigned)a, (unsigned)b);
}

void CBtPads::Fail(const char* why) {
    m_State = State::FAILED;
    m_Why = why;
}

// チップの名前のファームウェアを読んで渡す。/pix68k/bt/ になければ /pix68k/ の直下。機種ごとの名前 (HwFirmwareBoard()) が
// あれば、それを先に探す (Linux と同じ。Zero 2 W の BCM43430A1 は、機種ごとのファイルの中身がほかの機種と違う。#553)
void CBtPads::LoadFirmware() {
    const char* chip = m_Setup.chipName();
    if (chip == nullptr) {
        m_pLogger->Write(FromBt, LogWarning, "Bluetooth: unknown chip (LMP subversion %04x)", m_Setup.lmpSubversion());
        m_Setup.noFirmware();
        return;
    }
    const char* board = HwFirmwareBoard();
    char names[2][96];
    int count = 0;
    if (board != nullptr && platform::btBcmFirmwareName(names[count], sizeof names[0], chip, board)) count++;
    if (platform::btBcmFirmwareName(names[count], sizeof names[0], chip, nullptr)) count++;
    if (count == 0) { // 名前が長すぎる (表の名前では起きない)
        m_Setup.noFirmware();
        return;
    }
    static const char* const kDirs[] = {"/pix68k/bt/", "/pix68k/"};
    for (int n = 0; n < count; n++) {
        for (const char* dir : kDirs) {
            CString path;
            path.Format("%s%s%s", m_BootDrive, dir, names[n]);
            FIL f;
            if (f_open(&f, path, FA_READ | FA_OPEN_EXISTING) != FR_OK) continue;
            const FSIZE_t size = f_size(&f);
            UINT got = 0;
            delete[] m_pFirmware;
            m_pFirmware = size > 0 && size <= 1024 * 1024 ? new u8[(size_t)size] : nullptr;
            const bool ok = m_pFirmware != nullptr && f_read(&f, m_pFirmware, (UINT)size, &got) == FR_OK && got == size;
            f_close(&f);
            if (!ok) {
                m_pLogger->Write(FromBt, LogWarning, "Bluetooth: cannot read %s", (const char*)path);
                continue;
            }
            m_pLogger->Write(FromBt, LogNotice, "Bluetooth: chip %s, firmware %s (%u bytes)", chip, (const char*)path, (unsigned)size);
            m_Setup.setFirmware(NowMs(), m_pFirmware, (size_t)size);
            return;
        }
    }
    // 置くファイルの名前を出す。機種ごとの名前のファイルの中身がほかと違うもの (Zero 2 W の BCM43430A1) はその名前、
    // ほかは汎用の名前 (docs/bluetooth.md の表と同じ)
    const char* want = names[count - 1];
    if (count == 2 && strcmp(chip, "BCM43430A1") == 0) want = names[0];
    m_pLogger->Write(FromBt, LogWarning, "Bluetooth: chip %s: put %s in /pix68k/bt/ on the boot drive", chip, want);
    // 設定メニューに出す。メニューの 1 行は 48 桁まで。入らない長い名前 (Zero 2 W) は置き場所を省く (ログには出ている)
    if (strlen(want) + sizeof "put  in /pix68k/bt/" - 1 <= 48)
        m_WhyText.Format("put %s in /pix68k/bt/", want);
    else
        m_WhyText.Format("put %s", want);
    m_Setup.noFirmware();
}

void CBtPads::OnPacket(u8 type, const u8* data, size_t size) {
    const u32 now = NowMs();
    if (m_State == State::SETUP) {
        m_Setup.onPacket(now, type, data, size);
    } else if (m_State == State::STARTING || m_State == State::READY) {
        m_Host.touch(now); // この中で送るコマンドの時間切れを、今から数える
        m_Host.onPacket(type, data, size);
    }
}

void CBtPads::Service(bool allowIo) {
    if (m_InService) return;
    m_InService = true;
    m_IoAllowed = allowIo;
    if (allowIo && m_KeysDirty) SaveKeys(); // 書けないときに変わった鍵 (そのあと止まっていても書く)
    if (m_State == State::OFF || m_State == State::FAILED) {
        m_InService = false;
        return;
    }
    ServiceInner();
    m_IoAllowed = true;
    m_InService = false;
}

void CBtPads::ServiceInner() {
    if (m_State == State::POWER) {
        const u32 now = NowMs();
        if (m_RestartPending) {
            // やり直し: 今の速さのまま、チップが送ってくるもの (たまっていたレポートと HCI Reset の答え) を受けては捨てる。
            // 受信を止めていたら戻す (止めたままだと、チップは RTS で待たされていて、速さを変えたあとで送ってくる)。
            // 150 ミリ秒のあいだ何も来なくなったら、静かになったとみなす。2 秒たっても静かにならなければ、そのまま進む
            if (RingHeadLoad() != RingTailLoad() || m_RxPaused) {
                RingTailStore(RingHeadLoad());
                if (m_RxPaused) HwResumeRx();
                if (now - m_RestartAt < 2000) {
                    m_Since = now;
                    return;
                }
            }
            if (now - m_Since < 150) return;
            m_RestartPending = false;
            HwSetBaud(SETUP_BAUD); // UART を始めの速さに戻す
        }
        if (now - m_Since >= 150) {
            // 電源を入れたときのごみや、やり直す前に受けたものを捨てる。止めていた受信を先に戻し (FIFO の残りが
            // リングバッファに移る)、そのあとでリングバッファを空にする
            for (int n = 0; n < 8 && m_RxPaused; n++) {
                RingTailStore(RingHeadLoad());
                HwResumeRx();
            }
            RingTailStore(RingHeadLoad());
            m_OverrunsLogged = __atomic_load_n(&m_Overruns, __ATOMIC_RELAXED); // ここまでのあふれは数えない
            m_Parser.reset();
            m_State = State::SETUP;
            platform::BtAddr address;
            m_Setup.start(now, m_Baud, HwAddress(&address) ? &address : nullptr);
        }
        return;
    }
    // 受信したものを、たまっている分だけ処理する
    // 受信を取りこぼしていたら、たまっている分は読まずに捨てて、やり直す (区切りがずれたバイト列を読ませない)。
    // 先に head を読む: そのあとで起きた取りこぼしは、head より先のバイトにしか関わらない
    unsigned tail = RingTailLoad();
    const unsigned head = RingHeadLoad();
    const unsigned overruns = __atomic_load_n(&m_Overruns, __ATOMIC_RELAXED);
    if (overruns != m_OverrunsLogged) {
        m_OverrunsLogged = overruns;
        return Restart("UART overrun");
    }
    while (tail != head) {
        const unsigned end = head > tail ? head : RX_RING;
        m_RxBytes += end - tail;
        m_InFeed = true;
        m_Parser.feed(m_Ring + tail, end - tail, [this](uint8_t type, const uint8_t* p, size_t n) { OnPacket(type, p, n); });
        m_InFeed = false;
        tail = end & (RX_RING - 1);
        RingTailStore(tail);
        if (m_FlushWanted) break; // 速さが変わった。残りは捨てる
    }
    if (m_FlushWanted) {
        m_FlushWanted = false;
        RingTailStore(RingHeadLoad());
        m_Parser.reset();
    }
    if (m_RxPaused) {
        // 読んで空きができたので再開する。待っている答えが FIFO やチップに残っているかもしれないので、この回は時間切れを
        // 見ない (次の回で、届いた分を読んでから見る)
        HwResumeRx();
        return;
    }

    // 受信の処理のあとの時刻で進める (受信の処理の中で覚えた時刻より前の時刻を渡すと、待ち時間の計算が狂う)
    const u32 now = NowMs();
    if (m_State == State::SETUP) {
        m_Setup.tick(now);
        if (m_Setup.state() == platform::BtBcmSetup::State::WANT_FIRMWARE && m_IoAllowed) LoadFirmware();
        if (m_Setup.failed()) {
            CString hw;
            HwStatus(hw);
            m_pLogger->Write(FromBt, LogWarning, "Bluetooth: not started: %s (step %u, %s, received %u bytes, %u bad)",
                             m_Setup.failure(), (unsigned)m_Setup.failedAt(), (const char*)hw, m_RxBytes, (unsigned)m_Parser.badBytes());
            Fail(m_WhyText.GetLength() != 0 ? (const char*)m_WhyText : m_Setup.failure());
        } else if (m_Setup.done()) {
            if (m_Setup.alreadyLoaded())
                m_pLogger->Write(FromBt, LogNotice, "Bluetooth: the chip already runs its firmware at %u bps", m_Baud);
            else
                m_pLogger->Write(FromBt, LogNotice, "Bluetooth: firmware loaded (%u commands, %u reset(s))", m_Setup.recordsSent(),
                                 m_Setup.reset2Tries());
            m_State = State::STARTING;
            m_Host.setSimplePairing(false); // DualShock 4 は PIN でペアリングする (bt_host.h を参照)
            m_Host.start(now);
        }
    } else {
        m_Host.tick(now);
        if (m_TestRestartSeconds != 0 && m_State == State::READY && now - m_ReadyAt >= m_TestRestartSeconds * 1000) {
            m_TestRestartSeconds = 0;
            Restart("test restart");
        }
    }
}
