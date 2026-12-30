// host_nat_test.cpp を Windows (Winsock) で動かすための読み替え。試験の本文は POSIX の書き方のままにする。
// ほかのヘッダをすべて読んだあとに読む
#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include <unistd.h>
#undef far
#undef near

namespace {
struct TestNetInit { // HostNat を作る前にソケットを開くので、試験でも WSAStartup() する
    TestNetInit() {
        WSADATA d;
        WSAStartup(MAKEWORD(2, 2), &d);
    }
    ~TestNetInit() { WSACleanup(); }
} testNetInit;
} // namespace

using Sock = SOCKET;
const Sock kNoSock = INVALID_SOCKET;

#define SHUT_WR SD_SEND
#define MSG_DONTWAIT 0x40000000 // Winsock にはないので、下の recv() と recvfrom() で読み替える

struct TestPollFd {
    Sock fd;
    short events, revents;
};
inline int testPoll(TestPollFd* p, int n, int ms) {
    WSAPOLLFD w[8];
    if (n > 8) return -1;
    for (int i = 0; i < n; i++) w[i] = {p[i].fd, p[i].events, 0};
    const int r = WSAPoll(w, (ULONG)n, ms);
    for (int i = 0; i < n; i++) p[i].revents = w[i].revents;
    return r;
}
// 待たずに読むときに、読むものがなければ true
inline bool testWouldWait(Sock fd, int flags) {
    if (!(flags & MSG_DONTWAIT)) return false;
    TestPollFd p = {fd, POLLIN, 0};
    return testPoll(&p, 1, 0) <= 0;
}
#define pollfd TestPollFd
#define poll testPoll

// Winsock は char* と int を取るので、引数の型を合わせる。recv() と recvfrom() は、引数の型が Winsock のものと同じでも
// MSG_DONTWAIT を読み替えるよう、マクロで差し替える
template <class T, class N> inline int send(Sock fd, const T* d, N n, int flags) {
    return ::send(fd, (const char*)d, (int)n, flags);
}
template <class T, class N> inline int testRecv(Sock fd, T* d, N n, int flags) {
    if (testWouldWait(fd, flags)) return -1;
    return ::recv(fd, (char*)d, (int)n, flags & ~MSG_DONTWAIT);
}
template <class T, class N> inline int sendto(Sock fd, const T* d, N n, int flags, const sockaddr* to, socklen_t len) {
    return ::sendto(fd, (const char*)d, (int)n, flags, to, len);
}
template <class T, class N> inline int testRecvfrom(Sock fd, T* d, N n, int flags, sockaddr* from, socklen_t* len) {
    if (testWouldWait(fd, flags)) return -1;
    return ::recvfrom(fd, (char*)d, (int)n, flags & ~MSG_DONTWAIT, from, len);
}
template <class T> inline int setsockopt(Sock fd, int level, int name, const T* value, size_t len) {
    return ::setsockopt(fd, level, name, (const char*)value, (int)len);
}
#define recv testRecv
#define recvfrom testRecvfrom
#define close closesocket
