// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "onyx_group.h"
#include "ircv3.h"
#include <QHash>

namespace onyx {
// Owner is the current physical, TLS-authenticated account session. Destroy or
// reset on disconnect or account change. Pins contain only reviewed public keys.
class DirectoryReview {
  public:
    enum class State { idle, collecting, complete, failed };
    void reset() { *this = {}; }
    bool begin(const QByteArray &account, const std::string &serverPrefix);
    bool receive(const ircv3::Message &message, std::string_view currentNick);
    bool pin(const Peer &peer, const QByteArray &independentlyComparedFingerprint);
    bool trusted(const Peer &peer) const;
    void timeout();
    const QByteArray& account() const {return requested;}
    State state() const { return stage; }
    const QList<Peer> &devices() const { return rows; }

  private:
    void fail();
    QByteArray requested;
    std::string server;
    QList<Peer> rows;
    QHash<QByteArray, QHash<QByteArray, QByteArray>> pins;
    State stage = State::idle;
};
} // namespace onyx
