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

#define SHUT_WR SD_SEND
#define MSG_DONTWAIT 0x40000000 // Winsock にはないので、下の recv() と recvfrom() で読み替える

struct TestPollFd {
    int fd;
    short events, revents;
};
inline int testPoll(TestPollFd* p, int n, int ms) {
    WSAPOLLFD w[8];
    if (n > 8) return -1;
    for (int i = 0; i < n; i++) w[i] = {(SOCKET)p[i].fd, p[i].events, 0};
    const int r = WSAPoll(w, (ULONG)n, ms);
    for (int i = 0; i < n; i++) p[i].revents = w[i].revents;
    return r;
}
// 待たずに読むときに、読むものがなければ true
inline bool testWouldWait(int fd, int flags) {
    if (!(flags & MSG_DONTWAIT)) return false;
    TestPollFd p = {fd, POLLIN, 0};
    return testPoll(&p, 1, 0) <= 0;
}
#define pollfd TestPollFd
#define poll testPoll

// Winsock は char* と int を取る。引数の型を合わせる (ソケットの番号は int で持てる大きさ)
template <class T, class N> inline int send(int fd, const T* d, N n, int flags) {
    return ::send((SOCKET)fd, (const char*)d, (int)n, flags);
}
template <class T, class N> inline int recv(int fd, T* d, N n, int flags) {
    if (testWouldWait(fd, flags)) return -1;
    return ::recv((SOCKET)fd, (char*)d, (int)n, flags & ~MSG_DONTWAIT);
}
template <class T, class N> inline int sendto(int fd, const T* d, N n, int flags, const sockaddr* to, socklen_t len) {
    return ::sendto((SOCKET)fd, (const char*)d, (int)n, flags, to, len);
}
template <class T, class N> inline int recvfrom(int fd, T* d, N n, int flags, sockaddr* from, socklen_t* len) {
    if (testWouldWait(fd, flags)) return -1;
    return ::recvfrom((SOCKET)fd, (char*)d, (int)n, flags & ~MSG_DONTWAIT, from, len);
}
template <class T> inline int setsockopt(int fd, int level, int name, const T* value, size_t len) {
    return ::setsockopt((SOCKET)fd, level, name, (const char*)value, (int)len);
}
#define close closesocket
