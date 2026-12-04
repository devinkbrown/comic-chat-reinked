// SPDX-License-Identifier: AGPL-3.0-or-later
#include "onyx_members.h"
#include <QRandomGenerator>
#include <algorithm>

namespace onyx {
namespace {
bool validAccount(const QByteArray &account) {
    return !account.isEmpty() && account.size() <= 64 &&
           std::all_of(account.begin(), account.end(), [](char c) {
               return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || QByteArrayView("_.@-").contains(c);
           });
}
bool validNick(const QByteArray &n) {
    return !n.isEmpty() && n.size() <= 64 && std::none_of(n.begin(), n.end(), [](unsigned char c) {
        return c <= 32 || c == 127 || QByteArrayView("!@:,").contains(c);
    });
}
bool validRoom(const QByteArray &r) {
    return r.size() >= 2 && r.size() <= 128 && r.startsWith('#') &&
           std::none_of(r.begin(), r.end(),
                        [](unsigned char c) { return c <= 32 || c == 127 || c == ':' || c == ','; });
}
} // namespace
void RoomMembership::reset() { *this = {}; }
void RoomMembership::bind(QByteArray s, QByteArray n, QByteArray a) {
    reset();
    server = std::move(s);
    nick = std::move(n);
    account = a.toLower();
}
QByteArray RoomMembership::canonical(QByteArray n) const {
    n = n.toLower();
    if (mapping == "rfc1459" || mapping == "strict-rfc1459") {
        n.replace('[', '{');
        n.replace(']', '}');
        n.replace(char(92), '|');
        if (mapping == "rfc1459")
            n.replace('^', '~');
    }
    return n;
}
void RoomMembership::invalidate() {
    ++revision;
    status = State::invalid;
    names.clear();
    who.clear();
    namesDone = whoDone = modeDone = false;
    token.clear();
}
bool RoomMembership::receivedInitialNames(QByteArrayView target) const {
    return bootstrapNames.contains(canonical(target.toByteArray()));
}
QList<QByteArray> RoomMembership::begin(QByteArray target) {
    invalidate();
    room = canonical(target);
    if (!validRoom(room) || !validAccount(account) || !validNick(nick) || !hasWhox || network.isEmpty() ||
        modeLetters.isEmpty() || mapping.isEmpty() || !receivedInitialNames(room))
        return {};
    token = QByteArray::number(QRandomGenerator::system()->bounded(1000000));
    status = State::reading;
    return {"MODE " + room, "NAMES " + room, "WHO " + room + " %tcnfa," + token};
}
void RoomMembership::finish() {
    if (status != State::reading || !modeDone || !namesDone || !whoDone)
        return;
    const auto me = canonical(nick);
    if (names.isEmpty() || names.size() != who.size() || !who.contains(me) || who[me].account != account) {
        invalidate();
        return;
    }
    for (auto i = names.begin(); i != names.end(); ++i) {
        auto match = who.constFind(i.key());
        if (match == who.cend() || match->privileged != i.value()) {
            invalidate();
            return;
        }
    }
    status = State::complete;
}
QList<QByteArray> RoomMembership::accounts() const {
    if (status != State::complete)
        return {};
    QSet<QByteArray> accounts;
    for (const auto &m : who)
        accounts.insert(m.account);
    auto result = accounts.values();
    std::sort(result.begin(), result.end());
    return result;
}
bool RoomMembership::authorized(const QByteArray &a) const {
    return status == State::complete &&
           std::any_of(who.begin(), who.end(), [&](const Who &m) { return m.account == a && m.privileged; });
}
bool RoomMembership::isSoleFounder() const {
    return status == State::complete && who.size() == 1 && authorized(account);
}
bool RoomMembership::observe(const ircv3::Message &m) {
    if (server.isEmpty())
        return false;
    const auto p = [&](size_t i) {
        return i < m.parameters.size() ? QByteArray::fromStdString(m.parameters[i]) : QByteArray{};
    };
    const auto from = QByteArray::fromStdString(m.prefix);
    const bool direct = from == server && !m.tags.contains("batch") && !m.tags.contains("label");
    const auto before = revision;
    if (direct && m.command == "005" && canonical(p(0)) == canonical(nick)) {
        auto change = [&](QByteArray &existing, QByteArray value) {
            if (existing != value) {
                existing = std::move(value);
                if (!room.isEmpty())
                    invalidate();
            }
        };
        for (size_t i = 1; i < m.parameters.size(); ++i) {
            const auto option = p(i);
            if (option == "-NETWORK")
                change(network, {});
            if (option == "-CASEMAPPING")
                change(mapping, {});
            if (option == "-PREFIX") {
                change(modeLetters, {});
                change(modePrefixes, {});
            }
            if (option == "WHOX" || option == "-WHOX") {
                const bool next = option == "WHOX";
                if (next != hasWhox && !room.isEmpty())
                    invalidate();
                hasWhox = next;
            }
            if (option.startsWith("NETWORK="))
                change(network, option.mid(8));
            if (option.startsWith("CASEMAPPING=")) {
                auto v = option.mid(12);
                change(mapping, (v == "ascii" || v == "rfc1459" || v == "strict-rfc1459") ? v : QByteArray{});
            }
            if (option.startsWith("PREFIX=(")) {
                const auto split = option.indexOf(')', 8);
                auto modes = option.mid(8, split - 8), symbols = option.mid(split + 1);
                if (split <= 8 || modes.size() != symbols.size() || modes.size() > 16) {
                    modes.clear();
                    symbols.clear();
                }
                QSet<char> seenM, seenP;
                for (int j = 0; j < modes.size(); ++j) {
                    seenM.insert(modes[j]);
                    seenP.insert(symbols[j]);
                }
                if (seenM.size() != modes.size() || seenP.size() != symbols.size()) {
                    modes.clear();
                    symbols.clear();
                }
                change(modeLetters, modes);
                change(modePrefixes, symbols);
            }
        }
        return before != revision;
    }
    if (direct && m.command == "366" && canonical(p(0)) == canonical(nick) && validRoom(p(1))) {
        if (bootstrapNames.size() < 256)
            bootstrapNames.insert(canonical(p(1)));
    }
    const auto sender = canonical(from.split('!').first());
    if (m.command == "NICK" && !direct && sender == canonical(nick))
        nick = p(0);
    if (room.isEmpty())
        return false;
    if ((m.command == "JOIN" || m.command == "PART" || m.command == "KICK" || m.command == "MODE" ||
         m.command == "PROP") &&
        canonical(p(0)) == room) {
        invalidate();
        return true;
    }
    if (m.command == "QUIT" || m.command == "NICK" || m.command == "ACCOUNT") {
        if (status == State::reading || names.contains(sender) || who.contains(sender)) {
            invalidate();
            return true;
        }
    }
    if (!direct || status != State::reading || canonical(p(0)) != canonical(nick))
        return false;
    auto bad = [&]() {
        invalidate();
        return true;
    };
    auto privilege = [&](QByteArrayView flags) {
        for (char c : flags) {
            auto index = modePrefixes.indexOf(c);
            if (index >= 0 && QByteArrayView("oQq").contains(modeLetters[index]))
                return true;
        }
        return false;
    };
    if (m.command == "324" && canonical(p(1)) == room) {
        auto modes = p(2);
        if (modeDone || !modes.startsWith('+') || modes.contains('-') ||
            std::any_of(modes.begin(), modes.end(),
                        [](char c) { return QByteArrayView("xhsA").contains(c); }))
            return bad();
        modeDone = true;
    } else if (m.command == "353" && canonical(p(2)) == room) {
        if (namesDone || m.parameters.size() != 4)
            return bad();
        for (auto raw : p(3).split(' ')) {
            if (raw.isEmpty())
                continue;
            qsizetype offset = 0;
            while (offset < raw.size() && modePrefixes.contains(raw[offset]))
                ++offset;
            const auto name = canonical(raw.mid(offset).split('!').first());
            if (!validNick(name) || names.contains(name) || names.size() >= 256)
                return bad();
            names[name] = privilege(QByteArrayView(raw).first(offset));
        }
    } else if (m.command == "366" && canonical(p(1)) == room) {
        if (namesDone || names.isEmpty())
            return bad();
        namesDone = true;
    } else if (m.command == "354" && p(1) == token) {
        if (whoDone || m.parameters.size() != 6 || canonical(p(2)) != room)
            return bad();
        const auto name = canonical(p(3)), flags = p(4), a = p(5).toLower();
        if (!validNick(name) || !validAccount(a) || a == "0" || flags.isEmpty() ||
            (flags[0] != 'H' && flags[0] != 'G') || who.contains(name) || who.size() >= 256)
            return bad();
        who[name] = {a, privilege(QByteArrayView(flags).sliced(1))};
    } else if (m.command == "315" && canonical(p(1)) == room) {
        if (whoDone || who.isEmpty())
            return bad();
        whoDone = true;
    } else
        return false;
    finish();
    return status != State::reading;
}
} // namespace onyx
