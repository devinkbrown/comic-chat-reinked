// SPDX-License-Identifier: MIT
#include "script_sockets.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <deque>
#include <map>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using SockFd = SOCKET;
using PollFd = WSAPOLLFD;
static constexpr SockFd kBadFd = INVALID_SOCKET;
static int sockErr() { return WSAGetLastError(); }
static void closeFd(SockFd fd) { if (fd != kBadFd) closesocket(fd); }
static bool isWouldBlock(int e) { return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS || e == WSAEALREADY; }
static void setNonBlock(SockFd fd) { u_long on = 1; ioctlsocket(fd, FIONBIO, &on); }
static int sockPoll(PollFd* fds, unsigned long n, int timeout) { return WSAPoll(fds, n, timeout); }
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
using SockFd = int;
using PollFd = struct pollfd;
static constexpr SockFd kBadFd = -1;
static int sockErr() { return errno; }
static void closeFd(SockFd fd) { if (fd >= 0) ::close(fd); }
static bool isWouldBlock(int e) { return e == EAGAIN || e == EWOULDBLOCK || e == EINPROGRESS || e == EALREADY; }
static void setNonBlock(SockFd fd) {
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}
static int sockPoll(PollFd* fds, nfds_t n, int timeout) { return ::poll(fds, n, timeout); }
#endif

namespace comic_script {
namespace {

constexpr std::size_t kMaxSockets = 32;
constexpr std::size_t kMaxBuffer = 1024 * 1024;
constexpr long long kConnectTimeoutMs = 15000;

std::string lowerName(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool wildMatchCI(const std::string& pat, const std::string& text) {
    size_t p = 0, t = 0, star = std::string::npos, back = 0;
    while (t < text.size()) {
        if (p < pat.size() && (pat[p] == '?' || std::tolower(static_cast<unsigned char>(pat[p])) ==
                                                 std::tolower(static_cast<unsigned char>(text[t])))) {
            ++p; ++t;
        } else if (p < pat.size() && pat[p] == '*') {
            star = p++; back = t;
        } else if (star != std::string::npos) {
            p = star + 1; t = ++back;
        } else return false;
    }
    while (p < pat.size() && pat[p] == '*') ++p;
    return p == pat.size();
}

void ensureWinsock() {
#ifdef _WIN32
    static const bool started = [] {
        WSADATA data{};
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    (void)started;
#endif
}

std::string addrToString(const sockaddr_storage& ss) {
    char buf[INET6_ADDRSTRLEN]{};
    if (ss.ss_family == AF_INET) {
        const auto* a = reinterpret_cast<const sockaddr_in*>(&ss);
        inet_ntop(AF_INET, &a->sin_addr, buf, sizeof buf);
    } else if (ss.ss_family == AF_INET6) {
        const auto* a = reinterpret_cast<const sockaddr_in6*>(&ss);
        inet_ntop(AF_INET6, &a->sin6_addr, buf, sizeof buf);
    }
    return buf;
}

int portOf(const sockaddr_storage& ss) {
    if (ss.ss_family == AF_INET) return ntohs(reinterpret_cast<const sockaddr_in*>(&ss)->sin_port);
    if (ss.ss_family == AF_INET6) return ntohs(reinterpret_cast<const sockaddr_in6*>(&ss)->sin6_port);
    return 0;
}

struct Entry {
    SocketInfo info;
    SockFd fd = kBadFd;
    std::string rxBuf;
    std::string txBuf;
    std::string host;
    std::unique_ptr<TlsSocketOps> tls;
    bool tlsReady = false;
    bool openFired = false;
    bool closing = false;
    std::string pendingPeerIp;
    int pendingPeerPort = 0;
    std::deque<SockFd> pendingAccepts;

    ~Entry() {
        for (SockFd p : pendingAccepts) closeFd(p);
        closeFd(fd);
    }
};

} // namespace

struct ScriptSockets::Impl {
    Host& host;
    std::map<std::string, std::unique_ptr<Entry>> sockets;

    explicit Impl(Host& h) : host(h) { ensureWinsock(); }

    void flushTx(Entry& e) {
        if (e.fd == kBadFd || e.txBuf.empty()) return;
        const auto sent = ::send(e.fd, e.txBuf.data(),
#ifdef _WIN32
                                 int(e.txBuf.size()),
#else
                                 e.txBuf.size(),
#endif
                                 0);
        if (sent > 0) {
            e.txBuf.erase(0, std::size_t(sent));
            e.info.sent += std::uint64_t(sent);
            e.info.sq = e.txBuf.size();
        }
    }
};

ScriptSockets::ScriptSockets(Host& host) : impl_(std::make_unique<Impl>(host)) {}
ScriptSockets::~ScriptSockets() { closeAll(); }

bool ScriptSockets::openTcp(const std::string& name, const std::string& host, int port, bool tls,
                            const std::string& bindIp, std::string& error) {
    const std::string key = lowerName(name);
    if (key.empty() || port <= 0 || port > 65535) { error = "invalid socket name or port"; return false; }
    if (impl_->sockets.count(key)) { error = "socket already exists: " + name; return false; }
    if (impl_->sockets.size() >= kMaxSockets) { error = "too many open sockets"; return false; }

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    const std::string portStr = std::to_string(port);
    if (getaddrinfo(host.c_str(), portStr.c_str(), &hints, &res) != 0 || !res) {
        error = "could not resolve host: " + host;
        return false;
    }

    SockFd fd = kBadFd;
    int lastErr = 0;
    sockaddr_storage peer{};
    for (addrinfo* p = res; p; p = p->ai_next) {
        fd = ::socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd == kBadFd) { lastErr = sockErr(); continue; }
        setNonBlock(fd);
        if (!bindIp.empty()) {
            addrinfo bh{}, *bres = nullptr;
            bh.ai_family = p->ai_family;
            bh.ai_socktype = SOCK_STREAM;
            if (getaddrinfo(bindIp.c_str(), nullptr, &bh, &bres) == 0 && bres) {
                ::bind(fd, bres->ai_addr, int(bres->ai_addrlen));
                freeaddrinfo(bres);
            }
        }
        const int rc = ::connect(fd, p->ai_addr, int(p->ai_addrlen));
        if (rc == 0 || isWouldBlock(sockErr())) {
            std::memcpy(&peer, p->ai_addr, p->ai_addrlen);
            lastErr = 0;
            break;
        }
        lastErr = sockErr();
        closeFd(fd);
        fd = kBadFd;
    }
    freeaddrinfo(res);
    if (fd == kBadFd) {
        error = "connect failed (err " + std::to_string(lastErr) + ")";
        return false;
    }

    auto entry = std::make_unique<Entry>();
    entry->fd = fd;
    entry->host = host;
    entry->info.name = name;
    entry->info.type = "tcp";
    entry->info.status = "connecting";
    entry->info.addr = addrToString(peer);
    entry->info.port = port;
    entry->info.ssl = tls;
    entry->info.bindAddr = bindIp;
    if (tls) {
        entry->tls = impl_->host.createTlsSocket();
        if (!entry->tls) {
            error = "TLS is not available in this client";
            return false;
        }
    }
    impl_->sockets[key] = std::move(entry);
    return true;
}

bool ScriptSockets::listenTcp(const std::string& name, int port, const std::string& bindIp, std::string& error) {
    const std::string key = lowerName(name);
    if (key.empty() || port < 0 || port > 65535) { error = "invalid socket name or port"; return false; }
    if (impl_->sockets.count(key)) { error = "socket already exists: " + name; return false; }
    if (impl_->sockets.size() >= kMaxSockets) { error = "too many open sockets"; return false; }

    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    const std::string portStr = std::to_string(port);
    const char* node = bindIp.empty() ? "127.0.0.1" : bindIp.c_str();
    if (getaddrinfo(node, portStr.c_str(), &hints, &res) != 0 || !res) {
        error = "could not bind address";
        return false;
    }
    SockFd fd = ::socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd == kBadFd) { freeaddrinfo(res); error = "socket() failed"; return false; }
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof yes);
    setNonBlock(fd);
    if (::bind(fd, res->ai_addr, int(res->ai_addrlen)) != 0 || ::listen(fd, 8) != 0) {
        const int e = sockErr();
        freeaddrinfo(res);
        closeFd(fd);
        error = "listen failed (err " + std::to_string(e) + ")";
        return false;
    }
    freeaddrinfo(res);

    sockaddr_storage local{};
    socklen_t len = sizeof local;
    getsockname(fd, reinterpret_cast<sockaddr*>(&local), &len);

    auto entry = std::make_unique<Entry>();
    entry->fd = fd;
    entry->info.name = name;
    entry->info.type = "listen";
    entry->info.status = "listening";
    entry->info.bindAddr = addrToString(local);
    entry->info.bindPort = portOf(local);
    entry->info.port = entry->info.bindPort;
    impl_->sockets[key] = std::move(entry);
    return true;
}

bool ScriptSockets::acceptTcp(const std::string& listenName, const std::string& newName, std::string& error) {
    auto it = impl_->sockets.find(lowerName(listenName));
    if (it == impl_->sockets.end() || it->second->info.type != "listen") {
        error = "no listening socket: " + listenName;
        return false;
    }
    if (it->second->pendingAccepts.empty()) { error = "no pending connection"; return false; }
    const std::string key = lowerName(newName);
    if (impl_->sockets.count(key)) { error = "socket already exists: " + newName; return false; }
    if (impl_->sockets.size() >= kMaxSockets) { error = "too many open sockets"; return false; }

    SockFd client = it->second->pendingAccepts.front();
    it->second->pendingAccepts.pop_front();
    setNonBlock(client);
    sockaddr_storage peer{};
    socklen_t len = sizeof peer;
    getpeername(client, reinterpret_cast<sockaddr*>(&peer), &len);
    auto entry = std::make_unique<Entry>();
    entry->fd = client;
    entry->openFired = true;
    entry->info.name = newName;
    entry->info.type = "tcp";
    entry->info.status = "active";
    entry->info.addr = addrToString(peer);
    entry->info.port = portOf(peer);
    impl_->sockets[key] = std::move(entry);
    return true;
}

bool ScriptSockets::openUdp(const std::string& name, int localPort, const std::string& bindIp, std::string& error) {
    const std::string key = lowerName(name);
    if (impl_->sockets.count(key)) { error = "socket already exists: " + name; return false; }
    if (impl_->sockets.size() >= kMaxSockets) { error = "too many open sockets"; return false; }
    SockFd fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd == kBadFd) { error = "udp socket() failed"; return false; }
    setNonBlock(fd);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(uint16_t(localPort < 0 ? 0 : localPort));
    addr.sin_addr.s_addr = bindIp.empty() ? htonl(INADDR_ANY) : inet_addr(bindIp.c_str());
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
        closeFd(fd);
        error = "udp bind() failed";
        return false;
    }
    sockaddr_storage local{};
    socklen_t len = sizeof local;
    getsockname(fd, reinterpret_cast<sockaddr*>(&local), &len);
    auto entry = std::make_unique<Entry>();
    entry->fd = fd;
    entry->openFired = true;
    entry->info.name = name;
    entry->info.type = "udp";
    entry->info.status = "active";
    entry->info.bindAddr = addrToString(local);
    entry->info.bindPort = portOf(local);
    entry->info.port = entry->info.bindPort;
    impl_->sockets[key] = std::move(entry);
    return true;
}

bool ScriptSockets::sendUdp(const std::string& name, const std::string& host, int port,
                            const std::string& data, std::string& error) {
    auto it = impl_->sockets.find(lowerName(name));
    if (it == impl_->sockets.end() || it->second->info.type != "udp") {
        // Auto-open ephemeral UDP socket if missing.
        if (!openUdp(name, 0, {}, error)) return false;
        it = impl_->sockets.find(lowerName(name));
    }
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    const std::string portStr = std::to_string(port);
    if (getaddrinfo(host.c_str(), portStr.c_str(), &hints, &res) != 0 || !res) {
        error = "could not resolve udp host";
        return false;
    }
    const auto sent = ::sendto(it->second->fd, data.data(),
#ifdef _WIN32
                               int(data.size()),
#else
                               data.size(),
#endif
                               0, res->ai_addr, int(res->ai_addrlen));
    freeaddrinfo(res);
    if (sent < 0) { error = "sendto failed"; return false; }
    it->second->info.sent += std::uint64_t(sent);
    return true;
}

bool ScriptSockets::write(const std::string& name, const std::string& data, std::string& error) {
    auto it = impl_->sockets.find(lowerName(name));
    if (it == impl_->sockets.end()) { error = "no such socket: " + name; return false; }
    Entry& e = *it->second;
    std::string payload = data;
    if (e.tls) {
        if (!e.tlsReady) { error = "TLS handshake not complete"; return false; }
        std::string wire;
        if (!e.tls->send(data, wire, error)) return false;
        payload = std::move(wire);
    }
    if (e.txBuf.size() + payload.size() > kMaxBuffer) { error = "send buffer full"; return false; }
    e.txBuf += payload;
    e.info.sq = e.txBuf.size();
    impl_->flushTx(e);
    return true;
}

std::size_t ScriptSockets::read(const std::string& name, bool raw, std::size_t maxBytes, std::string& out) {
    out.clear();
    auto it = impl_->sockets.find(lowerName(name));
    if (it == impl_->sockets.end()) return 0;
    Entry& e = *it->second;
    if (e.rxBuf.empty()) return 0;
    if (raw) {
        const std::size_t n = (std::min)(e.rxBuf.size(), maxBytes == 0 ? std::size_t(4096) : maxBytes);
        out = e.rxBuf.substr(0, n);
        e.rxBuf.erase(0, n);
        e.info.rq = e.rxBuf.size();
        return n;
    }
    const auto nl = e.rxBuf.find('\n');
    if (nl == std::string::npos) return 0;
    out = e.rxBuf.substr(0, nl);
    if (!out.empty() && out.back() == '\r') out.pop_back();
    const std::size_t consumed = nl + 1;
    e.rxBuf.erase(0, consumed);
    e.info.rq = e.rxBuf.size();
    return consumed;
}

bool ScriptSockets::close(const std::string& name) {
    auto it = impl_->sockets.find(lowerName(name));
    if (it == impl_->sockets.end()) return false;
    Entry& e = *it->second;
    if (e.tls && e.fd != kBadFd) {
        std::string wire;
        e.tls->close(wire);
        if (!wire.empty()) {
            ::send(e.fd, wire.data(),
#ifdef _WIN32
                   int(wire.size()),
#else
                   wire.size(),
#endif
                   0);
        }
    }
    impl_->sockets.erase(it);
    return true;
}

void ScriptSockets::closeAll() { impl_->sockets.clear(); }

bool ScriptSockets::rename(const std::string& oldName, const std::string& newName, std::string& error) {
    const std::string ok = lowerName(oldName), nk = lowerName(newName);
    auto it = impl_->sockets.find(ok);
    if (it == impl_->sockets.end()) { error = "no such socket: " + oldName; return false; }
    if (impl_->sockets.count(nk)) { error = "socket already exists: " + newName; return false; }
    auto node = impl_->sockets.extract(it);
    node.key() = nk;
    node.mapped()->info.name = newName;
    impl_->sockets.insert(std::move(node));
    return true;
}

bool ScriptSockets::setMark(const std::string& name, const std::string& mark) {
    auto it = impl_->sockets.find(lowerName(name));
    if (it == impl_->sockets.end()) return false;
    it->second->info.mark = mark;
    return true;
}

bool ScriptSockets::setPaused(const std::string& name, bool paused) {
    auto it = impl_->sockets.find(lowerName(name));
    if (it == impl_->sockets.end()) return false;
    it->second->info.paused = paused;
    return true;
}

bool ScriptSockets::info(const std::string& name, SocketInfo& out) const {
    auto it = impl_->sockets.find(lowerName(name));
    if (it == impl_->sockets.end()) return false;
    out = it->second->info;
    return true;
}

std::vector<SocketInfo> ScriptSockets::list(const std::string& wildcard) const {
    std::vector<SocketInfo> out;
    for (const auto& [k, v] : impl_->sockets)
        if (wildMatchCI(wildcard, v->info.name)) out.push_back(v->info);
    return out;
}

std::vector<SocketEvent> ScriptSockets::poll(long long nowMs) {
    std::vector<SocketEvent> events;
    if (impl_->sockets.empty()) return events;

    std::vector<PollFd> fds;
    std::vector<std::string> keys;
    fds.reserve(impl_->sockets.size());
    keys.reserve(impl_->sockets.size());
    for (auto& [k, e] : impl_->sockets) {
        if (e->info.createdMs == 0) e->info.createdMs = nowMs;
        PollFd pfd{};
        pfd.fd = e->fd;
        if (!e->info.paused) pfd.events |= POLLIN;
        if (e->info.status == "connecting" || !e->txBuf.empty()) pfd.events |= POLLOUT;
        fds.push_back(pfd);
        keys.push_back(k);
    }

    sockPoll(fds.data(),
#ifdef _WIN32
             static_cast<unsigned long>(fds.size()),
#else
             static_cast<nfds_t>(fds.size()),
#endif
             0);

    std::vector<std::string> toErase;
    for (size_t i = 0; i < keys.size(); ++i) {
        auto it = impl_->sockets.find(keys[i]);
        if (it == impl_->sockets.end()) continue;
        Entry& e = *it->second;
        const short rev = fds[i].revents;

        // Connect timeout.
        if (e.info.status == "connecting" && nowMs - e.info.createdMs > kConnectTimeoutMs) {
            e.info.err = 1;
            e.info.errMsg = "connection timed out";
            events.push_back({"SOCKOPEN", e.info.name, 1, e.info.errMsg, e.info.addr, e.info.port});
            toErase.push_back(keys[i]);
            continue;
        }

        // TCP connect completion.
        if (e.info.status == "connecting" && (rev & (POLLOUT | POLLERR | POLLHUP))) {
            int soErr = 0;
            socklen_t len = sizeof soErr;
            getsockopt(e.fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soErr), &len);
            if (soErr != 0) {
                e.info.err = soErr;
                e.info.errMsg = "connect error " + std::to_string(soErr);
                events.push_back({"SOCKOPEN", e.info.name, soErr, e.info.errMsg, e.info.addr, e.info.port});
                toErase.push_back(keys[i]);
                continue;
            }
            if (e.tls) {
                e.info.status = "tls";
                std::string wire, err;
                if (!e.tls->start(e.host, true, wire, err)) {
                    e.info.err = 2;
                    e.info.errMsg = err;
                    events.push_back({"SOCKOPEN", e.info.name, 2, err, e.info.addr, e.info.port});
                    toErase.push_back(keys[i]);
                    continue;
                }
                e.txBuf += wire;
                impl_->flushTx(e);
            } else {
                e.info.status = "active";
                e.openFired = true;
                events.push_back({"SOCKOPEN", e.info.name, 0, {}, e.info.addr, e.info.port});
            }
        }

        // Flush pending writes.
        if (!e.txBuf.empty() && (rev & POLLOUT)) {
            const std::size_t before = e.txBuf.size();
            impl_->flushTx(e);
            if (e.txBuf.empty() && before > 0 && e.info.status == "active")
                events.push_back({"SOCKWRITE", e.info.name, 0, {}, e.info.addr, e.info.port});
        }

        // Listening socket accept.
        if (e.info.type == "listen" && (rev & POLLIN)) {
            sockaddr_storage peer{};
            socklen_t plen = sizeof peer;
            SockFd acc = ::accept(e.fd, reinterpret_cast<sockaddr*>(&peer), &plen);
            if (acc != kBadFd) {
                e.pendingAccepts.push_back(acc);
                events.push_back({"SOCKLISTEN", e.info.name, 0, {}, addrToString(peer), portOf(peer)});
            }
            continue;
        }

        // UDP receive.
        if (e.info.type == "udp" && (rev & POLLIN)) {
            char buf[8192];
            sockaddr_storage peer{};
            socklen_t plen = sizeof peer;
            const auto got = ::recvfrom(e.fd, buf, sizeof buf, 0, reinterpret_cast<sockaddr*>(&peer), &plen);
            if (got > 0) {
                if (e.rxBuf.size() + std::size_t(got) <= kMaxBuffer) {
                    e.rxBuf.append(buf, std::size_t(got));
                    e.info.rcvd += std::uint64_t(got);
                    e.info.rq = e.rxBuf.size();
                }
                events.push_back({"UDPREAD", e.info.name, 0, {}, addrToString(peer), portOf(peer)});
            }
            continue;
        }

        // TCP receive.
        if (e.info.type == "tcp" && (e.info.status == "active" || e.info.status == "tls") && (rev & (POLLIN | POLLHUP | POLLERR))) {
            char buf[8192];
            const auto got = ::recv(e.fd, buf, sizeof buf, 0);
            if (got > 0) {
                const std::string chunk(buf, std::size_t(got));
                e.info.rcvd += std::uint64_t(got);
                if (e.tls) {
                    std::string outWire, outPlain, err;
                    bool ready = false, peerClosed = false;
                    if (!e.tls->receive(chunk, outWire, outPlain, ready, peerClosed, err)) {
                        e.info.err = 3;
                        e.info.errMsg = err;
                        if (!e.openFired) events.push_back({"SOCKOPEN", e.info.name, 3, err, e.info.addr, e.info.port});
                        else events.push_back({"SOCKCLOSE", e.info.name, 3, err, e.info.addr, e.info.port});
                        toErase.push_back(keys[i]);
                        continue;
                    }
                    if (!outWire.empty()) { e.txBuf += outWire; impl_->flushTx(e); }
                    if (ready && !e.tlsReady) {
                        e.tlsReady = true;
                        e.info.status = "active";
                        e.openFired = true;
                        events.push_back({"SOCKOPEN", e.info.name, 0, {}, e.info.addr, e.info.port});
                    }
                    if (!outPlain.empty() && e.rxBuf.size() + outPlain.size() <= kMaxBuffer) {
                        e.rxBuf += outPlain;
                        e.info.rq = e.rxBuf.size();
                        events.push_back({"SOCKREAD", e.info.name, 0, {}, e.info.addr, e.info.port});
                    }
                    if (peerClosed) {
                        events.push_back({"SOCKCLOSE", e.info.name, 0, {}, e.info.addr, e.info.port});
                        toErase.push_back(keys[i]);
                    }
                } else {
                    if (e.rxBuf.size() + chunk.size() <= kMaxBuffer) {
                        e.rxBuf += chunk;
                        e.info.rq = e.rxBuf.size();
                    }
                    events.push_back({"SOCKREAD", e.info.name, 0, {}, e.info.addr, e.info.port});
                }
            } else if (got == 0) {
                events.push_back({"SOCKCLOSE", e.info.name, 0, {}, e.info.addr, e.info.port});
                toErase.push_back(keys[i]);
            } else if (!isWouldBlock(sockErr())) {
                e.info.err = sockErr();
                e.info.errMsg = "recv error " + std::to_string(e.info.err);
                events.push_back({"SOCKCLOSE", e.info.name, e.info.err, e.info.errMsg, e.info.addr, e.info.port});
                toErase.push_back(keys[i]);
            }
        }
    }

    for (const auto& k : toErase) impl_->sockets.erase(k);
    return events;
}

} // namespace comic_script
