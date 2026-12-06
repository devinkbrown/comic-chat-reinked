// SPDX-License-Identifier: AGPL-3.0-or-later
#include "onyx_directory.h"
#include <algorithm>

namespace onyx {
bool DirectoryReview::begin(const QByteArray &account, const std::string &serverPrefix) {
    if (stage == State::collecting || account.isEmpty() || account.size() > 64 || serverPrefix.empty() ||
        serverPrefix.find_first_of(" !@\r\n") != std::string::npos ||
        !std::all_of(account.begin(), account.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                   QByteArrayView("_.@-").contains(c);
        }))
        return false;
    if (!server.empty() && server != serverPrefix)
        reset();
    requested = account.toLower();
    server = serverPrefix;
    rows.clear();
    stage = State::collecting;
    return true;
}
void DirectoryReview::fail() {
    rows.clear();
    pins.remove(requested);
    stage = State::failed;
}
void DirectoryReview::timeout() {
    if (stage == State::collecting)
        fail();
}
bool DirectoryReview::receive(const ircv3::Message &m, std::string_view currentNick) {
    if (m.prefix != server || stage == State::idle || (m.tags.contains("batch") || m.tags.contains("label")))
        return false;
    if ((m.command == "FAIL" || m.command == "WARN") && !m.parameters.empty() &&
        m.parameters[0] == "E2EEKEY") {
        fail();
        return true;
    }
    if (m.command != "NOTICE" || m.parameters.size() != 2 || m.parameters[0] != currentNick)
        return false;
    const auto body = QByteArray::fromStdString(m.parameters[1]);
    if (!body.startsWith("E2EEKEY DEVICE ") && !body.startsWith("E2EEKEY END "))
        return false;
    if (stage != State::collecting) {
        fail();
        return true;
    }
    const auto words = body.split(' ');
    if (words.value(2) != "account=" + requested) {
        fail();
        return true;
    }
    if (words[1] == "END") {
        bool ok = false;
        const auto count = words.value(3).mid(8).toUInt(&ok);
        if (words.size() != 4 || words[3] != "devices=" + QByteArray::number(count) || !ok ||
            count != rows.size()) {
            fail();
            return true;
        }
        if (auto found = pins.find(requested); found != pins.end())
            for (auto it = found->begin(); it != found->end();) {
                const auto row = std::find_if(rows.begin(), rows.end(), [&](const Peer &p) {
                    return p.id == it.key() && p.record == it.value();
                });
                if (row == rows.end())
                    it = found->erase(it);
                else
                    ++it;
            }
        stage = State::complete;
        return true;
    }
    if (words.size() != 6 || !words[3].startsWith("id=") || words[4] != "alg=onyx-ogc1-v1" ||
        !words[5].startsWith("key=") || rows.size() >= 256) {
        fail();
        return true;
    }
    const auto peer = directoryPeer(requested, words[3].mid(3), words[5].mid(4));
    if (!peer || std::any_of(rows.begin(), rows.end(), [&](const Peer &p) { return p.id == peer->id; })) {
        fail();
        return true;
    }
    rows.append(*peer);
    return true;
}
bool DirectoryReview::pin(const Peer &peer, const QByteArray &proof) {
    if (stage != State::complete || !rows.contains(peer) || proof.size() != 64 ||
        proof.toLower() != fingerprint(peer))
        return false;
    if (!pins.contains(peer.account) && pins.size() >= 256)
        return false;
    pins[peer.account][peer.id] = peer.record;
    return true;
}
bool DirectoryReview::trusted(const Peer &peer) const {
    return !(requested == peer.account && stage != State::complete) && !peer.record.isEmpty() &&
           pins.value(peer.account).value(peer.id) == peer.record;
}
} // namespace onyx
