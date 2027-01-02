// 設定メニュー (platform/menu.h) のベアメタル版の部分。
//
// 開き方: USB の割り込み (SendKeyReport()) がメニューのキーを見つけたら、押していたキーを X68000 に離したと送り、
// m_MenuActive を立てる。コア 0 の主ループ (ServiceMenu()) がコア 1 に一時停止を頼み、止まってから開く。
// 開いている間:
//   - キーは X68000 に送らず、割り込みが m_MenuKeyRing に入れ、主ループがメニューに渡す
//   - マウスとゲームパッドも X68000 に送らない (開くときに離したことにする)
//   - X68000 は止まっている (コア 1 はフレームの切れ目で、コア 2 / 3 が記録を処理し終えるのを待ってから止まる)。
//     コア 0 がディスクの入れ替え、リセット、ステートの保存と読み込みで Machine を触る
//   - 画面は、最後に受け取った X68000 の画面をフレームバッファに写し、その上にメニューを描く (コア 0)。
//     コア 2 の合成とフレームの受け渡し (RenderLink / VideoJournal) には手を入れないので、フレームは飛ばさない
// 閉じるときは、押したままのキーを一度離すまで X68000 に送らないようにしてから、コア 1 を再開する
#include <circle/memory.h>
#include <circle/bcmframebuffer.h>
#include <circle/string.h>
#include <circle/synchronize.h>
#include <circle/util.h>

#include "kernel.h"
#include "platform/menu_restart.h"
#include "platform/menu_fat_list.h"
#include "platform/net_files.h"
#include "platform/osd_volume.h"
#include "usb_midi_out.h"
#include "x68k/state.h"

static const char FromMenu[] = "menu";

// メニューのキーを入れる (USB の割り込み)。いっぱいなら捨てる
bool CKernel::PushMenuKey(u8 usage, u8 mods) {
    const unsigned head = m_MenuKeyHead;
    const unsigned next = (head + 1) % (sizeof m_MenuKeyRing / sizeof m_MenuKeyRing[0]);
    if (next == m_MenuKeyTail) return false;
    m_MenuKeyRing[head] = (u16)(usage | ((mods & 0x22) != 0 ? MENU_KEY_SHIFT : 0));
    DataMemBarrier();
    m_MenuKeyHead = next;
    return true;
}

// メニューのキーを取り出す (コア 0 の主ループ)。なければ -1
int CKernel::PopMenuKey() {
    const unsigned tail = m_MenuKeyTail;
    if (tail == m_MenuKeyHead) return -1;
    DataMemBarrier();
    const u16 u = m_MenuKeyRing[tail];
    m_MenuKeyRing[tail] = 0; // 打ったパスワードのキーを残さない (#449)
    m_MenuKeyTail = (tail + 1) % (sizeof m_MenuKeyRing / sizeof m_MenuKeyRing[0]);
    return u;
}

// コア 0 の主ループから毎回呼ぶ
void CKernel::ServiceMenu() {
    if (!m_MenuActive) return;
    // Restart を選んで閉じた (m_MenuActive は true のまま)。FUK の読み出しが終わるのを待つ間に開き直さない
    if (m_RebootRequested) return;
    if (!m_Menu.isOpen()) OpenMenu();
#ifdef PIX68K_OTA
    // 版の確認か更新のタスクが動いている間は、キーを受け付けず、進み具合を描く。終わったら結果を出す (update_menu.cpp)
    if (ServiceOtaJob()) return;
#endif
    bool redraw = false, moved = true; // moved: カーソルを動かすキーだけだった
    for (int u; (u = PopMenuKey()) >= 0;) {
        m_MenuLastKey = (u8)u;
        moved = moved && platform::Menu::movesOnly((u8)u);
        m_Menu.key((u8)u, (u & MENU_KEY_SHIFT) != 0 ? 0x02 : 0);
        redraw = true;
        if (!m_Menu.isOpen()) break;
#ifdef PIX68K_OTA
        // 「Check for update」を選んだ: 別のタスクで調べ始める。進み具合と結果は ServiceOtaJob() が出す
        if (m_Menu.takeUpdateCheck() && !StartOtaJob(OtaJob::CHECK)) m_Menu.updateChecked("busy; try again");
        // 調べ始めたか、「Update」の Yes で更新を始めた: 同じ回に届いていた残りのキーは捨てる (続く Esc でメニューを閉じて、
        // タスクが動いたまま X68000 を動かし直さないように)
        if (m_Ota.running) {
            EnterCritical();
            m_MenuKeyHead = m_MenuKeyTail = 0;
            LeaveCritical();
            m_MenuLastKey = 0;
            break;
        }
#endif
    }
    // ↑↓←→ を押し続けたら繰り返す
    if (m_Menu.isOpen()) {
        const u8 held = platform::MenuKeyRepeat::repeats(m_MenuLastKey) &&
                                (m_MenuKeys.isHeld(m_MenuLastKey) || m_PadMenu[0].holds(m_MenuLastKey) ||
                                 m_PadMenu[1].holds(m_MenuLastKey))
                            ? m_MenuLastKey
                            : 0;
        if (const u8 r = m_MenuRepeat.update(held, (uint32_t)(CTimer::GetClockTicks64() / (CLOCKHZ / 1000)))) {
            m_Menu.key(r);
            moved = moved && platform::Menu::movesOnly(r);
            redraw = true;
        }
    }
    if (!m_Menu.isOpen()) {
        CloseMenu();
        return;
    }
    // Wi-Fi のページは、つながった様子と走査の結果を 0.5 秒ごとに描き直す (#449)
    const u64 now = CTimer::GetClockTicks64();
    if (now - m_MenuTickAt >= CLOCKHZ / 2) {
        m_MenuTickAt = now;
        if (m_Menu.tick()) redraw = true, moved = false;
    }
    if (redraw && !(moved && DrawMenuMoved())) DrawMenu();
    if (redraw) m_Menu.drawn();
#ifndef PIX68K_OTA
    m_Menu.takeUpdateCheck();
#endif
}

// メニューを閉じた (割り込みを止めて呼ぶ)。ゲームパッドとマウスで押したままのボタンと方向は、一度離すまで X68000 に送らない
void CKernel::ClosedPadMenu() {
    m_MouseMask.closed();
    for (int s = 0; s < 2; s++) {
        m_PadMenu[s].closed();
        m_PadReset[s].closed();
        m_PadWant[s] = 0;
        ReleaseAnalogStick(s);
        ResumeCyberStick(s); // 最後に受け取った値から見直す (手を離していれば、次の押下から渡る)
    }
}

// 押しているものをすべて離したことにし、X68000 に届くのを待ってから、コア 1 を止める (設定メニューを開くときと、
// ゲームパッドでステートを保存するとき)。止められなければ、理由と what をログに出して false (X68000 は動いたまま)
bool CKernel::PauseWithoutInput(const char* what) {
    Emulator* emu = m_pEmulator;
    // マウスのボタンとジョイスティックを離したことにする (押していたキーは、割り込みがもう離している)
    // 入力のキューが満杯で送れなかった分は、コア 1 が読んで空くまで送り直す。すべて届けてから止める
    // (止めたあとはコア 1 がキューを読まないので、送れなかった解放はステートに残ってしまう)
    const u64 t0 = CTimer::GetClockTicks64();
    EnterCritical();
    ReleaseMouse();
    LeaveCritical();
    for (;;) {
        EnterCritical();
        m_Keys.resync([emu](uint8_t u, bool d) { return emu->keyEvent(u, d); });
        m_Mouse.flush([emu](int x, int y, uint8_t b) { return emu->mouseEvent(x, y, b); });
        for (int s = 0; s < 2; s++)
            if (m_PadSent[s] != 0 && emu->joystickEvent(s, 0)) m_PadSent[s] = 0;
        for (int s = 0; s < 2; s++) ReleaseAnalogStick(s); // サイバースティックも中央にし、離すまで渡さない
        const bool done = !m_Keys.pending() && !m_Mouse.pending() && m_PadSent[0] == 0 && m_PadSent[1] == 0;
        LeaveCritical();
        if (done) break;
        if (CTimer::GetClockTicks64() - t0 > 2 * CLOCKHZ) {
            m_Logger.Write(FromMenu, LogWarning, "input queue stays full; %s", what);
            return false;
        }
        CoreSev();
    }
    // コア 1 がフレームの切れ目で止まるのを待つ (コア 2 / 3 が記録を処理し終えるまでかかることがある)
    emu->requestPause(true);
    while (!emu->paused()) {
        CoreSev();
        if (CTimer::GetClockTicks64() - t0 > 5 * CLOCKHZ) {
            // 止まらない (コア 1 が動いていない)
            m_Logger.Write(FromMenu, LogWarning, "core 1 did not pause; %s", what);
            emu->requestPause(false);
            return false;
        }
    }
    return true;
}

// リセットしたか、ステートを読んだ (X68000 を止めている間に呼ぶ)。動かし直してからしばらくは、ゲームパッドでは保存しない
void CKernel::HoldPadSave() {
    uint64_t us, frames;
    m_pEmulator->stats(m_PadSaveBase, us, frames);
}

// ゲームパッドの Select → Start (#788): 設定メニューの Save state と同じ手順で、選んでいるスロットに保存する。
// コア 0 の主ループから毎回呼ぶ
void CKernel::ServicePadSave() {
    if (!m_PadSaveActive) return;
    const int slot = m_Menu.stateSlot();
    platform::StateSave r;
    r.result = platform::StateSave::BUSY;
    // もう 1 台のパッドがリセットも頼んでいれば、リセットだけにする
    // (リセットは、このあと主ループがする。保存を始めたあとに頼まれたら、保存し終えてからリセットになる)
    bool reset = __atomic_load_n(&m_PadResetRequested, __ATOMIC_ACQUIRE);
    uint64_t cycles, us, frames;
    m_pEmulator->stats(cycles, us, frames);
    // X68000 を止める経路は、どれも主ループの中で動かし直すか、下の条件かメニューなので、一瞬だけ止まっているところは来ない
    const bool blocked = reset || m_DeployHeld || m_FukReading || m_FukReadRequest >= 0 || m_RebootRequested || m_pEmulator->paused() ||
                         !platform::padSaveReady(cycles, m_PadSaveBase, m_pEmulator->cpuHz());
    bool paused = false;
    const u64 t0 = CTimer::GetClockTicks64();
    if (!blocked) {
        m_Logger.Write(FromMenu, LogNotice, "gamepad Select, Start: saving state %d", slot);
        paused = PauseWithoutInput("state not saved");
        reset = __atomic_load_n(&m_PadResetRequested, __ATOMIC_ACQUIRE); // 止まるのを待つ間に頼まれた
        if (paused) {
            SilenceMidiUart(0); // メニューを開いたときと同じ
            if (!reset) r = SaveStateSlot(slot);
        }
    }
    // 押したままのものは、一度離すまで X68000 に送らない (CloseMenu() と同じ)
    EnterCritical();
    m_MenuKeys.closed(m_LastMods);
    ClosedPadMenu();
    m_MenuKeyHead = m_MenuKeyTail = 0;
    m_PadSaveActive = false;
    LeaveCritical();
    if (paused) {
        // 止めていた間は数えない (CloseMenu() と同じ)
        PublishOsd(platform::OsdValue());
        m_OsdTicks = 0;
        m_PausedInLoop = true;
        // コア 1 が動き出すまで待つ
        m_pEmulator->requestPause(false);
        const u64 t1 = CTimer::GetClockTicks64();
        while (m_pEmulator->paused() && CTimer::GetClockTicks64() - t1 < CLOCKHZ) CoreSev();
        m_LastPollTicks = CTimer::GetClockTicks64();
        m_Logger.Write(FromMenu, LogNotice, "gamepad save: X68000 was paused for %u ms", (unsigned)((t1 - t0) / (CLOCKHZ / 1000)));
    }
    if (reset) {
        m_Logger.Write(FromMenu, LogNotice, "gamepad save: state %d not saved (reset requested)", slot);
        return;
    }
    // 断っただけなら、出ている案内 (FUK の読み出し中など) を消さない。前の保存の結果 (saved など) は、紛れないように置き換える
    if (r.result == platform::StateSave::BUSY && MessageShown() && !m_PadSaveMsg) {
        m_Logger.Write(FromMenu, LogNotice, "gamepad save: busy");
        return;
    }
    char text[64];
    platform::MenuText t(text, sizeof text);
    platform::stateSaveMessage(r, slot, t);
    m_PadSaveMsg = netMessage(text, strlen(text), platform::STATE_MESSAGE_SEC);
}

// ゲームパッドの Start と Select の順番がはっきりしなかった: 押し方を左上に出す (ほかの案内が出ていれば消さない)
void CKernel::ServicePadHint() {
    if (!m_PadComboHint) return;
    m_PadComboHint = false;
    if (InputToMenu() || (MessageShown() && !m_PadSaveMsg)) return;
    m_PadSaveMsg = netMessage(platform::kPadComboHint, strlen(platform::kPadComboHint), platform::STATE_MESSAGE_SEC);
}

void CKernel::OpenMenu() {
    const u64 t0 = CTimer::GetClockTicks64();
    if (!PauseWithoutInput("menu not opened")) {
        EnterCritical();
        m_MenuKeys.closed(m_LastMods);
        ClosedPadMenu();
        m_MenuKeyHead = m_MenuKeyTail = 0;
        m_MenuActive = false;
        LeaveCritical();
        return;
    }
    m_Logger.Write(FromMenu, LogNotice, "opened (X68000 paused, %u ms)",
                   (unsigned)((CTimer::GetClockTicks64() - t0) / (CLOCKHZ / 1000)));
    // midi_out=uart か usb なら、止めている間に実機の音源が鳴り続けないよう、鳴っている音を止める (送るのは待たない)
    SilenceMidiUart(0);
    m_Discard.clear();
    FindRollback();
    m_HasProfiles = m_BootDrive != nullptr && (m_Profile[0] != 0 || AnyProfile());
#ifdef PIX68K_OTA
    // deploy で起動したときは出さない (試験用の起動で、終わると Linux に戻る)
    m_UpdateCheckShown = m_pHostNet != nullptr && m_pHostNet->IPv4() != 0 && m_DeploySeconds == 0;
#endif
    m_Menu.open(m_Settings, m_FileSettings);
    ConfirmHdmiMode(); // 画面が見えている
    m_MenuLastKey = 0;
    m_MenuRepeat.update(0, 0);
    DrawMenu();
}

void CKernel::CloseMenu() {
    m_Logger.Write(FromMenu, LogNotice, "closed%s%s%s", m_Menu.status()[0] ? " (" : "", m_Menu.status(),
                   m_Menu.status()[0] ? ")" : "");
    // 断った POST /reboot?profile= が残っていて前回の選択に戻せなければ、再起動せずに閉じる (X68000 を動かし直す)
    // (「Boot profile」で選んだときは、profile.sel に書いたばかりの組み合わせで再起動するので、取り消さない)
    if (m_Menu.restartRequested() && (m_ProfileRestart || CancelProfileChoiceForRestart("menu Restart"))) {
        // Restart なら pix68k.cfg を書き、Roll back なら config.txt を替えてある (どちらも、ディスクは書き戻したか、捨てると
        // 決めた。rollBack() は取り消しも先に済ませてある)。SRAM を書いてから再起動する
        // (主ループが ShutdownReboot を返す)
        // (Restart と Boot profile は、断れるように先に書いてあり、書けていればここでは書かない。FlushForRestart())
        if (m_pEmulator->machine().sramDirty() || m_pEmulator->pendingSram() != nullptr)
            SaveSram(m_pEmulator->machine().sram());
        CloseDiskFiles();
        m_RebootRequested = true;
        return;
    }
    // 更新を書き終えたのに再起動しない: 試すはずだった更新はやめる
    if (m_Menu.restartRequested()) DropTrybootWanted("menu restart cancelled");
    // メニューを消す (X68000 の画面の外にも描いたので、全体を描き直す)
    RepaintAll();
    // X68000 が止まっていれば次のフレームは来ないので、効果の表は最後まで作る (ShowFrame())。
    // 画面を共有する TS-6BGA を出している間は、主ループの ShowTsFrame() が写し直す (#476)
    // 画面を共有するときは、止まっていれば最後に合成したフレーム (PausedMainFrame())
    if (const Emulator::Frame* main = PausedMainFrame(); main != nullptr && MainOwnsScreen())
        ShowFrame(*main, m_pEmulator->paused());
    if (m_TsShared) {
        m_TsChanged = true; // 開いてすぐ閉じたときも (ShowTsShared() が開いているのを見ていなくても)
        // メニューでリセットやステートの読み込みをしていれば、止めたまま閉じる (m_DeployHeld など) ときも新しい表示選択で写す
        m_pEmulator->publishTs6bgaPaused();
    }
    EnterCritical();
    m_MenuKeys.closed(m_LastMods);
    ClosedPadMenu();
    m_MenuKeyHead = m_MenuKeyTail = 0;
    if (m_PadSetupWanted && !m_DeployHeld) {
        // 「Gamepad setup」を選んだ: メニューを下ろすのと同時に立てる。開くのは主ループ (ServicePadSetup())
        m_PadSetupActive = true;
    }
    m_PadSetupWanted = false;
    m_MenuActive = false;
    LeaveCritical();
    // 止めていた間は数えない。画面の隅の数字は数え直し、数え終えるまで出さない (ホスト版も同じ)
    PublishOsd(platform::OsdValue());
    m_OsdTicks = 0;
    m_Discard.clear();
    // deploy の再起動を待たせている間は、X68000 を止めたまま (machine_run.cpp)
    if (m_DeployHeld || m_FukReading) return; // FUK のディスクを読み出している間も止めたまま (ServiceFukRead())
    // コア 1 が動き出すまで待つ (すぐに開き直したときに、前の「止まった」を見て Machine を触らないように)
    m_pEmulator->requestPause(false);
    const u64 t0 = CTimer::GetClockTicks64();
    while (m_pEmulator->paused() && CTimer::GetClockTicks64() - t0 < CLOCKHZ) CoreSev();
}

// 最後の X68000 の画面を写し直し、その上にメニューを描く。
// 3 つ (X68000 の画面、枠の外、メニュー) を表示中のフレームバッファに順に描くと、写し直してからメニューを描き終えるまで
// メニューのない画面が映り、カーソルを動かすたびにちらつく (#282)。そこで、フレームバッファと同じ 1 行の大きさの下書き
// (MenuCanvas()、ふつうのメモリ) に描き終えてから、まとめて写す。フレームバッファの画素には最後の値だけを書く。
// メニューは下の画面を暗くするので、下書きにも下の画面をすべて写す。下書きがなければ、前と同じく直接描く
void CKernel::DrawMenu() {
    CBcmFrameBuffer* fb = m_Screen.GetFrameBuffer();
    if (fb == nullptr || fb->GetDepth() != 32) return;
    const unsigned pitch = fb->GetPitch();
    const int sw = (int)m_Screen.GetWidth(), sh = (int)m_Screen.GetHeight();
    u8* shown = FrontBuffer();
    // 下書きは、最後の X68000 の画面があるときだけ使う (ないときは描き直す下の画面がないので、フレームバッファに重ねる)
    const Emulator::Frame* const main = PausedMainFrame(); // 画面を共有するときは、最後に合成したフレーム (#476)
    u8* const canvas = main != nullptr ? MenuCanvas() : nullptr;
    // hdmi_rate=auto でフレームバッファを戻せなかった: 前の番地に書かない。下書きがあれば下書きにだけ描く
    // (画面には出ないが、ネットワークの口の /screen.ppm では見える)
    const bool lost = ScreenLost();
    if (lost && canvas == nullptr) return;
    u8* base = canvas != nullptr ? canvas : shown;
    // 下書きには前のメニューが残っているので、X68000 の画面はすべての行を写す
    if (canvas != nullptr) m_RowCache.valid = false;
    // X68000 が止まっていれば次のフレームは来ないので、効果の表は最後まで作る (ShowFrame())
    if (main != nullptr) ShowFrame(*main, m_pEmulator->paused(), canvas);
    // フレームバッファが 2 枚 (hdmi_mode=) で下書きがなければ、いま写したほうに描く
    shown = FrontBuffer();
    if (canvas == nullptr) base = shown;
    // メニューの枠は X68000 の画面の外にもはみ出すので、前に描いた枠が残らないよう外側も塗り直す
    // 枠を写しているときは、枠の外を枠の絵にする (platform/bezel.h)
    if (main != nullptr && m_BezelShown != 0)
        platform::drawBezelOutside(base, pitch, m_Bezel[m_BezelShown - 1]);
    else if (main != nullptr)
        platform::fillOutside(base, pitch, sw, sh, m_ShownScale, 0xff000000u);
    m_OsdState.invalidate(); // 画面の隅の数字も消えた (閉じたあとに描き直す)
    m_BarsState.invalidate(); // 右下の使用率のバーも同じ
    m_MsgState.invalidate(); // 左上のメッセージも同じ
    m_VolState.invalidate(); // 左下の音量も同じ
    m_MixerState.invalidate(); // 左下のミキサーも同じ (メニューを開いている間は出さない)
    // stereo=sbs で左右に並べた絵を表示の幅いっぱいに写しているときは、メニューを左右の目の両方に描く
    // (表示の左半分と右半分を 1 つずつの表示とみなす。platform::osdStereoHalf())
    const int half = main != nullptr && main->stereo ? m_ShownStereoHalf : 0;
    const int eye = half > 0 ? half : sw;
    m_MenuPainter.setLook(platform::menuLookFor(eye, sh, m_MenuGlyphs.ready()));
    m_Menu.buildView(s_MenuView);
    // 板の下の画面を控えておく (DrawMenuMoved())
    const platform::MenuPainter::Rect p = platform::MenuPainter::metrics(m_MenuPainter.look(), eye, sh).panel;
    const int pw = p.x1 - p.x0, ph = p.y1 - p.y0, eyes = half > 0 ? 2 : 1;
    m_MenuUnderHalf = -1;
    if (canvas != nullptr && m_pMenuUnder != nullptr && (size_t)pw * ph * eyes <= m_MenuUnderPixels) {
        for (int e = 0; e < eyes; e++)
            for (int y = 0; y < ph; y++)
                memcpy(m_pMenuUnder + ((size_t)e * ph + y) * pw, canvas + (size_t)(p.y0 + y) * pitch + (size_t)(e * eye + p.x0) * 4,
                       (size_t)pw * 4);
        m_MenuUnderHalf = half;
    }
    for (int e = 0; e < eyes; e++) PaintMenu(base + (size_t)e * eye * 4, pitch, eye, sh, nullptr);
    if (canvas != nullptr && !lost) platform::copyFrame(shown, pitch, canvas, pitch, sw, sh);
    // X68000 の画面の上にメニューを描いたので、次に写すときはすべての行を写す
    m_RowCache.valid = false;
}

platform::Menu::View CKernel::s_MenuView;

// メニューを base (stereo=sbs なら片目の左上) に描く。clip があれば、その中だけ
void CKernel::PaintMenu(u8* base, unsigned pitch, int sw, int sh, const platform::MenuPainter::Rect* clip) {
    // 日本語のファイル名は CGROM の字で描く
    const uint8_t* cg = m_pEmulator != nullptr ? m_pEmulator->cgRom() : nullptr;
    const size_t cgSize = cg != nullptr ? x68k::Machine::CG_SIZE : 0;
    m_MenuGlyphs.setCgrom(cg, cgSize);
    m_MenuPainter.draw((uint32_t*)base, (int)(pitch / 4), sw, sh, s_MenuView, &m_MenuGlyphs, 0xff000000u, cg, cgSize, clip);
}

// カーソルを動かしただけのとき: 選んだ行、前に選んでいた行、説明の行だけを描き直す (行の並びが動いたら板の全体)。
// 下書きの上で、控えておいた画面 (m_pMenuUnder) に戻してから描き、その範囲だけをフレームバッファに写す。
// 控えがないか、ほかの中身も変わっていれば、何もせずに false を返す (DrawMenu() ですべて描く)
bool CKernel::DrawMenuMoved() {
    CBcmFrameBuffer* fb = m_Screen.GetFrameBuffer();
    if (m_MenuUnderHalf < 0 || m_pMenuCanvas == nullptr || fb == nullptr || fb->GetDepth() != 32) return false;
    const unsigned pitch = fb->GetPitch();
    const int sh = (int)m_Screen.GetHeight(), eyes = m_MenuUnderHalf > 0 ? 2 : 1;
    const int eye = m_MenuUnderHalf > 0 ? m_MenuUnderHalf : (int)m_Screen.GetWidth();
    m_Menu.buildView(s_MenuView);
    platform::MenuPainter::Rect rects[platform::MenuPainter::MAX_RECTS];
    const int n = m_MenuPainter.movedRects(eye, sh, s_MenuView, rects);
    if (n == 0) return false;
    const platform::MenuPainter::Rect p = m_MenuPainter.panelRect();
    const int pw = p.x1 - p.x0, ph = p.y1 - p.y0;
    const bool lost = ScreenLost(); // DrawMenu() と同じ
    u8* const shown = FrontBuffer();
    for (int i = 0; i < n; i++) {
        const platform::MenuPainter::Rect& r = rects[i];
        for (int e = 0; e < eyes; e++) {
            const size_t at = (size_t)r.y0 * pitch + (size_t)(e * eye + r.x0) * 4;
            for (int y = r.y0; y < r.y1; y++)
                memcpy(m_pMenuCanvas + (size_t)y * pitch + (size_t)(e * eye + r.x0) * 4,
                       m_pMenuUnder + ((size_t)e * ph + (y - p.y0)) * pw + (r.x0 - p.x0), (size_t)(r.x1 - r.x0) * 4);
            PaintMenu(m_pMenuCanvas + (size_t)e * eye * 4, pitch, eye, sh, &r);
            if (!lost) platform::copyFrame(shown + at, pitch, m_pMenuCanvas + at, pitch, r.x1 - r.x0, r.y1 - r.y0);
        }
    }
    return true;
}

// ---------------------------------------------------------------- 音を鳴らしたまま変えるミキサー (platform/mixer.h。#364)

// 主ループから毎回呼ぶ。X68000 は動かしたまま、キーとレベルを見て、出す中身が変わったら写す役のコアに渡す。
// X68000 が止まっている間は出さない (音が進まず、フレームも来ない)
void CKernel::ServiceMixer() {
    if (m_pEmulator == nullptr) return;
    if (!m_MixerActive && !m_Mixer.isOpen()) return;
    const u64 now = CTimer::GetClockTicks64();
    if (!m_Mixer.isOpen()) {
        m_Mixer.open();
        m_MixerTicks = now;
        m_MenuLastKey = 0;
        m_MenuRepeat.update(0, 0);
        WhileComposerPresents([&] { m_Logger.Write(FromMenu, LogNotice, "mixer opened"); });
    }
    for (int u; m_Mixer.isOpen() && (u = PopMenuKey()) >= 0;) {
        m_MenuLastKey = (u8)u;
        m_Mixer.key((u8)u);
    }
    const u8 held = platform::MenuKeyRepeat::repeats(m_MenuLastKey) &&
                            (m_MenuKeys.isHeld(m_MenuLastKey) || m_PadMenu[0].holds(m_MenuLastKey) ||
                             m_PadMenu[1].holds(m_MenuLastKey))
                        ? m_MenuLastKey
                        : 0;
    if (const u8 r = m_MenuRepeat.update(held, (uint32_t)(now / (CLOCKHZ / 1000)))) m_Mixer.key(r);
    if (m_Mixer.takeSave()) {
        bool ok = false;
        WhileComposerPresents([&] { ok = saveMixerVolumes(); });
        m_Mixer.saved(ok, m_SaveUnknown);
    }
    EnterCritical();
    if (m_DeployHeld || m_pEmulator->paused()) m_Mixer.close();
    if (!m_Mixer.isOpen()) ClosedMixer();
    LeaveCritical();
    if (m_Mixer.isOpen() && now - m_MixerTicks >= CLOCKHZ / 10) {
        m_MixerTicks = now;
        m_Mixer.tick();
    }
    PublishMixer();
    if (!m_Mixer.isOpen()) {
        m_MsgRedraw = true; // X68000 が止まっていれば、最後の画面を写し直して消す (ServiceMessage())
        WhileComposerPresents([&] { m_Logger.Write(FromMenu, LogNotice, "mixer closed"); });
    }
}

// Web のミキサー (platform/mixer_web.h)。主ループから毎回呼ぶ。HTTP のタスクも同じコア 0 で、Yield() するところでだけ
// 切り替わるので、音量を変える途中に入り合うことはない
void CKernel::ServiceWebMixer() {
    if (m_pEmulator == nullptr) return;
    if (m_WebSave.wanted()) {
        if (m_MenuActive || m_DeployHeld) {
            m_WebSave.refuse();
        } else {
            bool ok = false;
            WhileComposerPresents([&] { ok = saveMixerVolumes(); });
            if (m_Mixer.isOpen()) {
                m_Mixer.saved(ok, m_SaveUnknown);
                PublishMixer();
            }
            m_WebSave.finish(ok, m_SaveUnknown);
        }
    }
    const uint32_t ms = (uint32_t)(CTimer::GetClockTicks64() / (CLOCKHZ / 1000));
    if (m_WebLevels.due(ms)) {
        TakeSoundLevels();
        m_WebLevels.close(ms);
    }
}

// メニューの MIDI device (midi_usb_device=)。メニューはコア 0 の主ループで動くので、機器の一覧をそのまま見てよい
bool CKernel::usbMidiDevice(int i, UsbMidiId& id) const {
    const char* name;
    if (!CUsbMidiOut::DeviceId((unsigned)i, id.vendor, id.product, name)) return false;
    platform::copyString(id.name, sizeof id.name, name);
    return true;
}

bool CKernel::netMixerJson(char* out, unsigned size) {
    if (m_pEmulator == nullptr) return false;
    const uint32_t ms = (uint32_t)(CTimer::GetClockTicks64() / (CLOCKHZ / 1000));
    TakeSoundLevels(); // 読み始めるときは、ここまでの分を出さない
    m_WebLevels.touch(ms);
    platform::formatMixerJson(out, size, *this, m_WebLevels.recent(),
                              memcmp(m_Settings.volume, m_FileSettings.volume, sizeof m_Settings.volume) != 0 || m_FileUncertain.volumes().any(),
                              m_OutputVolume);
    return true;
}

const char* CKernel::netOutputSet(const platform::MixerWebRequest& r) {
    if (m_pEmulator == nullptr) return "the X68000 is not running\n";
    SelectOutputVolume();
    if (!m_OutputVolume.selected()) return "no sound output\n";
    using R = platform::MixerWebRequest;
    m_OutputVolume.set(r.output == R::LEVEL ? r.dB : m_OutputVolume.level(), r.output == R::MUTE,
                       (uint32_t)(CTimer::GetClockTicks64() / (CLOCKHZ / 1000)));
    return nullptr;
}

bool CKernel::netMixerSet(int group, int dB) {
    if (m_pEmulator == nullptr) return false;
    setMixerVolume(group, dB);
    m_Mixer.changedElsewhere();
    return true;
}

// ---------------------------------------------------------------- 出力先の音量 (platform/output_volume.h。#805)

static constexpr u64 OUTPUT_NOTE_TICKS = (u64)platform::OSD_VOLUME_SEC * CLOCKHZ;

// 音を出し始める前に呼ぶ。ファイルがあるのに読めなければ false。そのときは読めるまでファイルを書き換えない
bool CKernel::LoadOutputVolume() {
    if (m_BootDrive == nullptr) return true;
    CString path, tmp;
    path.Format("%s/pix68k/volume.txt", m_BootDrive);
    tmp.Format("%s/pix68k/volume.new", m_BootDrive);
    u8* data = nullptr;
    unsigned size = 0;
    const FRESULT r = ReadWithFallback(path, tmp, data, size).result;
    const bool ok = r == FR_OK, none = r == FR_NO_FILE || r == FR_NO_PATH;
    const uint32_t now = (uint32_t)(CTimer::GetClockTicks64() / (CLOCKHZ / 1000));
    if (ok) m_OutputVolume.load((const char*)data, size, now);
    else if (none) m_OutputVolume.noFile(now);
    else if (m_OutputVolume.loaded()) // はじめの 1 回だけログに出す
        m_Logger.Write(FromMenu, LogWarning, "%s: cannot read (FRESULT %d); using the default volumes, and not writing it until it can be read",
                       (const char*)path, (int)r);
    delete[] data;
    if (ok || none) return true;
    m_OutputVolume.loadFailed();
    m_OutputVolumeRetryTicks = CTimer::GetClockTicks64() + 10 * CLOCKHZ;
    return false;
}

// SD カードに書くので、主ループからは WhileComposerPresents() の中で呼ぶ
void CKernel::SaveOutputVolume() {
    char text[platform::OutputVolumeTable::TEXT_MAX];
    unsigned n = (unsigned)m_OutputVolume.takeSave(text);
    if (n == 0) return;
    if (!m_OutputVolume.loaded()) {
        // いまの表だけを書くと、ほかの出力先の音量が消える。読めたら、変えた分を合わせて書く
        if (!LoadOutputVolume()) return;
        n = (unsigned)m_OutputVolume.takeSave(text);
        if (n == 0) return;
    }
    FRESULT r = FR_NOT_READY;
    if (m_BootDrive != nullptr) {
        CString path, tmp;
        path.Format("%s/pix68k/volume.txt", m_BootDrive);
        tmp.Format("%s/pix68k/volume.new", m_BootDrive);
        r = WriteFileReplacing(path, tmp, text, n);
    }
    if (r == FR_OK) {
        m_OutputVolume.saved();
        m_OutputVolumeReported = false;
        return;
    }
    m_OutputVolume.saveFailed();
    if (m_OutputVolumeReported) return;
    m_OutputVolumeReported = true;
    m_Logger.Write(FromMenu, LogWarning, "volume.txt: cannot save the output volume (FRESULT %d)", (int)r);
}

// いま音を出している出力先を選ぶ。音量を変える前にも呼ぶ (抜き差しした直後に、前の出力先の音量を変えないように)
void CKernel::SelectOutputVolume() {
    const char* key = m_BaseVolumeKey;
    bool quiet = false;
#if RASPPI >= 4
    if (m_UsbAudio.Playing()) {
        key = m_UsbAudio.VolumeKey();
        quiet = m_UsbAudio.QuietDefault();
    }
#endif
    m_OutputVolume.select(key, quiet);
}

// 主ループから毎回呼ぶ。USB の機器の音量は ServiceUsbAudio() が反映する
void CKernel::ServiceOutputVolume() {
    SelectOutputVolume();
    m_BaseVolume.setGain(m_OutputVolume.muted() ? 0 : platform::volumeGain16(m_OutputVolume.levelOf(m_BaseVolumeKey, false) * 256));
    // メニューを開いている間と、再起動を待っている間は書かない (閉じたあとか、再起動の前の CloseDiskFiles() で書く)
    if (m_pEmulator == nullptr || m_MenuActive || m_DeployHeld || netBusy()) return;
    // 起動のときに読めなかったら、10 秒ごとに 3 回まで読み直す (そのあとは、音量を変えて書く前だけ)
    if (!m_OutputVolume.loaded() && m_OutputVolumeRetries < 3 && CTimer::GetClockTicks64() >= m_OutputVolumeRetryTicks) {
        m_OutputVolumeRetries++;
        WhileComposerPresents([this] { LoadOutputVolume(); });
    }
    if (m_OutputVolume.saveDue((uint32_t)(CTimer::GetClockTicks64() / (CLOCKHZ / 1000)))) WhileComposerPresents([this] { SaveOutputVolume(); });
}

const char* CKernel::mixerOutputNote(int& dB) const {
    if (!m_OutputVolume.selected() || CTimer::GetClockTicks64() >= m_MixerNoteTicks) return nullptr;
    dB = m_OutputVolume.shown();
    const char* const key = m_OutputVolume.key();
    return strncmp(key, "usb", 3) == 0 ? "USB" : strcmp(key, "hdmi") == 0 ? "HDMI" : strcmp(key, "pwm") == 0 ? "PWM" : strcmp(key, "i2s") == 0 ? "I2S" : "null";
}

// キーボードの音量のホットキー (platform/volume_keys.h)。主ループから毎回呼ぶ。出力先の音量を変え、左下に短く出す。
// ミキサーの Master は変えない。設定メニューを開いている間と、X68000 を止めている間は受け付けない
void CKernel::ServiceVolumeKeys() {
    EnterCritical();
    const platform::VolumeKeyState::Input in = m_VolumeKeys.take(); // 受け付けない間に押した分は捨てる
    LeaveCritical();
    if (m_pEmulator == nullptr || netBusy() || m_DeployHeld || m_pEmulator->paused()) {
        m_VolumeRepeat.stop();
        return;
    }
    const uint32_t now = (uint32_t)(CTimer::GetClockTicks64() / (CLOCKHZ / 1000));
    const platform::VolumeKeyRepeat::Action a = m_VolumeRepeat.update(in, now);
    if (!a.any()) return;
    SelectOutputVolume();
    if (!m_OutputVolume.selected()) return; // 音を出していない
    m_OutputVolume.apply(a, now);
    if (m_Mixer.isOpen()) m_MixerNoteTicks = CTimer::GetClockTicks64() + OUTPUT_NOTE_TICKS; // 棒と同じ場所なので、見出しの行に出す
    else ShowVolume(m_OutputVolume.shown());
}

// ミキサーを閉じた (割り込みを止めて呼ぶ)。押したままのキー、ボタンと方向は、一度離すまで X68000 に送らない
void CKernel::ClosedMixer() {
    m_MenuKeys.closed(m_LastMods);
    ClosedPadMenu();
    m_MenuKeyHead = m_MenuKeyTail = 0;
    m_MixerActive = false;
}

// ---------------------------------------------------------------- ゲームパッドのボタンの並びを決める (platform/pad_setup.h。#379)

// 2 つの枠のゲームパッドの、USB の ID と最後の生の値
void CKernel::CollectPads(platform::PadSetup::Pad pads[platform::PadSetup::PADS]) {
    for (int s = 0; s < platform::PadSetup::PADS; s++) {
        EnterCritical();
        CUSBGamePadDevice* pad = m_pGamePad[s];
        if (pad != nullptr) {
            // 主ループの UpdateUsbDevices() のほかに、つなぎ直しを数える値。0 にはならない
            pads[s].id = (uint32_t)m_PadAttachTicks[s] | 1u;
            pads[s].iface = pad->GetInterfaceNumber();
            CUSBDevice* dev = pad->GetDevice();
            const TUSBDeviceDescriptor* desc = dev ? dev->GetDeviceDescriptor() : nullptr;
            if (desc != nullptr) {
                pads[s].vid = desc->idVendor;
                pads[s].pid = desc->idProduct;
            }
            pads[s].valid = m_PadRawValid[s];
            pads[s].direction = m_PadDirection[s];
            pads[s].raw = m_PadRaw[s];
        }
        LeaveCritical();
    }
}

// 主ループから毎回呼ぶ。X68000 は動かしたまま、生の値とキーを見て、画面の文字が変わったら写す役のコアに渡す
void CKernel::ServicePadSetup() {
    if (m_pEmulator == nullptr || !m_PadSetupActive) return;
    const u64 ticks = CTimer::GetClockTicks64();
    const uint32_t now = (uint32_t)(ticks / (CLOCKHZ / 1000));
    platform::PadSetup::Pad pads[platform::PadSetup::PADS];
    CollectPads(pads);
    if (!m_PadSetup.isOpen()) {
        m_PadSetup.openFor(m_PadSetupSlot, pads, now); // -1 なら、選ぶところから
        m_PadSetupSlot = -1;
        m_PadSetupTicks = 0;
        WhileComposerPresents([&] { m_Logger.Write(FromMenu, LogNotice, "gamepad setup opened"); });
    }
    for (int u; m_PadSetup.isOpen() && (u = PopMenuKey()) >= 0;) m_PadSetup.key((u8)u, now);
    m_PadSetup.update(pads, now);
    if (m_PadSetup.takeSave()) {
        const char* error = nullptr;
        const int slot = m_PadSetup.slot();
        WhileComposerPresents([&] { error = SavePadMap(m_PadSetup.map(), slot); });
        m_PadSetup.saved(error, (uint32_t)(CTimer::GetClockTicks64() / (CLOCKHZ / 1000)));
    }
    if (m_DeployHeld || m_pEmulator->paused()) m_PadSetup.close();
    if (m_PadSetup.isOpen() && m_PadSetupTicks != 0 && ticks - m_PadSetupTicks < CLOCKHZ / 10) return;
    m_PadSetupTicks = ticks;
    platform::MixerView view;
    if (m_PadSetup.isOpen()) {
        view.open = platform::MixerView::PANEL_TEXT;
        static_assert(platform::PadSetup::ROWS == platform::MIXER_ROWS && platform::PadSetup::COLS == platform::MIXER_COLS,
                      "the panel of the gamepad setup");
        m_PadSetup.text(view.text, pads);
    }
    if (!PublishPanel(view)) m_PadSetup.close();
    if (!m_PadSetup.isOpen()) {
        EnterCritical();
        ClosedPadSetup();
        LeaveCritical();
        m_MsgRedraw = true; // X68000 が止まっていれば、最後の画面を写し直して消す (ServiceMessage())
        WhileComposerPresents([&] { m_Logger.Write(FromMenu, LogNotice, "gamepad setup closed"); });
    }
}

// 設定の画面を閉じた (割り込みを止めて呼ぶ)。押したままのものは、一度離すまで X68000 に送らない
void CKernel::ClosedPadSetup() {
    m_MenuKeys.closed(m_LastMods);
    ClosedPadMenu();
    m_MenuKeyHead = m_MenuKeyTail = 0;
    m_PadSetupActive = false;
}

// map を /pix68k/pads.txt に書き、書けたら枠 slot のゲームパッドに当てて nullptr を返す。だめなら画面に出す理由 (28 字まで)
const char* CKernel::SavePadMap(const platform::PadMap& map, int slot) {
    if (slot < 0 || !m_PadMaps.canAdd(map)) {
        m_Logger.Write(FromMenu, LogWarning, "pads.txt: too many gamepads; not saved");
        return "pads.txt is full (32 pads)";
    }
    CString txt, tmp;
    txt.Format("%s/pix68k/pads.txt", m_BootDrive);
    tmp.Format("%s/pix68k/pads.new", m_BootDrive);
    u8* old = nullptr;
    unsigned oldSize = 0;
    FRESULT r = ReadWithFallback(txt, tmp, old, oldSize).result;
    if (r != FR_OK && r != FR_NO_FILE && r != FR_NO_PATH) {
        // 読めないまま書くと、ほかの機種の行が消える
        m_Logger.Write(FromMenu, LogWarning, "%s: cannot read (FRESULT %d); not saved", (const char*)txt, (int)r);
        return "cannot read pads.txt";
    }
    const size_t cap = (size_t)oldSize + platform::PAD_LINE_MAX + 5;
    char* buf = new char[cap];
    const size_t n = buf != nullptr ? platform::upsertPadLine((const char*)old, oldSize, map, buf, cap) : 0;
    delete[] old;
    if (n == 0) {
        const char* why = buf == nullptr ? "not enough memory" : "cannot make the line";
        delete[] buf;
        m_Logger.Write(FromMenu, LogWarning, "%s: %s; not saved", (const char*)txt, why);
        return why;
    }
    MakeBootDir();
    bool unknown = false;
    r = WriteFileReplacing(txt, tmp, buf, (unsigned)n, &unknown);
    delete[] buf;
    if (r != FR_OK) {
        m_Logger.Write(FromMenu, LogWarning, "%s: write failed (FRESULT %d)", (const char*)txt, (int)r);
        return unknown ? platform::SAVE_UNKNOWN_TEXT : "cannot write pads.txt";
    }
    char line[platform::PAD_LINE_MAX + 1];
    platform::formatPadLine(map, line, sizeof line);
    m_Logger.Write(FromMenu, LogNotice, "gamepad layout saved to %s: %s", (const char*)txt, line);
    // USB の割り込みが読むので、割り込みを止めて差し替える。押したままのボタンを新しい並びで数え直す (閉じるときに隠すため)
    EnterCritical();
    m_PadMaps.add(map);
    for (int s = 0; s < 2; s++) {
        CUSBGamePadDevice* pad = m_pGamePad[s];
        if (pad == nullptr) continue;
        CUSBDevice* dev = pad->GetDevice();
        const TUSBDeviceDescriptor* desc = dev ? dev->GetDeviceDescriptor() : nullptr;
        if (desc == nullptr) continue;
        const platform::PadMap* found = m_PadMaps.find(desc->idVendor, desc->idProduct, pad->GetInterfaceNumber());
        if (found == nullptr || (s != slot && found == m_PadMap[s] && !found->sameKey(map))) continue;
        m_PadMap[s] = found;
        if (m_PadLayout[s] != nullptr) { // 表の並びはもう使わない
            const platform::PadTraits traits = platform::padTraits(desc->idVendor, m_PadKnown[s], nullptr);
            m_PadSony[s] = traits.sony;
            m_PadNintendo[s] = traits.nintendo;
            m_PadSticks[s] = traits.sticks;
        }
        m_PadLayout[s] = nullptr;
        // pads.txt の割り当てがあるゲームパッドは、サイバースティックに使わない。次のレポートで決め直すまで、
        // 前の判定でアナログの値を渡さないようにする (メニューを閉じたときの ResumeCyberStick())。
        // USB の CYBER STICK (#591) は、割り当てがあってもサイバースティックに使う
        m_CyberEligible[s] = m_Settings.joy[s] == platform::JOY_CYBER && m_PadCyberUsb[s];
        m_CyberLive[s] = false;
        ReleaseAnalogStick(s);
        m_PadReset[s].reset();
        if (!m_PadRawValid[s]) continue;
        const int hat0 = m_PadRaw[s].nhats > 0 ? m_PadHat[s].decode(m_PadRaw[s].hats[0]) : 8;
        const platform::GamePadInput in = platform::applyPadMap(*found, m_PadRaw[s], hat0);
        u8 out = 0, events[platform::PadMenuInput::MAX_EVENTS];
        int nEvents = 0;
        m_PadReset[s].update(in.known, in.buttons, CTimer::GetClockTicks64() / (CLOCKHZ / 1000));
        m_PadMenu[s].update(in.known, in.buttons, platform::joystickBits(in), true, out, events, nEvents);
        m_PadMenu[s].forgetHeld();
    }
    LeaveCritical();
    return nullptr;
}

// 音量だけを保存する (起動の組み合わせで動いていれば組み合わせのファイル、でなければ pix68k.cfg) (m_Settings のほかの項目は、メニューで変えてまだ保存していないかもしれない)
bool CKernel::saveMixerVolumes() {
    platform::Settings s = m_FileSettings;
    memcpy(s.volume, m_Settings.volume, sizeof s.volume);
    return SaveConfig(s, true);
}

// ---------------------------------------------------------------- MenuHost (X68000 は止まっている)

// 起動したドライブの / の下のフォルダ dir (pix68k/games/ など) にあるイメージとフォルダの一覧
// (メニューの一覧を開いたときと、フォルダを出入りしたときだけ)
bool CKernel::listFiles(platform::MenuFileKind kind, const char* dir, platform::MenuFileList& list) {
    CString root;
    root.Format("%s", m_BootDrive);
    return platform::menuListFatDir(root, dir, kind, list, dir[0] == 0);
}

bool CKernel::insertDisk(int drive, const char* name, platform::MenuText& msg) {
    if (name[0] == 0) {
        // 書き戻せなければ取り出さない (書いた内容を捨てないように)。続けてもう一度取り出しを選んだら、書き戻さずに取り出す
        // (SD カードに空きがないときなどに抜けられるように)
        if (!EjectDisk(drive, m_Discard.confirmed())) {
            msg.add("cannot write back FD").add((long)drive).add("; eject again to discard");
            m_Discard.arm(platform::MENU_ACTION_EJECT + drive);
            return false;
        }
        m_Settings.fd[drive][0] = 0;
        m_Logger.Write(FromMenu, LogNotice, "fd%d: ejected", drive);
        return true;
    }
    // 置き換えの一時ファイル (.new、.part、.old) はつながない。ネットワークの口が書いている途中の <名前>.part を
    // X68000 が使い、受け取りを捨てるときに消してしまわないように (一覧にも出さないが、ここでも断る)
    if (platform::isReplaceTempName(name)) {
        msg.add("cannot use a temporary file: ").add(name);
        return false;
    }
    // 読めなければ、入っているディスクはそのまま (LoadDisk() は読めてから入れ替える)。
    // ただし、USB-FDD から読んだディスクが入っているドライブに USB-FDD を読み直すときは、先に取り出すので
    // (LoadRealFloppy()。同じバッファに読むため)、読めなければドライブは空になる
    if (!LoadDisk(drive, name, true)) {
        // 読めないか、入っているディスクを書き戻せなかった (どちらかはログに出る)
        msg.add("cannot change to ").add(name);
        return false;
    }
    platform::copyString(m_Settings.fd[drive], sizeof m_Settings.fd[drive], name);
    return true;
}

bool CKernel::diskEjected(int drive) {
    return m_pEmulator->machine().fdc().softEjected(drive);
}

void CKernel::resetMachine() {
    // リセットしてもイメージはメモリに残るので、書けなくても続ける (あとで書き直す)
    FlushDisks();
    m_pEmulator->machine().powerOn();
    HoldPadSave();
    // hdmi_rate=auto: 動かし始めて最初のフレームを終えるまで、リセットの前の画面モードの周期を見せない。主ループの
    // 1 周の中で止めて動かし始める経路 (ゲームパッドからのリセット) でも、落ち着いた時間を数え直させる
    m_pEmulator->forgetX68kFramePeriod();
    m_HdmiRate.wasPaused = true;
    m_Logger.Write(FromMenu, LogNotice, "reset");
}

static void StatePath(CString& path, const char* drive, int slot, const char* ext = "p68") {
    path.Format("%s/pix68k/state%d.%s", drive, slot, ext);
}

// X68000 を止めている間に、スロットに保存する。書くのに失敗しても前のステートが残るよう、state<N>.new に書き終えてから
// 置き換え、上書きする前のステートを state<N>.bak に残す (platform/state_files.h)
// ステートの置き場は、確保したら使い回す (Circle は 512KB を超えるブロックを解放しても使い回さないので、保存と読み込みのたびに
// 確保するとメモリが減っていく)。確保したあとに、ヒープにこれだけ残す
// (イメージのキャッシュが残す 32MB (machine_run.cpp の kHeapReserve) は、こういう確保のための分。保存のあとにも 32MB を求めると、
// 大きなイメージをつないでいるときに保存できなくなるので、USB の確保などに要る分だけを残す)
static const unsigned kStateKeep = 8u * 1024 * 1024;
static const unsigned kUndoKeep = 32u * 1024 * 1024; // Undo last load の分。足りなければ、戻せないだけ

platform::StateSave CKernel::SaveStateSlot(int slot) {
    platform::StateSave out;
    const u64 t0 = CTimer::GetClockTicks64();
    x68k::Machine& m = m_pEmulator->machine();
    if (m.fuk()) {
        out.result = platform::StateSave::FUK;
        m_Logger.Write(FromMenu, LogWarning, "state %d: states cannot be saved with FUK", slot);
        return out;
    }
    // ステートにディスクの中身は入らないので、イメージのファイルを今の内容にしておく
    out.disksUnwritten = !FlushDisks();
    const u64 t1 = CTimer::GetClockTicks64();
    if (!MakeState(m_StateWork, kStateKeep)) {
        out.result = platform::StateSave::NO_MEMORY;
        m_Logger.Write(FromMenu, LogWarning, "state %d: not saved", slot);
        return out;
    }
    const unsigned n = m_StateWork.size;
    const u64 t2 = CTimer::GetClockTicks64();
    WriteStateFile(slot, m_StateWork.data, n, out);
    const unsigned ms = CLOCKHZ / 1000;
    if (out.result == platform::StateSave::OK)
        m_Logger.Write(FromMenu, LogNotice, "state saved to %s/pix68k/state%d.p68 (%u bytes; disks %u ms, state %u ms, write %u ms)",
                       m_BootDrive, slot, n, (unsigned)((t1 - t0) / ms), (unsigned)((t2 - t1) / ms),
                       (unsigned)((CTimer::GetClockTicks64() - t2) / ms));
    return out;
}

bool CKernel::saveState(int slot, platform::MenuText& msg) {
    const platform::StateSave r = SaveStateSlot(slot);
    platform::stateSaveText(r, slot, msg);
    return r.result == platform::StateSave::OK;
}

bool CKernel::ReserveState(StateBuffer& b, unsigned size, unsigned keep) {
    if (size <= b.cap) return true;
    b.size = 0;
    // 次に少し大きくなっても確保し直さないよう、余分に取る。確保に失敗すると Circle は全体を止めるので、先に空きを見る
    const unsigned MB = 1024 * 1024, wide = (size + size / 4 + MB - 1) / MB * MB;
    const size_t freeBytes = CMemorySystem::Get()->GetHeapFreeSpace(HEAP_LOW);
    const size_t room = freeBytes > keep + 4096u ? freeBytes - keep - 4096u : 0;
    const unsigned cap = wide >= size && wide <= room ? wide : size <= room ? size : 0;
    if (cap == 0) return false;
    delete[] b.data;
    b.data = new u8[cap];
    b.cap = b.data != nullptr ? cap : 0;
    return b.data != nullptr;
}

// いまの X68000 のステートを b に作る。X68000 を止めている間に呼ぶ
bool CKernel::MakeState(StateBuffer& b, unsigned keep) {
    b.size = 0;
    x68k::Machine& m = m_pEmulator->machine();
    if (m.fuk()) return false;
    m_pEmulator->prepareSave();
    const size_t need = x68k::stateSize(m);
    size_t n = 0;
    if (need > 0x7fffffffu || !ReserveState(b, (unsigned)need, keep) || !x68k::saveState(m, b.data, b.cap, n)) {
        m_Logger.Write(FromMenu, LogWarning, "cannot make a state in memory (%u bytes)", (unsigned)need);
        return false;
    }
    b.size = (unsigned)n;
    return true;
}

// ステートのファイルを m_StateWork に読む
FRESULT CKernel::ReadStateFile(const char* path) {
    m_StateWork.size = 0;
    FIL f;
    FRESULT r = f_open(&f, path, FA_READ | FA_OPEN_EXISTING);
    if (r != FR_OK) return r;
    const FSIZE_t size = f_size(&f);
    UINT got = 0;
    if (size == 0 || size > 0x7fffffffu) r = FR_INT_ERR;
    else if (!ReserveState(m_StateWork, (unsigned)size, kStateKeep)) r = FR_NOT_ENOUGH_CORE;
    else if ((r = f_read(&f, m_StateWork.data, (UINT)size, &got)) == FR_OK && got != size) r = FR_INT_ERR;
    f_close(&f);
    if (r == FR_OK) m_StateWork.size = (unsigned)size;
    return r;
}

bool CKernel::loadState(int slot, platform::MenuText& msg) {
    // 置き換えの途中で止まったときは .new だけが、控えとの入れ替えの途中で止まったときは .swp だけが残っている
    // (platform/state_files.h。前の名前がないときだけ、次を読む)
    CString path;
    FRESULT r = FR_NO_FILE;
    static const char* const kExt[] = {"p68", "new", "swp"};
    for (const char* ext : kExt) {
        StatePath(path, m_BootDrive, slot, ext);
        r = ReadStateFile(path);
        if (r != FR_NO_FILE && r != FR_NO_PATH) break;
    }
    if (r != FR_OK) {
        if (r == FR_NO_FILE || r == FR_NO_PATH) msg.add("no state ").add((long)slot);
        else if (r == FR_NOT_ENOUGH_CORE) msg.add("not enough memory for state ").add((long)slot);
        else msg.add("cannot read state ").add((long)slot);
        return false;
    }
    // 読めると分かってから、Undo last load の分を替える (読めなければ、前の分を残す)
    const char* error = nullptr;
    if (!x68k::checkState(m_pEmulator->machine(), m_StateWork.data, m_StateWork.size, error)) {
        m_Logger.Write(FromMenu, LogWarning, "%s: not loaded: %s", (const char*)path, error ? error : "?");
        msg.add(error ? error : "cannot load state");
        return false;
    }
    // 読み込む前の X68000 を覚えておく。メモリが足りなければ、覚えずに読み込んで知らせる
    const u64 t0 = CTimer::GetClockTicks64();
    const bool undo = MakeState(m_StateUndo, kUndoKeep);
    if (undo)
        m_Logger.Write(FromMenu, LogNotice, "kept the running X68000 for Undo last load (%u bytes, %u ms)", m_StateUndo.size,
                       (unsigned)((CTimer::GetClockTicks64() - t0) / (CLOCKHZ / 1000)));
    if (!ApplyState(m_StateWork, path, msg)) return false;
    msg.add("state ").add((long)slot).add(undo ? " loaded" : " loaded; no memory for undo");
    if (!undo) m_PadSaveMsg = netMessage(platform::kNoLoadUndo, strlen(platform::kNoLoadUndo), platform::STATE_MESSAGE_SEC);
    return true;
}

bool CKernel::undoLoad(platform::MenuText& msg) {
    if (m_StateUndo.size == 0) {
        msg.add("no load to undo");
        return false;
    }
    const char* error = nullptr;
    if (!x68k::checkState(m_pEmulator->machine(), m_StateUndo.data, m_StateUndo.size, error)) {
        msg.add(error ? error : "cannot load state");
        return false;
    }
    MakeState(m_StateWork, kStateKeep); // もう一度選べば、戻す前に戻る (作れなければ、戻すだけ)
    if (!ApplyState(m_StateUndo, "memory (undo last load)", msg)) return false;
    const StateBuffer t = m_StateUndo;
    m_StateUndo = m_StateWork;
    m_StateWork = t;
    msg.add("load undone");
    return true;
}

// b は x68k::checkState() で確かめてあること
bool CKernel::ApplyState(const StateBuffer& b, const char* path, platform::MenuText& msg) {
    const char* error = nullptr;
    const bool ok = x68k::loadCheckedState(m_pEmulator->machine(), b.data, b.size, error);
    if (!ok) {
        m_Logger.Write(FromMenu, LogWarning, "%s: not loaded: %s", path, error ? error : "?");
        msg.add(error ? error : "cannot load state");
        return false;
    }
    const bool scsiViewUnknown = x68k::stateScsiViewUnknown(m_pEmulator->machine(), b.data);
    m_pEmulator->resyncAfterLoad();
    HoldPadSave();
    m_Logger.Write(FromMenu, LogNotice, "state loaded from %s", path);
    if (scsiViewUnknown) m_Logger.Write(FromMenu, LogNotice, "%s%s", x68k::STATE_SCSI_VIEW_NOTE, x68k::STATE_SCSI_VIEW_HINT);
    return true;
}

bool CKernel::saveSettings(const platform::Settings& s, platform::MenuText& msg) {
    const bool flushed = FlushDisks();
    if (!SaveConfig(s)) {
        msg.add(m_SaveUnknown ? platform::SAVE_UNKNOWN_TEXT : "cannot write pix68k.cfg");
        return false;
    }
    if (!flushed) msg.add("settings saved; disks not written");
    return true;
}

// 「Save settings」の「新しく保存」(#696)。動いている組み合わせ (なければ pix68k.cfg) の中身を写して pix68k-<name>.cfg を作り、
// それを動いている組み合わせにする。手順は platform/boot_profile.h の saveAsProfile()
bool CKernel::saveSettingsAs(const platform::Settings& s, const char* name, const char* title, bool replace, platform::MenuText& msg) {
    // 動いている組み合わせと同じ名前 (FAT は大文字と小文字を区別しない) なら、上書きと同じ
    if (m_Profile[0] != 0 && platform::profile_detail::equalNoCase(name, m_Profile)) return saveSettings(s, msg);
    struct {
        CKernel& k;
        const char* name;
        bool replace;
        bool load(const char* profile, platform::ConfigText& t) {
            char file[64] = "pix68k.cfg", tmp[64] = "pix68k.new";
            if (profile != nullptr && (!platform::profileFileName(profile, file, sizeof file) || !platform::profileFileName(profile, tmp, sizeof tmp, true)))
                return false;
            return k.LoadSavedConfigText(file, tmp, t);
        }
        bool loadBase(platform::ConfigText& t) { return load(nullptr, t); }
        bool loadCurrent(platform::ConfigText& t) { return load(k.m_Profile, t); }
        bool prepareProfile(const platform::ConfigText& t) { return k.PrepareProfileFile(t); }
        platform::CommitResult commitProfile() { return k.CommitProfileFile(name, replace); }
        void discardProfile() { k.DiscardProfileFile(); }
        bool writeBase(const platform::ConfigText& t) { return k.WriteConfigText("pix68k.cfg", "pix68k.new", t); }
        bool choose() { return k.WriteProfileChoice(name, false); }
    } ops = {*this, name, replace};
    const bool flushed = FlushDisks();
    const platform::ProfileSave r = platform::saveAsProfile(ops, m_Profile[0] == 0, title, s, m_FileSettings, platform::Settings(), &m_FileUncertain);
    // pix68k.cfg に新しい値が入ったかもしれない (SaveConfig() と同じ)
    if (r == platform::ProfileSave::BASE_LEFT || r == platform::ProfileSave::UNKNOWN) m_FileUncertain.addDifferent(s, m_FileSettings);
    switch (r) {
    case platform::ProfileSave::OK:
    case platform::ProfileSave::CHOICE_FAILED: break;
    case platform::ProfileSave::NOT_READ: msg.add("cannot read the settings file; not saved"); return false;
    case platform::ProfileSave::BAD_VALUE: msg.add("cannot write a value (# in a name?); not saved"); return false;
    case platform::ProfileSave::PROFILE_FAILED: msg.add("not saved; cannot write pix68k-").add(name).add(".cfg"); return false;
    case platform::ProfileSave::BASE_FAILED: msg.add("not saved; cannot write pix68k.cfg"); return false;
    case platform::ProfileSave::BASE_LEFT: msg.add("not saved; pix68k.cfg may have changed"); return false;
    case platform::ProfileSave::UNKNOWN: msg.add(platform::SAVE_UNKNOWN_TEXT); return false;
    }
    // ファイルは書けたので、これからの保存は新しいほうに書く
    platform::copyString(m_Profile, sizeof m_Profile, name);
    m_FileSettings = s;
    m_FileUncertain = platform::SettingKeySet();
    m_HasProfiles = true;
    m_Logger.Write(FromMenu, LogNotice, "now using profile %s", m_Profile);
    if (r == platform::ProfileSave::CHOICE_FAILED) msg.add(m_SaveUnknown ? "saved, but cannot check profile.sel" : "saved, but cannot write profile.sel");
    else m_ProfileChoice.setSaved(name);
    if (!flushed) msg.add(msg.str()[0] ? "; " : "saved; ").add("disks not written");
    return true;
}

// 再起動の前にディスクと SRAM を書き戻す (platform/menu_restart.h)
bool CKernel::FlushForRestart(int action, const char* again, platform::MenuText& msg) {
    struct {
        CKernel& k;
        bool ok;
        bool flushDisks() { return ok = k.FlushDisks(); }
        bool flushSram() {
            if (!k.m_pEmulator->machine().sramDirty() && k.m_pEmulator->pendingSram() == nullptr) return true;
            if (!k.SaveSram(k.m_pEmulator->machine().sram())) return ok = false;
            // 書けたので、書き戻しを待っているものはなくなった (待っていた写しは、いまの中身か、それより古い)。もう一度選んだときと
            // CloseMenu() で、同じ中身をもう 1 つの控えにも書いて、1 つ前の控えをなくさないように。X68000 は止まっている
            k.m_pEmulator->machine().clearSramDirty();
            k.m_pEmulator->sramSaved();
            return true;
        }
    } ops = {*this, true};
    if (!platform::flushForRestart(ops, m_Discard, action, again, msg)) return false;
    if (!ops.ok) m_Logger.Write(FromMenu, LogWarning, "restarting without writing back disks or SRAM");
    return true;
}

bool CKernel::restart(const platform::Settings& s, platform::MenuText& msg) {
    if (!FlushForRestart(platform::MENU_ACTION_RESTART, "Restart", msg)) return false;
    if (!SaveConfig(s)) {
        msg.add(m_SaveUnknown ? platform::SAVE_UNKNOWN_TEXT : "cannot write pix68k.cfg");
        return false;
    }
    msg.add("restarting");
    return true;
}

// 起動の組み合わせの一覧 (起動時のメニューと同じ ListProfiles())。X68000 は止まっていて、読むのはコア 0 だけ
bool CKernel::listProfiles(platform::ProfileList& list) {
    const u64 t0 = CTimer::GetClockTicks64();
    const bool ok = ListProfiles(list);
    m_Logger.Write(FromMenu, LogNotice, "%d boot profile(s) listed in %u ms", list.count(),
                   (unsigned)((CTimer::GetClockTicks64() - t0) / (CLOCKHZ / 1000)));
    return ok;
}

// 設定メニューの「Boot profile」。restart() と同じく、ディスクと SRAM を書き戻し、設定を (動いている組み合わせに) 保存してから
// 再起動する。profile.sel は POST /reboot?profile= と同じく once 付きで書く (次の起動はメニューを出さず、前回の選択として残る)。
// 順番は platform/menu_restart.h の prepareProfileRestart()。save が false なら設定は書かない (試しに変えた設定を捨てて切り替える)
bool CKernel::restartWithProfile(const platform::Settings& s, const char* name, bool save, platform::MenuText& msg) {
    struct {
        CKernel& k;
        const platform::Settings& s;
        const char* name;
        bool save;
        platform::MenuText& msg;
        bool exists() { return name[0] == 0 || k.ProfileFileExists(name); }
        bool flush() { return k.FlushForRestart(save ? platform::MENU_ACTION_PROFILE : platform::MENU_ACTION_PROFILE_DISCARD, "Yes", msg); }
        bool saveSettings() { return !save || k.SaveConfig(s); }
        bool choose() { return k.RequestBootProfile(name, "chosen in the settings menu") == platform::ProfileRequest::OK; }
    } ops = {*this, s, name, save, msg};
    switch (platform::prepareProfileRestart(ops)) {
    case platform::ProfileRestart::OK: break;
    case platform::ProfileRestart::NOT_FLUSHED: return false; // 理由は flushForRestart() が書いた
    case platform::ProfileRestart::NOT_FOUND: msg.add("not found: pix68k-").add(name).add(".cfg"); return false;
    case platform::ProfileRestart::SETTINGS_FAILED: msg.add(m_SaveUnknown ? platform::SAVE_UNKNOWN_TEXT : "cannot write the settings; not restarted"); return false;
    case platform::ProfileRestart::CHOICE_FAILED: msg.add(m_ProfileChoice.pending() ? "cannot check profile.sel; not restarted" : "cannot write profile.sel; not restarted"); return false;
    }
    m_ProfileRestart = true;
    msg.add("restarting with ").add(name[0] ? name : "pix68k.cfg");
    return true;
}
