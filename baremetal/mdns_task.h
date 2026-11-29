// ベアメタル版の mDNS (RFC 6762) と DNS-SD (RFC 6763) のタスク (#421)。<net_name>.local の A に答え、HTTP の口を
// _http._tcp として出す。パケットの読み書きは platform/mdns.h。CHostNet がアドレスが決まったあとに作る。
//
// コア 0 のほかのネットワークのタスクと同じく、Circle のスケジューラで動く。224.0.0.251:5353 を受けて待つ間は
// 眠っている (CSocket::ReceiveFrom() のイベント)。起きるのはパケットが届いたとき、待たせた応答や告知を送るとき、
// 1 秒ごとにアドレスを見るときだけ。応答を待たせる間も眠らずに受け取り続ける (受け取りのキューを溜めない)。
// 1 つのパケットごとにログは書かない (Apple の機械のある網では、5353 番は絶えず流れている)
#pragma once

#include <circle/logger.h>
#include <circle/net/netsubsystem.h>
#include <circle/sched/task.h>
#include <circle/netdevice.h>
#include <circle/types.h>

#include "platform/mdns.h"

class CSocket;

class CMdnsTask : public CTask {
public:
    // name は net_name= (validLabel() を通ったもの)。service なら DNS-SD (_http._tcp) も出す
    CMdnsTask(CNetSubSystem* net, CLogger& logger, const char* name, bool service);
    void Run() override;

    // 答えている名前 (.local を除く。名前がぶつかったら付け直したもの)。探っている間は空
    const char* Name() const { return m_Name; }
    unsigned answered() const { return m_nAnswered; }   // 送った応答の数
    unsigned conflicts() const { return m_nConflicts; } // 名前がぶつかった回数
    bool failed() const { return m_bFailed; }           // 始められなかった (ログを参照)
    // ネットワークのデバイスを替えたとき (Wi-Fi から有線へ、#408) に呼ぶ。次にアドレスを見たときに、マルチキャストの
    // 受け取りを入れ直す (コア 0 のほかのネットワークのタスクから呼ぶ)
    void RequestRejoin() { m_bRejoin = true; }

private:
    bool Address(u8 ip[4], u8 mask[4]);  // いまのアドレス。なければ false
    u64 NowMs() const;
    unsigned Random(unsigned lo, unsigned hi); // lo〜hi (ms)
    int Receive(unsigned timeoutMs);     // m_Rx に受け取る。なければ 0 以下
    bool FromSelf() const;
    bool FromLink() const; // 送り元が自分と同じ網 (on-link)
    bool Probe(); // 名前を決める (ぶつかれば付け直す)。アドレスがなくなったら false
    void Serve(); // 答える。ぶつかったら戻る
    void Answer(unsigned n);
    void SendMulticast(const u8* data, unsigned n);
    void Announce();
    void Rejoin();
    void SendPending();

    CNetSubSystem* m_pNet;
    CLogger& m_Logger;
    CSocket* m_pSocket = nullptr;
    char m_Base[platform::mdns::MAX_LABEL + 1] = {}; // net_name=
    char m_Name[platform::mdns::MAX_LABEL + 1] = {}; // 決まった名前
    unsigned m_Number = 1;    // 付け直した番号 (1 なら付けていない)
    platform::mdns::Responder m_Resp;
    platform::mdns::RateLimit m_Rate;
    u8 m_Mask[4] = {};
    u8 m_RxIp[4] = {};
    u16 m_RxPort = 0;
    u8 m_Rx[FRAME_BUFFER_SIZE];
    u8 m_Tx[platform::mdns::MAX_PACKET];
    u32 m_Seed = 1;
    unsigned m_nAnswered = 0;
    unsigned m_nConflicts = 0;
    u64 m_ConflictMs[15] = {}; // 最近ぶつかった時刻 (15 回が 10 秒に入ったら 5 秒待つ。RFC 6762 の 8.1)
    unsigned m_nConflictAt = 0;
    unsigned m_AnnounceLeft = 0;
    u64 m_NextAnnounceMs = 0;
    unsigned m_AnnounceGapMs = 1000;
    bool m_bFailed = false;
    bool m_bRejoin = false;
    platform::mdns::Pending m_Pending; // 待たせている multicast の応答
};
