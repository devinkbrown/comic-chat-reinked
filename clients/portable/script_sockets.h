// SPDX-License-Identifier: MIT
// Cross-platform non-blocking TCP/UDP/TLS sockets for mIRC scripting (/sock*).
#pragma once

#include "scripting.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace comic_script {

struct SocketEvent {
    std::string type;  // SOCKOPEN, SOCKREAD, SOCKWRITE, SOCKCLOSE, SOCKLISTEN, UDPREAD
    std::string name;
    int err = 0;
    std::string errMsg;
    std::string peerIp;
    int peerPort = 0;
};

struct SocketInfo {
    std::string name;
    std::string type;   // tcp, listen, udp
    std::string status; // connecting, active, listening, closed
    std::string addr;
    int port = 0;
    std::string mark;
    std::string bindAddr;
    int bindPort = 0;
    bool ssl = false;
    bool paused = false;
    std::uint64_t sent = 0;
    std::uint64_t rcvd = 0;
    std::size_t sq = 0;
    std::size_t rq = 0;
    int err = 0;
    std::string errMsg;
    long long createdMs = 0;
};

class ScriptSockets {
public:
    explicit ScriptSockets(Host& host);
    ~ScriptSockets();
    ScriptSockets(const ScriptSockets&) = delete;
    ScriptSockets& operator=(const ScriptSockets&) = delete;

    bool openTcp(const std::string& name, const std::string& host, int port, bool tls,
                 const std::string& bindIp, std::string& error);
    bool listenTcp(const std::string& name, int port, const std::string& bindIp, std::string& error);
    bool acceptTcp(const std::string& listenName, const std::string& newName, std::string& error);
    bool openUdp(const std::string& name, int localPort, const std::string& bindIp, std::string& error);
    bool sendUdp(const std::string& name, const std::string& host, int port, const std::string& data, std::string& error);
    bool write(const std::string& name, const std::string& data, std::string& error);
    // Reads a line (until \n, stripping \r\n) or up to maxBytes if raw == true.
    // Returns bytes placed in out (or 0 if waiting for more data).
    std::size_t read(const std::string& name, bool raw, std::size_t maxBytes, std::string& out);
    bool close(const std::string& name);
    void closeAll();
    bool rename(const std::string& oldName, const std::string& newName, std::string& error);
    bool setMark(const std::string& name, const std::string& mark);
    bool setPaused(const std::string& name, bool paused);
    bool info(const std::string& name, SocketInfo& out) const;
    std::vector<SocketInfo> list(const std::string& wildcard = "*") const;
    std::vector<SocketEvent> poll(long long nowMs);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace comic_script
