// SingleStepTests (68000) のランナー
//   使い方: sst_runner [-v N] [-c] [-x] [-e 一覧] [-l] [-a F | -A F] <file.sst>...
//     -v N  失敗したテストを最初の N 件まで詳しく表示する
//     -c    サイクル数 (length) も比較する
//     -x    SSP が変わるテストを除外して数える
//     -e F  既知の不一致の一覧 (1 行に「ファイル名<TAB>テスト名<TAB>理由」)。
//           一覧のテストは失敗してよい。一覧にないテストの失敗と、一覧にあるのに合格したテストを数え、
//           どちらも 0 なら終了コード 0 を返す
//     -l    失敗したテストを「ファイル名<TAB>テスト名」で出力する
//     -a F  データがアドレスエラーになるテストは、データと同じかではなく、下の addressErrorOk() の範囲の違いだけか、
//           結果がファイル F の値と同じかで見る。F は 1 行に「ファイル名<TAB>件数<TAB>結果のハッシュ」
//     -A F  -a と同じ見方をして、今の結果から F を書く。書いたら、変わった理由を確かめてからコミットする
//
// アドレスエラーを分けて見る理由: 68000 のコア (yac68k) は、アドレスエラーのサイクル数と、積む PC などを、
// SingleStepTests/m68000 (MAME のマイクロコードの 68000 で作ったデータ) に合わせている。ここで使う
// SingleStepTests/680x0 (CLK で作ったデータ) とは、アドレスエラーのテスト約 18 万件のすべてが、少なくともサイクル数で
// 食い違う。1 件ずつ一覧に書く代わりに、違ってよい所を決めて、結果全体をハッシュで固定する。
// m68000 のデータとは、yac68k の CI が全件を比べている (external/yac68k/docs/accuracy.md の Address errors)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <map>
#include <set>
#include <string>
#include <vector>

#include "yac68k/m68k.h"

namespace {

struct State {
    uint32_t r[22];
    std::vector<std::pair<uint32_t, uint8_t>> ram;
};

struct Test {
    std::string name;
    State init, fin;
    uint32_t length;
    bool addressError; // データがアドレスエラーのベクタ ($C) を読む
};

struct Reader {
    const uint8_t* p;
    const uint8_t* end;
    uint32_t u32() {
        uint32_t v = p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
        p += 4;
        return v;
    }
    uint16_t u16() {
        uint16_t v = (uint16_t)(p[0] | (p[1] << 8));
        p += 2;
        return v;
    }
    uint8_t u8() { return *p++; }
};

void readState(Reader& rd, State& s) {
    for (int i = 0; i < 22; i++) s.r[i] = rd.u32();
    uint32_t n = s.r[21];
    s.ram.resize(n);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t a = rd.u32();
        s.ram[i] = {a, rd.u8()};
    }
}

bool loadFile(const char* path, std::vector<Test>& tests) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::vector<uint8_t> buf(size);
    if (fread(buf.data(), 1, size, f) != (size_t)size) {
        fclose(f);
        return false;
    }
    fclose(f);
    if (memcmp(buf.data(), "SST1", 4) != 0) return false;
    Reader rd{buf.data() + 4, buf.data() + size};
    uint32_t count = rd.u32();
    tests.resize(count);
    for (uint32_t i = 0; i < count; i++) {
        Test& t = tests[i];
        uint16_t len = rd.u16();
        t.name.assign((const char*)rd.p, len);
        rd.p += len;
        readState(rd, t.init);
        readState(rd, t.fin);
        t.length = rd.u32();
        uint32_t ntr = rd.u32();
        t.addressError = false;
        for (uint32_t k = 0; k < ntr; k++) { // 種別、fc、大きさ、予備、サイクル数、番地、値 (tools/sst2bin.py)
            const uint8_t kind = rd.u8();
            rd.p += 3;
            rd.u32();
            const uint32_t addr = rd.u32();
            rd.u32();
            if (kind == 'r' && (addr & 0xffffff) == 0xc) t.addressError = true;
        }
    }
    return true;
}

class TestBus : public m68k::Bus {
public:
    uint8_t mem[1 << 24];
    std::vector<uint32_t> written;
    uint8_t read8(uint32_t a, int) override { return mem[a]; }
    uint16_t read16(uint32_t a, int) override { return (uint16_t)((mem[a] << 8) | mem[(a + 1) & 0xffffff]); }
    void write8(uint32_t a, uint8_t v, int) override {
        written.push_back(a);
        mem[a] = v;
    }
    void write16(uint32_t a, uint16_t v, int) override {
        written.push_back(a);
        written.push_back((a + 1) & 0xffffff);
        mem[a] = (uint8_t)(v >> 8);
        mem[(a + 1) & 0xffffff] = (uint8_t)v;
    }
};

const char* kRegNames[] = {"d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7", "a0", "a1", "a2",
                           "a3", "a4", "a5", "a6", "usp", "ssp", "sr", "pc", "pf0", "pf1"};

void toRegs(const State& s, m68k::Registers& r) {
    for (int i = 0; i < 8; i++) r.d[i] = s.r[i];
    for (int i = 0; i < 7; i++) r.a[i] = s.r[8 + i];
    r.usp = s.r[15];
    r.ssp = s.r[16];
    r.sr = (uint16_t)s.r[17];
    r.pc = s.r[18];
    r.prefetch[0] = (uint16_t)s.r[19];
    r.prefetch[1] = (uint16_t)s.r[20];
}

void fromRegs(const m68k::Registers& r, uint32_t* out) {
    for (int i = 0; i < 8; i++) out[i] = r.d[i];
    for (int i = 0; i < 7; i++) out[8 + i] = r.a[i];
    out[15] = r.usp;
    out[16] = r.ssp;
    out[17] = r.sr;
    out[18] = r.pc;
    out[19] = r.prefetch[0];
    out[20] = r.prefetch[1];
}

// アドレスエラーのテストで、680x0 のデータと違ってよい所だけが違うか。違いはどれも yac68k の docs/accuracy.md にある:
// - サイクル数は 8 多い (奇数番地のバスサイクル 4 と、内部の 8 サイクル。680x0 のデータは内部 4 サイクルだけ)
// - 積む PC。状態語の I/N と FC (分岐先が奇数のときの I/N は 0、PC 相対のオペランドの FC はプログラム空間)
// - MOVE.w の -(An) への書き込みでは、積む命令の語 (IR) と状態語の上位は、先読みした次の命令
// - アドレスレジスタ 1 本: ロングの (An)+ と、ADDX / SUBX / MOVE.l の -(An)、MOVEM は An を変えない。CMPM は途中まで
// - DBcc は、分岐先が奇数なら Dn を減らさない
// - MOVE.l は、書き込みで起きたときの N、Z、V、C (SR と、積む SR)
// この関数は、起きたのが読み出しか書き込みか、An を変える番地指定か、積む PC がいくつかまでは見ない (上の説明より広く
// 通す)。細かい違いはハッシュで見つける。-A で一覧を作り直すときは、yac68k の m68000 のデータとの試験の結果も確かめること
bool addressErrorOk(const Test& t, const uint32_t* got, uint32_t used, const uint8_t* mem) {
    if (used != t.length + 8) return false;
    const uint32_t op = t.init.r[19];
    const bool moveL = (op & 0xf000) == 0x2000, dbcc = (op & 0xf0f8) == 0x50c8;
    const bool moveWPreDec = (op & 0xf1c0) == 0x3100; // MOVE.w <ea>,-(An)
    // Bcc / BSR、DBcc、JSR / JMP、RTE、RTS、RTR
    const bool branch = (op & 0xf000) == 0x6000 || dbcc || (op & 0xff80) == 0x4e80 || op == 0x4e73 || op == 0x4e75 || op == 0x4e77;
    const bool pcRel = !branch && ((op & 0x3f) == 0x3a || (op & 0x3f) == 0x3b);
    const uint32_t srMask = moveL ? 0x0f : 0;
    const uint8_t statusMask = (branch ? 0x08 : 0) | (pcRel ? 0x03 : 0) | (moveWPreDec ? 0xe0 : 0); // 状態語の下位
    int an = 0;
    for (int i = 0; i < 21; i++) {
        const uint32_t want = t.fin.r[i];
        if (got[i] == want) continue;
        const uint32_t d = got[i] - want;
        if (i < 8) {
            if (!dbcc || i != (int)(op & 7) || got[i] != t.init.r[i]) return false;
        } else if (i < 15) {
            const int n = i - 8;
            if (n != (int)(op & 7) && n != (int)(op >> 9 & 7)) return false; // 命令が指すレジスタだけ
            if (an++ || (d != 2 && d != (uint32_t)-2 && d != (uint32_t)-4)) return false;
        } else if (i == 17) {
            if ((got[i] ^ want) & ~srMask) return false;
        } else {
            return false; // USP、SSP、PC (処理ルーチンの番地)、先読みの 2 語は同じ
        }
    }
    const uint32_t sp = t.fin.r[16] & 0xffffff;
    for (auto& m : t.fin.ram) {
        const uint32_t a = m.first & 0xffffff;
        const uint8_t x = mem[a] ^ m.second;
        if (!x) continue;
        switch ((a - sp) & 0xffffff) { // フレーム: 状態語、番地 (4 バイト)、IR、SR、PC (4 バイト)
        case 0:
        case 6:
        case 7: if (!moveWPreDec) return false; break;
        case 1: if (x & ~statusMask) return false; break;
        case 9: if (x & ~srMask) return false; break;
        case 10:
        case 11:
        case 12:
        case 13: break;
        default: return false;
        }
    }
    return true;
}

// 結果のハッシュ (FNV-1a、64 ビット)
struct Hash {
    uint64_t h = 14695981039346656037ull;
    void add(uint32_t v) {
        for (int i = 0; i < 4; i++) h = (h ^ (uint8_t)(v >> (8 * i))) * 1099511628211ull;
    }
};

} // namespace

int main(int argc, char** argv) {
    int verbose = 0;
    bool checkCycles = false, excludeExc = false, list = false;
    const char *expectedPath = nullptr, *aePath = nullptr;
    bool aeWrite = false;
    std::vector<const char*> files;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-v") && i + 1 < argc)
            verbose = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-c"))
            checkCycles = true;
        else if (!strcmp(argv[i], "-x"))
            excludeExc = true;
        else if (!strcmp(argv[i], "-l"))
            list = true;
        else if (!strcmp(argv[i], "-e") && i + 1 < argc)
            expectedPath = argv[++i];
        else if ((!strcmp(argv[i], "-a") || !strcmp(argv[i], "-A")) && i + 1 < argc) {
            aeWrite = argv[i][1] == 'A';
            aePath = argv[++i];
        } else
            files.push_back(argv[i]);
    }
    if (aePath && excludeExc) {
        fprintf(stderr, "-x cannot be used with -a or -A\n"); // -x はアドレスエラーのテストを除くので、件数が合わない
        return 2;
    }
    std::set<std::string> expected;
    if (expectedPath) {
        FILE* f = fopen(expectedPath, "r");
        if (!f) {
            fprintf(stderr, "cannot open %s\n", expectedPath);
            return 2;
        }
        char line[512];
        while (fgets(line, sizeof line, f)) {
            if (line[0] == '#' || line[0] == '\n') continue;
            char* t1 = strchr(line, '\t');
            if (!t1) continue;
            char* t2 = strchr(t1 + 1, '\t');
            if (!t2) t2 = strchr(t1 + 1, '\n');
            if (!t2) continue;
            expected.insert(std::string(line, t1 - line) + "\t" + std::string(t1 + 1, t2 - t1 - 1));
        }
        fclose(f);
    }
    std::map<std::string, std::string> aeWant; // ファイル名 → 「件数<TAB>ハッシュ」
    FILE* aeOut = nullptr;
    if (aePath) {
        FILE* f = fopen(aePath, aeWrite ? "w" : "r");
        if (!f) {
            fprintf(stderr, "cannot open %s\n", aePath);
            return 2;
        }
        if (aeWrite) {
            aeOut = f;
            fprintf(f, "# アドレスエラーになるテストの結果 (sst_runner -A で生成。説明は sst_runner.cpp の先頭)\n"
                       "# ファイル名\t件数\t結果のハッシュ\n");
        } else {
            char line[256];
            while (fgets(line, sizeof line, f)) {
                line[strcspn(line, "\r\n")] = 0;
                char* tab = strchr(line, '\t');
                if (line[0] == '#' || !tab) continue;
                aeWant[std::string(line, tab - line)] = tab + 1;
            }
            fclose(f);
        }
    }
    long aeTotal = 0, aeBad = 0;
    long unexpectedFail = 0, unexpectedPass = 0;
    static TestBus bus;
    memset(bus.mem, 0, sizeof bus.mem);
    m68k::Cpu cpu(&bus);
    long totalPass = 0, totalRun = 0, totalCycleFail = 0;
    int shown = 0;
    for (const char* path : files) {
        std::vector<Test> tests;
        if (!loadFile(path, tests)) {
            fprintf(stderr, "cannot load %s\n", path);
            return 2;
        }
        long pass = 0, run = 0, cycleFail = 0, ae = 0;
        Hash hash;
        for (const Test& t : tests) {
            bool exc = t.init.r[16] != t.fin.r[16] || t.init.r[15] != t.fin.r[15];
            if (excludeExc && exc) continue;
            for (auto& m : t.init.ram) bus.mem[m.first & 0xffffff] = m.second;
            m68k::Registers r;
            toRegs(t.init, r);
            cpu.setRegisters(r);
            uint64_t c0 = cpu.cycles();
            cpu.step();
            uint32_t used = (uint32_t)(cpu.cycles() - c0);
            m68k::Registers out;
            cpu.getRegisters(out);
            uint32_t got[21];
            fromRegs(out, got);
            bool ok = true;
            for (int i = 0; i < 21; i++)
                if (got[i] != t.fin.r[i]) ok = false;
            for (auto& m : t.fin.ram)
                if (bus.mem[m.first & 0xffffff] != m.second) ok = false;
            bool cyc = used == t.length;
            if (!cyc) cycleFail++;
            if (checkCycles && !cyc) ok = false;
            if (aePath && t.addressError) {
                // オペランドの番地がたまたま $C のテスト (2 件) は、データと同じになる
                ok = ok || addressErrorOk(t, got, used, bus.mem);
                ae++;
                for (uint32_t v : got) hash.add(v);
                hash.add(used);
                for (uint32_t a : bus.written) {
                    hash.add(a);
                    hash.add(bus.mem[a]);
                }
            }
            run++;
            if (ok) pass++;
            const char* base0 = strrchr(path, '/');
            std::string key = std::string(base0 ? base0 + 1 : path) + "\t" + t.name;
            bool isExpected = expected.count(key) != 0;
            if (expectedPath) {
                if (!ok && !isExpected) unexpectedFail++;
                if (ok && isExpected) {
                    unexpectedPass++;
                    printf("UNEXPECTED PASS %s\n", key.c_str());
                }
            }
            if (!ok && list) printf("%s\n", key.c_str());
            if (!isExpected && !ok && shown < verbose) {
                shown++;
                printf("FAIL %s: %s\n", path, t.name.c_str());
                for (int i = 0; i < 21; i++)
                    if (got[i] != t.fin.r[i])
                        printf("  %-4s init=%08x want=%08x got=%08x\n", kRegNames[i], t.init.r[i], t.fin.r[i], got[i]);
                for (auto& m : t.fin.ram)
                    if (bus.mem[m.first & 0xffffff] != m.second)
                        printf("  ram[%06x] want=%02x got=%02x\n", m.first, m.second, bus.mem[m.first & 0xffffff]);
                if (!cyc) printf("  cycles want=%u got=%u\n", t.length, used);
            }
            // 後始末: 初期化したメモリと CPU が書き込んだメモリを 0 に戻す (既知の不一致のテストでも必ず行う)
            for (auto& m : t.init.ram) bus.mem[m.first & 0xffffff] = 0;
            for (auto& m : t.fin.ram) bus.mem[m.first & 0xffffff] = 0;
            for (uint32_t a : bus.written) bus.mem[a] = 0;
            bus.written.clear();
        }
        const char* base = strrchr(path, '/');
        printf("%-22s %5ld/%5ld %s cyc-mismatch=%ld\n", base ? base + 1 : path, pass, run,
               pass == run ? "OK  " : "FAIL", cycleFail);
        if (ae || aeWant.count(base ? base + 1 : path)) { // 一覧にあるのに 0 件になったときも、違いとして出す
            char v[64];
            snprintf(v, sizeof v, "%ld\t%016llx", ae, (unsigned long long)hash.h);
            const std::string name = base ? base + 1 : path;
            if (aeWrite) {
                fprintf(aeOut, "%s\t%s\n", name.c_str(), v);
            } else if (!aeWant.count(name) || aeWant[name] != v) {
                printf("ADDRESS ERROR RESULTS CHANGED %s: got %s, want %s\n", name.c_str(), v,
                       aeWant.count(name) ? aeWant[name].c_str() : "(none)");
                aeBad++;
            }
            aeTotal += ae;
        }
        totalPass += pass;
        totalRun += run;
        totalCycleFail += cycleFail;
    }
    printf("TOTAL %ld/%ld (%.3f%%) cyc-mismatch=%ld\n", totalPass, totalRun,
           totalRun ? 100.0 * totalPass / totalRun : 0.0, totalCycleFail);
    if (aeOut && fclose(aeOut) != 0) {
        fprintf(stderr, "cannot write %s\n", aePath);
        return 2;
    }
    if (aePath) printf("address errors=%ld files with changed results=%ld\n", aeTotal, aeBad);
    if (expectedPath) {
        printf("known discrepancies=%zu unexpected-fail=%ld unexpected-pass=%ld\n", expected.size(), unexpectedFail,
               unexpectedPass);
        return unexpectedFail == 0 && unexpectedPass == 0 && aeBad == 0 ? 0 : 1;
    }
    return totalPass == totalRun && aeBad == 0 ? 0 : 1;
}
