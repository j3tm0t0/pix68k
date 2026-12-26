// 数値演算プロセッサボードの状態の保存と復元。
//
// 版 30 (STATE_FPU_CHIP) からは、yac68k の Mc68881State のメンバを順に並べる。
// 版 29 までは、応答の値と、受け渡すデータの長さで手順を表す別の並びだった。読むときは Mc68881State に直し、手順の途中でも
// 続きから動くようにする。この並びで書くときは、いつも手順の途中ではない状態として書く。
//
// loadState() は、全体を CHECK で確かめてから LOAD で読む。読めないファイルは CHECK で断り、ボードは LOAD のときだけ変える。
#include "x68k/fpu_board.h"

#include "x68k/state.h"

namespace x68k {

namespace {

using m68k::Mc68881;
using m68k::Mc68881State;

constexpr uint32_t CHIP_TAG = 0x36383831; // "6881"。どの版でも同じ

// ---------------------------------------------------------------- 版 30 からの並び

static_assert(Mc68881State::VERSION == 1, "Mc68881State のメンバが変わった。transferChip() と state.h の版を直すこと");

void transferNumber(StateIO& s, m68k::FpuExtended& x) {
    s.loc(x.signExp);
    s.loc(x.mant);
}

// メンバを 1 つずつ、mc68881.h と fpu_state.h で宣言されている順に読み書きする (yac68k の docs/compatibility.md の
// 「Storing a state」)。203 バイトのうち、タグを除いた 199 バイト
void transferChip(StateIO& s, Mc68881State& c) {
    s.loc(c.version);
    s.loc(c.fpu.version);
    for (m68k::FpuExtended& x : c.fpu.fp) transferNumber(s, x);
    s.loc(c.fpu.fpcr);
    s.loc(c.fpu.fpsr);
    s.loc(c.fpu.fpiar);
    transferNumber(s, c.fpu.exceptional);
    s.loc(c.fpu.pending);
    s.loc(c.fpu.used);
    uint8_t model = (uint8_t)c.model;
    s.loc(model);
    c.model = (m68k::FpuModel)model;
    s.loc(c.phase);
    s.loc(c.longs);
    s.loc(c.registers);
    s.loc(c.vector);
    s.loc(c.address);
    s.loc(c.word);
    s.loc(c.primitive);
    s.loc(c.restore);
    s.loc(c.dn);
    for (uint32_t& v : c.data) s.loc(v);
    s.loc(c.fpsr);
    s.loc(c.frameLongs);
    for (uint32_t& v : c.frame) s.loc(v);
    s.loc(c.clocks);
    s.loc(c.waitClocks);
    s.loc(c.written);
    s.loc(c.moved);
}

// ---------------------------------------------------------------- 版 29 までの並び

constexpr int BUFFER_SIZE = 180;    // busy のフレームの大きさ
constexpr int OPERANDS_MAX = 96;    // FMOVEM で FP0〜FP7 を全部受け渡すとき
constexpr int IDLE_FRAME_SIZE = 24; // idle のフレームの大きさ (UM 図 6-4)
constexpr uint16_t NULL_RESPONSE = 0x0802; // 手順の途中ではないときの応答 (UM 表 7-7)

// 手順の段階
enum Step : uint8_t {
    STEP_NONE,          // 受け渡しの途中ではない
    STEP_RECEIVE,       // オペランドレジスタに書かれるのを待っている
    STEP_SEND,          // オペランドレジスタが読まれるのを待っている
    STEP_DATA_REGISTER, // k ファクタか FMOVEM の動的なリストを待っている
    STEP_SELECT,        // レジスタ選択レジスタが読まれるのを待っている
    STEP_SAVE,          // FSAVE のフレーム。最後のロングワードから先に読まれる
    STEP_RESTORE,       // FRESTORE のフレーム
    STEP_COUNT
};

// STEP_RECEIVE で受けているもの
enum Content : uint8_t { CONTENT_OPERAND, CONTENT_CONTROL, CONTENT_FP_REGISTERS, CONTENT_COUNT };

struct Layout29 {
    m68k::FpuExtended fp[8];
    uint32_t fpcr, fpsr, fpiar;
    uint8_t unused;           // 1: リセットのあと、まだ命令を実行していない
    uint8_t pending;          // 1: 例外をまだ応答で知らせていない
    uint8_t reported;         // 1: 例外を知らせたあと (使わない)
    uint32_t idleFrame[6];    // 例外が起きたときの idle のフレーム (フォーマット語の次から)
    uint16_t responses[3];    // 応答レジスタが次から順に返す値。2 番目からは、0 ならない
    uint16_t command;         // 最後のコマンド語
    uint8_t step;             // Step
    uint8_t content;          // Content
    uint8_t list;             // レジスタのリスト
    uint16_t lastResponse;    // 全部読まれたあとの応答
    uint16_t restore;         // リストアレジスタの値
    int32_t length;           // 受け渡すデータの長さ (バイト)
    int32_t done;             // そのうち済んだ長さ
    uint32_t addressHigh;     // 命令アドレスレジスタの上位の語
    uint8_t buffer[BUFFER_SIZE]; // オペランドレジスタを通る順のバイト
};

void transferLayout29(StateIO& s, Layout29& f) {
    for (m68k::FpuExtended& x : f.fp) {
        uint8_t padding[6] = {};
        s.loc(x.signExp);
        s.local(padding, sizeof padding);
        s.loc(x.mant);
    }
    s.loc(f.fpcr);
    s.loc(f.fpsr);
    s.loc(f.fpiar);
    s.loc(f.unused);
    s.loc(f.pending);
    s.loc(f.reported);
    for (uint32_t& v : f.idleFrame) s.loc(v);
    for (uint16_t& v : f.responses) s.loc(v);
    s.loc(f.command);
    s.loc(f.step);
    s.loc(f.content);
    s.loc(f.list);
    s.loc(f.lastResponse);
    s.loc(f.restore);
    s.loc(f.length);
    s.loc(f.done);
    s.loc(f.addressHigh);
    s.local(f.buffer, sizeof f.buffer);
}

bool readable(const Layout29& f) {
    if (f.unused > 1 || f.pending > 1 || f.reported > 1) return false;
    if (f.step >= STEP_COUNT || f.content >= CONTENT_COUNT) return false;
    if (f.length < 0 || f.length > BUFFER_SIZE || f.done < 0 || f.done > f.length) return false;
    switch (f.step) {
    case STEP_RECEIVE:
    case STEP_SEND:
    case STEP_DATA_REGISTER: return f.length <= OPERANDS_MAX;
    case STEP_SAVE:
    case STEP_RESTORE: return f.length == IDLE_FRAME_SIZE || f.length == BUFFER_SIZE;
    default: return true;
    }
}

// Mc68881State::phase の値。mc68881.h の Mc68881::Phase (private) の宣言の順の番号で、Mc68881State::VERSION が 1 の間は
// 変わらない
enum ChipPhase : uint8_t {
    PHASE_IDLE = 0,
    PHASE_RELEASE = 1,
    PHASE_EXCEPTION = 2,
    PHASE_COMMAND = 3,
    PHASE_CONDITION = 4,
    PHASE_REQUEST = 6,
    PHASE_REGISTER = 7,
    PHASE_SELECT = 8,
    PHASE_TRANSFER_IN = 9,
    PHASE_TRANSFER_OUT = 10,
    PHASE_SAVE_FRAME = 11,
    PHASE_RESTORE_FRAME = 12
};

bool within(uint16_t v, uint16_t first, uint16_t last) { return v >= first && v <= last; }

// コマンド語の上位 3 ビット (UM 7.5.1 の OPCLASS)
enum CommandClass { MEMORY_TO_FP = 2, FP_TO_MEMORY = 3, CONTROL_TO_MEMORY = 5, FP_REGISTERS_TO_MEMORY = 7 };
int commandClass(uint16_t command) { return command >> 13; }

// buffer の from から end の手前までを、ビッグエンディアンのロングワードにする。end から先は 0
void loadLongs(uint32_t* out, int count, const Layout29& f, int from, int end) {
    for (int i = 0; i < count; i++) {
        uint32_t v = 0;
        for (int at = from + 4 * i; at < from + 4 * i + 4; at++) v = v << 8 | (at < end ? f.buffer[at] : 0u);
        out[i] = v;
    }
}

// FMOVEM で index 番目に受け渡す FP レジスタの番号。リストより多ければ -1。
// リストの bit7 から順に受け渡す。コマンド語の bit12 が 1 なら bit7 が FP0、0 なら (-(An) の形) FP7 (UM の FMOVEM の説明)
int listedRegister(const Layout29& f, int index) {
    for (int bit = 7; bit >= 0; bit--) {
        if (!(f.list >> bit & 1)) continue;
        if (index-- == 0) return f.command & 0x1000 ? 7 - bit : bit;
    }
    return -1;
}

// 受け渡しの途中ではないとき。まだ読まれていない応答が残っていることがある
void convertResponse(Mc68881State& c, const Layout29& f) {
    const uint16_t r = f.responses[0];
    if (r == 0x0800 || r == 0x0801) {
        // 条件の結果。前の並びには条件の語がないので、同じ結果になり、FPSR も変えない条件 (F か T) にする
        c.phase = PHASE_CONDITION;
        c.word = r & 1 ? 0x000f : 0x0000;
    } else if (r == 0x0900 || r == 0x4900) {
        // 計算は済んでいて、最後の応答だけが残っている
        c.phase = PHASE_RELEASE;
        const bool constant = (f.command >> 10 & 7) == 7; // FMOVECR
        if (commandClass(f.command) != MEMORY_TO_FP || constant) c.word = 0x4000;
    } else if (within(r, 0x1c31, 0x1c36) || within(r, 0x1d31, 0x1d36) || r == 0x5c0b || r == 0x5c30 || r == 0x1d0d) {
        c.phase = PHASE_EXCEPTION;
        c.primitive = r;
    }
}

// CPU から受けている途中
void convertReceive(Mc68881State& c, const Layout29& f, int done, bool requested) {
    if (!requested) {
        c.phase = PHASE_COMMAND;
        return;
    }
    c.phase = PHASE_TRANSFER_IN;
    int from = 0;
    if (f.content == CONTENT_FP_REGISTERS) {
        // Mc68881 は、レジスタを 1 つ受けるたびに FP レジスタに入れる。前の並びでは、まだどれも入っていない
        c.dn = f.list;
        c.registers = (uint8_t)(done / 12);
        for (int i = 0; i < c.registers; i++, from += 12) {
            const int n = listedRegister(f, i);
            if (n < 0) continue;
            uint32_t v[3];
            loadLongs(v, 3, f, from, from + 12);
            c.fpu.fp[n].signExp = (uint16_t)(v[0] >> 16);
            c.fpu.fp[n].mant = (uint64_t)v[1] << 32 | v[2];
        }
    }
    c.longs = (uint8_t)((done - from) / 4);
    loadLongs(c.data, 3, f, from, done);
}

// CPU に渡している途中
void convertSend(Mc68881State& c, const Layout29& f, int done, bool requested, bool converted) {
    switch (commandClass(f.command)) {
    case FP_TO_MEMORY:
        if (!converted) {
            // もう一度変換することになるが、FP レジスタも FPCR も変わっていないので、結果は同じ
            c.phase = PHASE_COMMAND;
            return;
        }
        c.phase = requested ? PHASE_TRANSFER_OUT : PHASE_REQUEST;
        if (requested) c.longs = (uint8_t)(done / 4);
        if (within(f.lastResponse, 0x1d31, 0x1d36)) c.vector = (uint8_t)f.lastResponse;
        loadLongs(c.data, 3, f, 0, f.length);
        return;
    case CONTROL_TO_MEMORY:
        if (!requested) {
            c.phase = PHASE_COMMAND;
            return;
        }
        c.phase = PHASE_TRANSFER_OUT;
        c.longs = (uint8_t)(done / 4);
        loadLongs(c.data, 3, f, 0, f.length);
        return;
    case FP_REGISTERS_TO_MEMORY:
        c.phase = PHASE_TRANSFER_OUT;
        c.dn = f.list;
        c.registers = (uint8_t)(done / 12);
        c.longs = (uint8_t)(done % 12 / 4);
        loadLongs(c.data, 3, f, done / 12 * 12, f.length);
        return;
    default: return; // 段階とコマンド語が合わない壊れたファイル。待機のまま
    }
}

// 状態のフレームの途中。busy のフレームの中身はチップごとに違うので 0 にする。受け渡しは終わりまで進み、
// 中断していた命令は捨てられる
void convertFrame(Mc68881State& c, const Layout29& f, int done) {
    const bool saving = f.step == STEP_SAVE;
    c.phase = saving ? PHASE_SAVE_FRAME : PHASE_RESTORE_FRAME;
    c.frameLongs = (uint8_t)(f.length / 4);
    c.longs = (uint8_t)(done / 4);
    if (f.length != IDLE_FRAME_SIZE) return;
    constexpr int count = IDLE_FRAME_SIZE / 4;
    uint32_t v[count];
    loadLongs(v, count, f, 0, saving ? f.length : done);
    for (int i = 0; i < count; i++) c.frame[i] = v[saving ? count - 1 - i : i];
}

Mc68881State convert(const Layout29& f) {
    Mc68881State c{};
    c.version = Mc68881State::VERSION;
    c.fpu.version = m68k::FpuState::VERSION;
    c.model = m68k::FpuModel::MC68881;
    for (int i = 0; i < 8; i++) c.fpu.fp[i] = f.fp[i];
    c.fpu.fpcr = f.fpcr & 0x0000fff0; // 使われていないビットは 0 (UM 2.2、2.3)
    c.fpu.fpsr = f.fpsr & 0x0ffffff8;
    c.fpu.fpiar = f.fpiar;
    c.fpu.exceptional.signExp = (uint16_t)(f.idleFrame[1] >> 16);
    c.fpu.exceptional.mant = (uint64_t)f.idleFrame[2] << 32 | f.idleFrame[3];
    c.fpu.used = !f.unused;
    c.fpu.pending = f.pending || (f.step == STEP_NONE && within(f.responses[0], 0x1c31, 0x1c36));
    c.word = f.command;
    c.restore = f.restore == 0xffff || f.restore == 0x0218 ? 0x0200 : f.restore;
    c.fpsr = c.fpu.fpsr; // 命令の前の値は、前の並びにない

    // 語の半分だけを受け渡した状態は Mc68881 にない。その語はまだ受け渡していないものとする
    const int done = f.done & ~1;
    // 応答を読まずに受け渡しを始めていたら、残りの応答はもう読まれない。STEP_SELECT ではまだ受け渡していない
    // (長さと済んだ長さには、前の受け渡しの値が残っている)
    const bool started = f.step != STEP_SELECT && done > 0;
    const bool requested = started || f.responses[1] == 0; // 転送の要求が読まれた
    const bool converted = started || f.responses[2] == 0; // 変換の間の応答が読まれた

    if (f.step == STEP_NONE) {
        convertResponse(c, f);
    } else if (f.step == STEP_SELECT) {
        const bool dynamic = f.command & 0x0800; // リストがデータレジスタにある
        if (!requested && !dynamic) {
            c.phase = PHASE_COMMAND;
        } else {
            c.phase = requested ? PHASE_SELECT : PHASE_REQUEST;
            c.dn = f.list;
        }
    } else if (done == f.length) {
        // 受け渡しが済んでいる。待機のまま
    } else if (f.step == STEP_RECEIVE) {
        convertReceive(c, f, done, requested);
    } else if (f.step == STEP_SEND) {
        convertSend(c, f, done, requested, converted);
    } else if (f.step == STEP_DATA_REGISTER) {
        c.phase = requested ? PHASE_REGISTER : PHASE_COMMAND;
        if (requested) loadLongs(c.data, 3, f, 0, done);
    } else {
        convertFrame(c, f, done);
    }
    return c;
}

// 手順だけを捨てて、レジスタの値を残す
void dropDialog(Mc68881State& c) {
    c.phase = PHASE_IDLE;
    c.longs = 0;
    c.registers = 0;
    c.vector = 0;
    c.dn = 0;
    for (uint32_t& v : c.data) v = 0;
    c.frameLongs = 0;
    for (uint32_t& v : c.frame) v = 0;
}

// 手順の途中だったことは残さない
Layout29 idleLayout29(const Mc68881State& c) {
    Layout29 f{};
    for (int i = 0; i < 8; i++) f.fp[i] = c.fpu.fp[i];
    f.fpcr = c.fpu.fpcr;
    f.fpsr = c.fpu.fpsr;
    f.fpiar = c.fpu.fpiar;
    f.unused = !c.fpu.used;
    f.pending = c.fpu.pending;
    f.idleFrame[0] = (uint32_t)c.word << 16;
    f.idleFrame[1] = (uint32_t)c.fpu.exceptional.signExp << 16;
    f.idleFrame[2] = (uint32_t)(c.fpu.exceptional.mant >> 32);
    f.idleFrame[3] = (uint32_t)c.fpu.exceptional.mant;
    f.idleFrame[5] = c.fpu.pending ? 0x7400ffff : 0x7c00ffff; // BIU フラグ。bit27 が 0 なら例外が残っている (UM 6-31〜6-33)
    f.responses[0] = NULL_RESPONSE;
    f.command = c.word;
    f.restore = c.restore;
    f.addressHigh = c.fpu.fpiar >> 16;
    return f;
}

} // namespace

void FpuBoard::state(StateIO& s) {
    if (s.mode() == StateIO::SHIFT) return; // 時刻で持っている値はない
    s.tag(CHIP_TAG);
    const bool chipLayout = s.version() >= STATE_FPU_CHIP;

    Mc68881State c{};
    if (s.saving()) {
        chip_.saveState(c);
        if (chipLayout) {
            transferChip(s, c);
        } else {
            Layout29 f = idleLayout29(c);
            transferLayout29(s, f);
        }
        return;
    }

    Mc68881 trial; // loadState() は受け付けると中身を変えるので、別の MC68881 で確かめる
    if (chipLayout) {
        transferChip(s, c);
        if (!s.ok()) return;
    } else {
        Layout29 f{};
        transferLayout29(s, f);
        if (!s.ok()) return;
        if (!readable(f)) {
            s.fail();
            return;
        }
        c = convert(f);
        if (!trial.loadState(c)) dropDialog(c); // 壊れたファイルで、手順がつながらない
    }
    if (!(s.applying() ? chip_ : trial).loadState(c)) s.fail();
}

} // namespace x68k
