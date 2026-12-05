// SPDX-License-Identifier: MIT
#include "fast_connect.h"

#include <cstring>

#ifdef Q_OS_WIN
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace fast_connect_os {
namespace {
void tune(qintptr fd) {
    const int on = 1;
    // Chat lines are small and should leave at once.
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof on);
    // Probe after a minute of silence so a dead route is noticed.
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char*>(&on), sizeof on);
    [[maybe_unused]] const int idle = 60, interval = 15, count = 4;
#if defined(TCP_KEEPIDLE)
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, reinterpret_cast<const char*>(&idle), sizeof idle);
#elif defined(TCP_KEEPALIVE)
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPALIVE, reinterpret_cast<const char*>(&idle), sizeof idle);
#endif
#ifdef TCP_KEEPINTVL
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, reinterpret_cast<const char*>(&interval), sizeof interval);
#endif
#ifdef TCP_KEEPCNT
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, reinterpret_cast<const char*>(&count), sizeof count);
#endif
}
qintptr open(int family) {
#ifdef Q_OS_LINUX
    // Multipath TCP (Linux 5.6+) can use several paths at once; the kernel
    // falls back to TCP when the server does not offer it.
    int fd = ::socket(family, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 262 /* IPPROTO_MPTCP */);
    if (fd < 0) fd = ::socket(family, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, IPPROTO_TCP);
    return fd;
#elif defined(Q_OS_WIN)
    const SOCKET s = WSASocketW(family, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    if (s == INVALID_SOCKET) return -1;
    u_long on = 1;
    if (ioctlsocket(s, FIONBIO, &on) != 0) { closesocket(s); return -1; }
    return qintptr(s);
#else
    const int fd = ::socket(family, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return -1;
    const int flags = fcntl(fd, F_GETFL);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) {
        ::close(fd);
        return -1;
    }
#ifdef SO_NOSIGPIPE
    const int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
    return fd;
#endif
}
} // namespace

qintptr start(const QHostAddress& address, quint16 port, bool& connected) {
    connected = false;
    sockaddr_storage storage{};
    socklen_t length = 0;
    int family = 0;
    if (address.protocol() == QAbstractSocket::IPv6Protocol) {
        auto* sa = reinterpret_cast<sockaddr_in6*>(&storage);
        sa->sin6_family = AF_INET6;
        sa->sin6_port = htons(port);
        const Q_IPV6ADDR raw = address.toIPv6Address();
        std::memcpy(&sa->sin6_addr, raw.c, 16);
        sa->sin6_scope_id = address.scopeId().toUInt();
        length = sizeof *sa;
        family = AF_INET6;
    } else {
        auto* sa = reinterpret_cast<sockaddr_in*>(&storage);
        sa->sin_family = AF_INET;
        sa->sin_port = htons(port);
        sa->sin_addr.s_addr = htonl(address.toIPv4Address());
        length = sizeof *sa;
        family = AF_INET;
    }
    const qintptr fd = open(family);
    if (fd < 0) return -1;
    tune(fd);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&storage), length) == 0) {
        connected = true;
        return fd;
    }
#ifdef Q_OS_WIN
    const bool pending = WSAGetLastError() == WSAEWOULDBLOCK;
#else
    const bool pending = errno == EINPROGRESS;
#endif
    if (!pending) {
        close(fd);
        return -1;
    }
    return fd;
}

int result(qintptr fd) {
    int error = 0;
    socklen_t length = sizeof error;
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &length) != 0) return -1;
    return error;
}

void close(qintptr fd) {
    if (fd < 0) return;
#ifdef Q_OS_WIN
    closesocket(SOCKET(fd));
#else
    ::close(int(fd));
#endif
}
} // namespace fast_connect_os
