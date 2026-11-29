// ベアメタル版の mDNS のタスク (説明は mdns_task.h)
#include "mdns_task.h"

#include <circle/net/in.h>
#include <circle/net/ipaddress.h>
#include <circle/net/netconfig.h>
#include <circle/net/socket.h>
#include <circle/sched/scheduler.h>
#include <circle/timer.h>
#include <circle/util.h>

using namespace platform;

static const char FromMdns[] = "mdns";

CMdnsTask::CMdnsTask(CNetSubSystem* net, CLogger& logger, const char* name, bool service)
    : m_pNet(net), m_Logger(logger) {
    strncpy(m_Base, name, sizeof m_Base - 1);
    m_Resp.service = service;
    SetName(FromMdns);
}

u64 CMdnsTask::NowMs() const { return CTimer::GetClockTicks64() / (CLOCKHZ / 1000); }

// 待つ時間を散らすだけ (xorshift)
unsigned CMdnsTask::Random(unsigned lo, unsigned hi) {
    u32 x = m_Seed;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m_Seed = x;
    return lo + x % (hi - lo + 1);
}

bool CMdnsTask::Address(u8 ip[4], u8 mask[4]) {
    if (!m_pNet->IsRunning()) return false;
    CNetConfig* cfg = m_pNet->GetConfig();
    const CIPAddress* a = cfg->GetIPAddress();
    if (a == nullptr || a->IsNull()) return false;
    a->CopyTo(ip);
    memcpy(mask, cfg->GetNetMask(), 4);
    return true;
}

int CMdnsTask::Receive(unsigned timeoutMs) {
    // 0 は「待ち続ける」になるので、1ms 以上にする
    m_pSocket->SetOptionReceiveTimeout((timeoutMs == 0 ? 1 : timeoutMs) * 1000);
    CIPAddress from;
    const int n = m_pSocket->ReceiveFrom(m_Rx, sizeof m_Rx, 0, &from, &m_RxPort);
    if (n > 0) from.CopyTo(m_RxIp);
    return n;
}

bool CMdnsTask::FromSelf() const { return memcmp(m_RxIp, m_Resp.ip, 4) == 0; }

bool CMdnsTask::FromLink() const { return mdns::sameSubnet(m_RxIp, m_Resp.ip, m_Mask); }

void CMdnsTask::SendMulticast(const u8* data, unsigned n) {
    CIPAddress group(mdns::GROUP);
    m_pSocket->SendTo(data, n, MSG_DONTWAIT, group, mdns::PORT);
}

// マルチキャストの受け取りを入れ直す。Circle は加わったときにだけ、そのときのネットワークのデバイスへ受け取る
// アドレスを渡す (CLinkLayer::UpdateMulticastFilter())。デバイスが替わる (Wi-Fi から有線へ、#408) と受け取れなくなるので、
// RequestRejoin() で頼まれたら入れ直す。ふだんは呼ばない: 抜けてから入るまでの間、LAN7800 (Pi 3B+) はフィルタが空になって
// 自分あての unicast も受けなくなり (RFE_CTL の DA_PERFECT を落とす)、書き直しに USB の制御転送を 100 回ほど使う
void CMdnsTask::Rejoin() {
    CIPAddress group(mdns::GROUP);
    m_pSocket->SetOptionDropMembership(group);
    // 加われなければ、マルチキャストの問い合わせは届かない。GET / に「answering」と出さないよう、failed() にする。
    // 次に頼まれて加われても戻さない: Circle の CLinkLayer::JoinLocalGroup() はフィルタを書けなくても参加の数を戻さないので、
    // 次の Add はフィルタを書かずに成功を返しうる (受け取れないまま)。直すには再起動する
    if (m_pSocket->SetOptionAddMembership(group) < 0) {
        m_Logger.Write(FromMdns, LogWarning, "cannot join 224.0.0.251 again; mDNS is off until restart");
        m_bFailed = true;
    }
}

void CMdnsTask::Run() {
    // ソケットはヒープに置く: 始められなかったときに閉じる (Bind だけ通ったまま残すと、:5353 への unicast が
    // 受け取りのキューに溜まり続ける)
    CSocket* s = new CSocket(m_pNet, IPPROTO_UDP);
    m_pSocket = s;
    CIPAddress group(mdns::GROUP);
    const u64 t0 = CTimer::GetClockTicks64();
    int rc = s->Bind(mdns::PORT);
    if (rc >= 0) rc = s->SetOptionAddMembership(group);
    // 加わるときに、ネットワークのドライバがマルチキャストのフィルタを書く (USB の LAN では制御転送)。かかった時間を 1 度だけ出す
    const unsigned joinMs = (unsigned)((CTimer::GetClockTicks64() - t0) / (CLOCKHZ / 1000));
    if (rc < 0) {
        // ネットワークのドライバがマルチキャストを受ける設定 (SetMulticastFilter()) を持たないときなど
        m_Logger.Write(FromMdns, LogWarning, "cannot listen on 224.0.0.251:5353 (%d); mDNS is off", rc);
        m_bFailed = true;
        m_pSocket = nullptr;
        delete s;
        // 戻らない: 戻るとスケジューラがこのタスクを消すが、HTTP の口は Name() と failed() を読み続ける
        for (;;) CScheduler::Get()->MsSleep(3600 * 1000);
    }
    m_Logger.Write(FromMdns, LogNotice, "listening on 224.0.0.251:5353 (joining took %u ms)", joinMs);
    m_Seed = (u32)CTimer::GetClockTicks64() | 1;
    for (;;) {
        u8 ip[4];
        if (!Address(ip, m_Mask)) {
            CScheduler::Get()->MsSleep(1000);
            continue;
        }
        if (m_bRejoin) {
            m_bRejoin = false;
            Rejoin();
        }
        memcpy(m_Resp.ip, ip, 4);
        m_Seed ^= (u32)ip[3] << 24 | (u32)ip[2] << 16;
        if (!Probe()) continue;
        Serve();
    }
}

// 名前を探る (RFC 6762 の 8.1)。0〜250ms 待ってから、250ms ごとに 3 回。最後の 250ms 後までにぶつからなければ決まり。
// ぶつかれば番号を付けて探り直す。探り合いで負けたら 1 秒待って同じ名前で探り直す
bool CMdnsTask::Probe() {
    m_Name[0] = 0;
    for (;;) {
        char label[mdns::MAX_LABEL + 1];
        if (m_Number == 1) strcpy(label, m_Base);
        else mdns::numberedName(m_Base, m_Number, label);
        m_Resp.setHost(label);
        // 15 回が 10 秒に入ったら 5 秒待つ (RFC 6762 の 8.1)
        const u64 oldest = m_ConflictMs[m_nConflictAt % 15];
        if (m_nConflictAt >= 15 && NowMs() - oldest < 10000) CScheduler::Get()->MsSleep(5000);
        CScheduler::Get()->MsSleep(Random(0, 250));
        // 探る前に届いていたものは見ない
        while (m_pSocket->ReceiveFrom(m_Rx, sizeof m_Rx, MSG_DONTWAIT, nullptr, nullptr) > 0) {
        }
        mdns::Peer result = mdns::Peer::NONE;
        for (int i = 0; i < 3 && result == mdns::Peer::NONE; i++) {
            const size_t n = mdns::buildProbe(m_Resp, m_Tx, sizeof m_Tx);
            if (n == 0) return false;
            SendMulticast(m_Tx, n);
            const u64 until = NowMs() + 250;
            for (u64 now = NowMs(); now < until && result == mdns::Peer::NONE; now = NowMs()) {
                const int r = Receive((unsigned)(until - now));
                // ほかの網から届いたものは見ない (RFC 6762 の 11 章)。ルーティングで届く 1 個の UDP で、名前を付け直させたり
                // 探り合いに負けさせ続けたりできないように
                if (r <= 0 || FromSelf() || !FromLink()) continue;
                result = mdns::checkPeer(m_Resp, m_Rx, (size_t)r, m_RxPort, true);
            }
        }
        if (result == mdns::Peer::NONE) break;
        if (result == mdns::Peer::LOST) {
            CScheduler::Get()->MsSleep(1000);
            continue;
        }
        m_nConflicts++;
        m_ConflictMs[m_nConflictAt++ % 15] = NowMs();
        m_Number++;
        char next[mdns::MAX_LABEL + 1];
        mdns::numberedName(m_Base, m_Number, next);
        m_Logger.Write(FromMdns, LogWarning, "%s.local is used by another device; trying %s.local", label, next);
        u8 ip[4], mask[4];
        if (!Address(ip, mask)) return false;
    }
    strcpy(m_Name, m_Resp.host);
    m_Logger.Write(FromMdns, LogNotice, "answering as %s.local%s", m_Name,
                   m_Resp.service ? " (DNS-SD: _http._tcp)" : "");
    m_Rate.reset();
    m_AnnounceLeft = 3;
    m_AnnounceGapMs = 1000;
    m_NextAnnounceMs = NowMs();
    return true;
}

// 告知 (RFC 6762 の 8.3)。1 秒、2 秒の間を空けて 3 回。直前に同じ記録を multicast していたら、1 秒たつまで延ばす
void CMdnsTask::Announce() {
    const u64 now = NowMs();
    const unsigned all = mdns::allRecords(m_Resp);
    const u64 ok = m_Rate.nextAllowed(all, now, 1000);
    if (ok > now) {
        m_NextAnnounceMs = ok;
        return;
    }
    const size_t n = mdns::buildAnnounce(m_Resp, m_Tx, sizeof m_Tx);
    if (n > 0) {
        SendMulticast(m_Tx, n);
        m_Rate.mark(all, now);
    }
    m_AnnounceLeft--;
    m_NextAnnounceMs = now + m_AnnounceGapMs;
    m_AnnounceGapMs *= 2;
}

void CMdnsTask::Serve() {
    m_Pending.take();
    for (;;) {
        u64 now = NowMs();
        if (m_AnnounceLeft > 0 && now >= m_NextAnnounceMs) Announce();
        if (!m_Pending.empty() && now >= m_Pending.due()) SendPending();
        // 次に起きる時刻 (告知、待たせている応答)。なければ 1 秒 (アドレスを見る)
        now = NowMs();
        u64 wake = now + 1000;
        if (m_AnnounceLeft > 0 && m_NextAnnounceMs < wake) wake = m_NextAnnounceMs;
        if (!m_Pending.empty() && m_Pending.due() < wake) wake = m_Pending.due();
        const int r = Receive(wake > now ? (unsigned)(wake - now) : 1);
        // アドレスが変わったら告知し直す (名前は探り直さない。RFC 6762 の 8.4)。なくなったら探り直す
        u8 ip[4], mask[4];
        if (!Address(ip, mask)) return;
        memcpy(m_Mask, mask, 4);
        if (m_bRejoin) {
            m_bRejoin = false;
            Rejoin();
        }
        if (memcmp(ip, m_Resp.ip, 4) != 0) {
            memcpy(m_Resp.ip, ip, 4);
            m_Rate.reset();
            m_Pending.take();
            m_AnnounceLeft = 3;
            m_AnnounceGapMs = 1000;
            m_NextAnnounceMs = NowMs();
            continue;
        }
        if (r <= 0 || FromSelf()) continue;
        const size_t n = (size_t)r;
        // ほかの機械の答えが、こちらの名前とぶつかれば探り直す (RFC 6762 の 9 章。相手が守れば名前を付け直す)
        if (n >= 4 && (m_Rx[2] & 0x80) != 0) {
            // ほかの網から届いた応答は見ない (RFC 6762 の 11 章)
            if (!FromLink()) continue;
            if (mdns::checkPeer(m_Resp, m_Rx, n, m_RxPort, false) == mdns::Peer::CONFLICT) {
                m_nConflicts++;
                m_Logger.Write(FromMdns, LogWarning, "another device answered for %s.local; probing again", m_Resp.host);
                return;
            }
            continue;
        }
        Answer(n);
    }
}

// 待たせていた multicast の応答を送る (同じ記録は 1 秒に 1 回まで)
void CMdnsTask::SendPending() {
    const u64 now = NowMs();
    const unsigned wantAdd = m_Pending.additional();
    unsigned answers = m_Rate.allowed(m_Pending.take(), now, 1000);
    if (answers == 0) return;
    // 正の答えと一緒の NSEC は Additional に回す (待たせる間に知っている答えで減ったあとで決める)
    const unsigned moved = mdns::moveNsec(answers);
    // Additional は、残った答えに付けるものだけ
    const unsigned additional = m_Rate.allowed((wantAdd | moved) & mdns::additionalFor(m_Resp, answers), now, 1000);
    const mdns::Plan plan; // multicast の応答は ID 0、質問なし
    const size_t len = mdns::buildReply(m_Resp, plan, answers, additional, nullptr, m_Tx, sizeof m_Tx);
    if (len == 0) return;
    SendMulticast(m_Tx, len);
    m_Rate.mark(answers | additional, now);
    m_nAnswered++;
}

// 問い合わせに答える。待つものは m_Pend* に溜め、Serve() が時刻が来たら送る (待つ間も受け取り続ける)
void CMdnsTask::Answer(unsigned n) {
    const u64 now = NowMs();
    mdns::Plan plan;
    if (!mdns::planReply(m_Resp, m_Rx, n, m_RxPort, plan)) {
        // TC の付いた問い合わせの続き (質問がなく、知っている答えだけのパケット。RFC 6762 の 7.2)。
        // 同じ相手だけが待っている応答から、知っている答えを除く
        if (!m_Pending.empty()) {
            bool tc = false;
            const unsigned known = mdns::knownAnswers(m_Resp, m_Rx, n, tc);
            m_Pending.known(known, m_RxIp, tc, now + Random(400, 500));
        }
        return;
    }
    // ほかの網から届いた問い合わせには、unicast では答えない。multicast では答える (RFC 6762 の 11 章:
    // サブネットを重ねた構成や、マスクを誤って設定した機械からも引けるように)。
    // 制限: Circle の ReceiveFrom() は宛先のアドレスを返さないので、224.0.0.251 あてと、こちらの IP あての unicast を
    // 見分けられない。後者は 5.5 節では捨てるのが勧めだが、ここでは multicast で答える。答えは同じ網にしか出ないので
    // 網の外の送り元には何も返らない。網の中に流れる量は、同じ記録が 1 秒に 1 回まで (rate limit) に抑えられる
    const bool local = FromLink();
    if (plan.legacy) {
        // 単純な問い合わせ (送り元の口が 5353 でない): 送り元へ unicast で (RFC 6762 の 6.7)。ほかの網からは答えない
        if (!local) return;
        const size_t len = mdns::buildReply(m_Resp, plan, plan.answers, plan.additional, m_Rx, m_Tx, sizeof m_Tx);
        if (len == 0) return;
        CIPAddress to(m_RxIp);
        m_pSocket->SendTo(m_Tx, len, MSG_DONTWAIT, to, m_RxPort);
        m_nAnswered++;
        return;
    }
    // QU に unicast で答える: ほかの機械の探り (probe) にはいつも (RFC 6762 の 5.4、8.1)、ふつうの QU は最近
    // (TTL の 4 分の 1 より近く) multicast した記録だけ。探りには、multicast でも 250ms の間を空けて守る
    // TC の付いた問い合わせは (探りでなければ)、続きの知っている答えを待つので、下で溜めて multicast で答える
    const bool fresh = m_Rate.fresh(plan.answers, now);
    if (plan.unicast && local && (plan.probe || (fresh && !plan.truncated))) {
        const size_t len = mdns::buildReply(m_Resp, plan, plan.answers, plan.additional, m_Rx, m_Tx, sizeof m_Tx);
        if (len > 0) {
            CIPAddress to(m_RxIp);
            m_pSocket->SendTo(m_Tx, len, MSG_DONTWAIT, to, mdns::PORT);
            m_nAnswered++;
        }
        if (!plan.probe || fresh) return;
    }
    if (plan.probe || (plan.delay == mdns::Plan::NOW && !plan.truncated)) {
        const unsigned gap = plan.probe ? 250 : 1000;
        // rate limit は NSEC を回す前の記録に掛ける (A だけを 1 秒以内に送ってあっても、AAAA への NSEC は Answer に出す)
        unsigned answers = m_Rate.allowed(plan.asked, now, gap);
        if (answers == 0) return;
        const unsigned moved = mdns::moveNsec(answers);
        const unsigned additional =
            m_Rate.allowed((plan.additional | moved) & mdns::additionalFor(m_Resp, answers), now, gap);
        const size_t len = mdns::buildReply(m_Resp, plan, answers, additional, m_Rx, m_Tx, sizeof m_Tx);
        if (len == 0) return;
        SendMulticast(m_Tx, len);
        m_Rate.mark(answers | additional, now);
        m_nAnswered++;
        return;
    }
    // 待つ (shared の記録や、こちらの unique な名前でない質問もあるとき 20〜120ms、TC なら 400〜500ms。RFC 6762 の 6、6.3、7.2)。
    // すでに待たせている応答があれば、まとめる (RFC 6762 の 6.4)
    const bool longWait = plan.truncated || plan.delay == mdns::Plan::LONG;
    m_Pending.add(plan.asked, plan.additional, m_RxIp, now + (longWait ? Random(400, 500) : Random(20, 120)),
                  plan.truncated);
}
