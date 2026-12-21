// SPDX-License-Identifier: MIT
// Header-only ArmorTLS memory-BIO adapter for outbound script sockets (/sockopen -e).
#pragma once

#include "scripting.h"
#include "../../armortls/armor_tls.h"

#include <cstdint>
#include <ctime>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace comic_script {

class ArmorScriptTls final : public TlsSocketOps {
public:
    using RootLoader = std::function<std::vector<std::string>()>;

    explicit ArmorScriptTls(RootLoader loader = {}, bool windowsSystemTrust = false)
        : loader_(std::move(loader)), windowsSystemTrust_(windowsSystemTrust) {}

    ~ArmorScriptTls() override {
        if (client_) { cc_armor_destroy(client_); client_ = nullptr; }
    }

    bool start(const std::string& host, bool verify, std::string& outWire, std::string& error) override {
        outWire.clear();
        if (client_) { cc_armor_destroy(client_); client_ = nullptr; }
        std::vector<std::string> rawRoots;
        if (verify && loader_) rawRoots = loader_();
        static const std::string placeholder("\x30\x03\x02\x01\x00", 5);
        std::vector<cc_armor_bytes> anchors;
        for (const auto& r : rawRoots) anchors.push_back(bytesOf(r));
        if (anchors.empty() && !verify) anchors.push_back(bytesOf(placeholder));
        if (anchors.empty()) {
            error = "No trusted certificate authorities available for script TLS";
            return false;
        }
        const char* err = cc_armor_create(&client_, bytesOf(host), anchors.data(), anchors.size(),
                                          std::int64_t(std::time(nullptr)), windowsSystemTrust_ ? 1 : 0);
        if (!err && !verify) err = cc_armor_allow_unverified(client_);
        cc_armor_output out{};
        if (!err) err = cc_armor_start(client_, &out);
        if (err) {
            error = err;
            if (client_) { cc_armor_destroy(client_); client_ = nullptr; }
            return false;
        }
        if (out.wire.data && out.wire.size) outWire.assign(reinterpret_cast<const char*>(out.wire.data), out.wire.size);
        return true;
    }

    bool receive(const std::string& inWire, std::string& outWire, std::string& outPlain,
                 bool& ready, bool& peerClosed, std::string& error) override {
        outWire.clear();
        outPlain.clear();
        ready = false;
        peerClosed = false;
        if (!client_) { error = "TLS not started"; return false; }
        cc_armor_output out{};
        const char* err = cc_armor_receive(client_, bytesOf(inWire), &out);
        if (err) { error = err; return false; }
        if (out.wire.data && out.wire.size) outWire.assign(reinterpret_cast<const char*>(out.wire.data), out.wire.size);
        if (out.plain.data && out.plain.size) outPlain.assign(reinterpret_cast<const char*>(out.plain.data), out.plain.size);
        ready = out.ready != 0;
        peerClosed = out.peer_closed != 0;
        return true;
    }

    bool send(const std::string& inPlain, std::string& outWire, std::string& error) override {
        outWire.clear();
        if (!client_) { error = "TLS not started"; return false; }
        cc_armor_output out{};
        const char* err = cc_armor_send(client_, bytesOf(inPlain), &out);
        if (err) { error = err; return false; }
        if (out.wire.data && out.wire.size) outWire.assign(reinterpret_cast<const char*>(out.wire.data), out.wire.size);
        return true;
    }

    void close(std::string& outWire) override {
        outWire.clear();
        if (!client_) return;
        cc_armor_output out{};
        if (!cc_armor_close(client_, &out) && out.wire.data && out.wire.size)
            outWire.assign(reinterpret_cast<const char*>(out.wire.data), out.wire.size);
        cc_armor_destroy(client_);
        client_ = nullptr;
    }

private:
    static cc_armor_bytes bytesOf(const std::string& s) {
        return {reinterpret_cast<const std::uint8_t*>(s.data()), s.size()};
    }
    RootLoader loader_;
    bool windowsSystemTrust_ = false;
    cc_armor_client* client_ = nullptr;
};

} // namespace comic_script
