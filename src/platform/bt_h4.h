// Bluetooth の HCI を UART で運ぶときの区切り (H4、#525)。
//
// UART では、HCI のパケットの前に種別の 1 バイトを付けて送る (1 コマンド、2 ACL データ、3 SCO データ、4 イベント)。
// 受ける側は、種別ごとのヘッダにある長さを読んで、パケットの終わりを決める。
//   イベント: コード 1、長さ 1、中身
//   ACL:      ハンドルとフラグ 2、長さ 2 (リトルエンディアン)、中身
//   SCO:      ハンドル 2、長さ 1、中身
// BtH4Parser は、UART から来たバイトを順に受け取り、1 パケットがそろうたびに渡された関数を呼ぶ。
// 知らない種別のバイトは捨てて数える (ボーレートを変えた直後のごみなど)。バッファに入らない長さのパケットは、
// 中身を読み飛ばして捨てる。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace platform {

constexpr uint8_t BT_H4_COMMAND = 1, BT_H4_ACL = 2, BT_H4_SCO = 3, BT_H4_EVENT = 4;

class BtH4Parser {
public:
    // ACL の中身は、内蔵のコントローラで 1021 バイトまで
    static constexpr size_t MAX_PACKET = 4 + 1024;

    void reset() {
        m_type = 0;
        m_len = 0;
        m_want = 0;
        m_skip = 0;
    }
    uint32_t badBytes() const { return m_bad; }       // 種別として読めずに捨てたバイトの数
    uint32_t dropped() const { return m_droppedPackets; } // 長すぎて捨てたパケットの数

    // UART から来たバイト列を渡す。パケットがそろうたびに emit(種別, ヘッダからの先頭, 長さ) を呼ぶ
    template <class Emit> void feed(const uint8_t* data, size_t size, Emit&& emit) {
        for (size_t i = 0; i < size; i++) {
            const uint8_t b = data[i];
            if (m_skip) { // 長すぎるパケットの残りを読み飛ばしている
                if (--m_skip == 0) m_type = 0;
                continue;
            }
            if (m_type == 0) {
                if (b != BT_H4_ACL && b != BT_H4_SCO && b != BT_H4_EVENT) {
                    m_bad++;
                    continue;
                }
                m_type = b;
                m_len = 0;
                m_want = 0;
                continue;
            }
            m_buf[m_len++] = b;
            if (m_want == 0) {
                const size_t header = m_type == BT_H4_ACL ? 4 : m_type == BT_H4_SCO ? 3 : 2;
                if (m_len < header) continue;
                const size_t body = m_type == BT_H4_ACL ? (size_t)(m_buf[2] | m_buf[3] << 8) : m_type == BT_H4_SCO ? m_buf[2] : m_buf[1];
                m_want = header + body;
                if (m_want > MAX_PACKET) {
                    m_droppedPackets++;
                    m_skip = body;
                    if (m_skip == 0) m_type = 0;
                    continue;
                }
            }
            if (m_len == m_want) {
                emit(m_type, (const uint8_t*)m_buf, m_len);
                m_type = 0;
            }
        }
    }

private:
    uint8_t m_buf[MAX_PACKET];
    uint8_t m_type = 0;
    size_t m_len = 0, m_want = 0, m_skip = 0;
    uint32_t m_bad = 0, m_droppedPackets = 0;
};

} // namespace platform
