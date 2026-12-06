// SPDX-License-Identifier: MIT
#pragma once
// Opens a TCP connection the modern way, then hands the connected socket to
// a QTcpSocket:
//   - Happy Eyeballs v2 (RFC 8305): IPv6 and IPv4 addresses are interleaved,
//     IPv6 first, and a new attempt starts every 250 ms (or at once when one
//     fails); the first to connect wins and the rest are closed.
//   - TCP_NODELAY, because chat lines are small and should leave at once.
//   - Keepalive probes after a minute of silence, so a dead route is noticed.
//   - Multipath TCP on Linux, falling back to plain TCP where unsupported.
#include <QHostAddress>
#include <QHostInfo>
#include <QObject>
#include <QSocketNotifier>
#include <QTimer>
#include <algorithm>
#include <cstring>
#include <functional>
#include <memory>
#include <vector>

// Socket calls live in fast_connect.cpp, away from the Windows headers.
namespace fast_connect_os {
// Opens a nonblocking, tuned socket and starts connecting. Returns -1 on
// failure; connected is set when the connection completed at once.
qintptr start(const QHostAddress& address, quint16 port, bool& connected);
// 0 once connected, otherwise the socket's pending error.
int result(qintptr fd);
void close(qintptr fd);
}

class FastConnect final : public QObject {
public:
    // fd is a connected, nonblocking socket, or -1 with an error message.
    using Done = std::function<void(qintptr fd, const QString& error)>;

    FastConnect(QObject* parent, const QString& host, quint16 port, Done done)
        : QObject(parent), port(port), done(std::move(done)) {
        stagger.setSingleShot(true);
        stagger.setInterval(250);
        connect(&stagger, &QTimer::timeout, this, [this] { startNext(); });
        deadline.setSingleShot(true);
        deadline.setInterval(30000);
        connect(&deadline, &QTimer::timeout, this, [this] { fail(tr("Timed out connecting")); });
        deadline.start();
        QHostAddress literal;
        if (literal.setAddress(host)) {
            addresses = {literal};
            QTimer::singleShot(0, this, [this] { startNext(); });
        } else {
            lookup = QHostInfo::lookupHost(host, this, [this](const QHostInfo& info) {
                lookup = -1;
                if (info.error() != QHostInfo::NoError || info.addresses().isEmpty()) {
                    fail(info.errorString());
                    return;
                }
                addresses = interleave(info.addresses());
                startNext();
            });
        }
    }
    ~FastConnect() override {
        if (lookup >= 0) QHostInfo::abortHostLookup(lookup);
        for (auto& attempt : attempts) closeSocket(attempt->fd);
    }
    // The address family that won, for the status bar.
    QString route() const { return winner; }

private:
    struct Attempt {
        qintptr fd = -1;
        QHostAddress address;
        QSocketNotifier* writable = nullptr;
        QSocketNotifier* failed = nullptr;
        // A notifier may be the one signalling, so it is deleted later.
        ~Attempt() {
            for (auto* notifier : {writable, failed})
                if (notifier) { notifier->setEnabled(false); notifier->deleteLater(); }
        }
    };
    quint16 port;
    Done done;
    QTimer stagger, deadline;
    int lookup = -1;
    QList<QHostAddress> addresses;
    qsizetype next = 0;
    std::vector<std::unique_ptr<Attempt>> attempts;
    QString lastError, winner;
    bool finished = false;

    // RFC 8305 section 4: alternate families, starting with the first one the
    // resolver preferred (normally IPv6).
    static QList<QHostAddress> interleave(const QList<QHostAddress>& sorted) {
        QList<QHostAddress> v6, v4, out;
        for (const auto& a : sorted) (a.protocol() == QAbstractSocket::IPv6Protocol ? v6 : v4).append(a);
        const bool sixFirst = !v6.isEmpty();
        for (qsizetype i = 0; i < std::max(v6.size(), v4.size()); ++i) {
            if (sixFirst && i < v6.size()) out.append(v6[i]);
            if (i < v4.size()) out.append(v4[i]);
            if (!sixFirst && i < v6.size()) out.append(v6[i]);
        }
        return out;
    }
    static void closeSocket(qintptr fd) { fast_connect_os::close(fd); }

    void startNext() {
        if (finished) return;
        while (next < addresses.size()) {
            const QHostAddress address = addresses[next++];
            bool connectedNow = false;
            const qintptr fd = fast_connect_os::start(address, port, connectedNow);
            if (fd < 0) {
                lastError = tr("Could not reach %1").arg(address.toString());
                continue;
            }
            auto attempt = std::make_unique<Attempt>();
            attempt->fd = fd;
            attempt->address = address;
            Attempt* raw = attempt.get();
            attempt->writable = new QSocketNotifier(fd, QSocketNotifier::Write, this);
            connect(attempt->writable, &QSocketNotifier::activated, this, [this, raw] { settle(raw); });
#ifdef Q_OS_WIN
            // Winsock reports a refused connection as an exception, not as writable.
            attempt->failed = new QSocketNotifier(fd, QSocketNotifier::Exception, this);
            connect(attempt->failed, &QSocketNotifier::activated, this, [this, raw] { settle(raw); });
#endif
            attempts.push_back(std::move(attempt));
            if (connectedNow) { settle(raw); return; }
            if (next < addresses.size()) stagger.start();
            return;
        }
        if (attempts.empty()) fail(lastError.isEmpty() ? tr("No address to connect to") : lastError);
    }

    void settle(Attempt* attempt) {
        if (finished) return;
        if (fast_connect_os::result(attempt->fd) != 0) {
            lastError = tr("Could not reach %1").arg(attempt->address.toString());
            closeSocket(attempt->fd);
            std::erase_if(attempts, [attempt](const auto& a) { return a.get() == attempt; });
            stagger.stop();
            startNext();
            if (!finished && attempts.empty() && next >= addresses.size())
                fail(lastError);
            return;
        }
        finished = true;
        stagger.stop();
        deadline.stop();
        const qintptr fd = attempt->fd;
        winner = attempt->address.protocol() == QAbstractSocket::IPv6Protocol ? QStringLiteral("IPv6") : QStringLiteral("IPv4");
        attempt->fd = -1;
        attempts.clear();
        done(fd, {});
    }
    void fail(const QString& error) {
        if (finished) return;
        finished = true;
        stagger.stop();
        deadline.stop();
        for (auto& attempt : attempts) closeSocket(attempt->fd);
        attempts.clear();
        done(-1, error);
    }
};
