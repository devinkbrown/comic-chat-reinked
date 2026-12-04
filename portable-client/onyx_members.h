// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "ircv3.h"
#include <QByteArray>
#include <QHash>
#include <QList>
#include <QSet>

namespace onyx {
class RoomMembership {
  public:
    enum class State { idle, reading, complete, invalid };
    // ISUPPORT belongs to the physical TLS session, and a snapshot to one joined room.
    void bind(QByteArray verifiedServer, QByteArray registeredNick, QByteArray signedInAccount);
    void reset();
    bool observe(const ircv3::Message &liveMessage);
    QList<QByteArray> begin(QByteArray room);
    bool receivedInitialNames(QByteArrayView room) const;
    QByteArray canonical(QByteArray value) const;
    State state() const { return status; }
    QByteArray casemapping() const { return mapping; }
    QByteArray networkName() const { return network; }
    QList<QByteArray> accounts() const;
    bool authorized(const QByteArray &account) const;
    QByteArray accountForNick(const QByteArray &n) const {
        return status == State::complete ? who.value(canonical(n)).account : QByteArray{};
    }
    bool isSoleFounder() const;
    void invalidate();
    quint64 generation() const { return revision; }

  private:
    void finish();
    QByteArray server, nick, account, room, network, mapping, modeLetters, modePrefixes, token;
    QSet<QByteArray> bootstrapNames;
    QHash<QByteArray, bool> names;
    struct Who {
        QByteArray account;
        bool privileged;
    };
    QHash<QByteArray, Who> who;
    bool hasWhox = false, modeDone = false, namesDone = false, whoDone = false;
    State status = State::idle;
    quint64 revision = 0;
};
} // namespace onyx
