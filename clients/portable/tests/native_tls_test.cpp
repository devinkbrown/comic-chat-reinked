// SPDX-License-Identifier: MIT
// The native apps' IRC session over real TLS: ArmorTLS in the session against
// Qt's TLS server, with the test certificate authority trusted. It checks
// that the replies to one read leave in one write, and runs account sign-in
// with a two-factor code, the Onyx room policy and room history.
#include "../native/irc_session.h"
#include "tls_fixture.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace comic_native;

static int failures = 0;
#define CHECK(condition)                                                                    \
    do {                                                                                    \
        if (!(condition)) {                                                                 \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #condition); \
            ++failures;                                                                     \
        }                                                                                   \
    } while (0)

namespace {
bool waitFor(const std::function<bool()>& done) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 15000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (done()) return true;
        QThread::msleep(1);
    }
    return done();
}

// Qt's TLS server; the test answers each line it decrypts.
class Server final : public QTcpServer {
public:
    QSslSocket* peer = nullptr;
    std::vector<std::string> lines;  // what the client sent, in order
    std::function<void(const std::string&)> answer;
    void send(const std::string& text) {
        if (peer) peer->write(QByteArray::fromStdString(text));
    }
    bool sent(const std::string& prefix) const {
        return std::any_of(lines.begin(), lines.end(), [&](const std::string& line) { return line.rfind(prefix, 0) == 0; });
    }

protected:
    void incomingConnection(qintptr descriptor) override {
        peer = new QSslSocket(this);
        peer->setLocalCertificate(QSslCertificate(QByteArray(tls_fixture::cert)));
        peer->setPrivateKey(QSslKey(QByteArray(tls_fixture::key), QSsl::Rsa));
        peer->setPeerVerifyMode(QSslSocket::VerifyNone);
        connect(peer, &QTcpSocket::readyRead, this, [this] {
            buffer += peer->readAll();
            for (qsizetype end; (end = buffer.indexOf("\r\n")) >= 0;) {
                const std::string line = buffer.left(end).toStdString();
                buffer.remove(0, end + 2);
                lines.push_back(line);
                if (answer) answer(line);
            }
        });
        if (peer->setSocketDescriptor(descriptor)) peer->startServerEncryption();
    }

private:
    QByteArray buffer;
};

// Connects with a pinned server certificate (and no certificate
// authorities): whether TLS came up verified, and why it closed.
struct PinResult { bool verified = false; std::string closed, fingerprint; };
PinResult pinned(const std::string& pin) {
    Server server;
    PinResult result;
    if (!server.listen(QHostAddress::LocalHost)) return result;
    QTcpSocket socket;
    IrcSession::Events events;
    events.send = [&](std::string_view bytes) { socket.write(bytes.data(), qint64(bytes.size())); };
    events.secured = [&](const std::string&, bool verified, bool) { result.verified = verified; };
    events.closed = [&](const std::string& reason) { result.closed = reason; socket.disconnectFromHost(); };
    IrcSession::Options options{"localhost", "Tester", "", true, false, {}};
    options.pinned = pin;
    IrcSession session(options, events);
    QObject::connect(&socket, &QTcpSocket::connected, [&] { session.connected(); });
    QObject::connect(&socket, &QTcpSocket::readyRead, [&] {
        const QByteArray data = socket.readAll();
        session.receive(std::string_view(data.constData(), size_t(data.size())));
    });
    socket.connectToHost(QHostAddress::LocalHost, server.serverPort());
    waitFor([&] { return result.verified || !result.closed.empty(); });
    result.fingerprint = session.serverFingerprint();
    return result;
}

std::string policyReply(const std::string& policy) {
    return ":srv 818 Tester #room SECURITY :e2ee=" + policy + "\r\n:srv 818 Tester #room encryption-policy :" + policy +
           "\r\n:srv 819 Tester #room :End of properties\r\n";
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    if (!QSslSocket::supportsSsl()) {
        std::puts("Qt has no TLS backend here; skipped");
        return 0;
    }
    Server server;
    if (!server.listen(QHostAddress::LocalHost)) {
        std::fprintf(stderr, "could not listen\n");
        return 1;
    }

    QTcpSocket socket;
    std::unique_ptr<IrcSession> session;
    int writes = 0, worstWritesPerRead = 0;
    bool secured = false, counting = false;
    std::string secondFactorFor, closed, historyRoom;
    std::vector<std::string> joined, said, statuses;
    std::vector<ircv3::HistoryEntry> history;

    IrcSession::Events events;
    events.send = [&](std::string_view bytes) {
        ++writes;
        socket.write(bytes.data(), qint64(bytes.size()));
    };
    events.status = [&](const std::string& text) { statuses.push_back(text); };
    events.closed = [&](const std::string& reason) {
        closed = reason;
        socket.disconnectFromHost();
    };
    events.secured = [&](const std::string&, bool verified, bool) {
        CHECK(verified);
        secured = true;
    };
    events.joined = [&](const std::string& room) { joined.push_back(room); };
    events.secondFactor = [&](const std::string& account) { secondFactorFor = account; };
    events.history = [&](const std::vector<ircv3::HistoryEntry>& entries) {
        history = entries;
        historyRoom = session->eventRoom();
    };
    events.message = [&](const std::string& nick, const std::string& text, bool, bool) { said.push_back(nick + ": " + text); };

    IrcSession::Options options{"localhost", "Tester", "#room", true, false,
                                {QSslCertificate(QByteArray(tls_fixture::ca)).toDer().toStdString()}};
    options.account = "tester";
    options.password = "hunter2-secret";
    session = std::make_unique<IrcSession>(options, events);

    bool policyReleased = false;
    std::string policy = "optional";
    server.answer = [&](const std::string& line) {
        if (line.rfind("CAP LS", 0) == 0) {
            server.send(":srv CAP * LS :sasl=PLAIN onyx/2fa=IDENTIFY batch draft/chathistory labeled-response "
                        "message-tags server-time multi-prefix\r\n");
        } else if (line.rfind("CAP REQ ", 0) == 0) {
            server.send(":srv CAP Tester ACK " + line.substr(8) + "\r\n");
        } else if (line == "AUTHENTICATE PLAIN") {
            server.send("AUTHENTICATE +\r\n");
        } else if (line.rfind("AUTHENTICATE ", 0) == 0) {
            const auto decoded = ircv3::base64_decode(line.substr(13));
            CHECK(decoded && *decoded == std::string("\0tester\0hunter2-secret", 22));
            // The password is right; the account wants its second factor.
            server.send(":srv 904 Tester :Two-factor authentication required\r\n");
        } else if (line == "CAP END") {
            server.send(":srv 001 Tester :Welcome\r\n:srv 005 Tester CHANTYPES=# CHATHISTORY=50 :are supported\r\n");
        } else if (line == "IDENTIFY tester hunter2-secret 123456") {
            server.send(":srv NOTICE Tester :You are now identified as tester\r\n");
        } else if (line == "JOIN #room") {
            server.send(":Tester!u@h JOIN #room\r\n:srv 353 Tester = #room :Tester Bolo\r\n:srv 366 Tester #room :End\r\n");
        } else if (line == "IRCX") {
            server.send(":srv 800 Tester 1 0 ANON 512 *\r\n");
        } else if (line == "PROP #room SECURITY,encryption-policy") {
            if (policyReleased) server.send(policyReply(policy));
        } else if (line.rfind("@label=", 0) == 0 && line.find(" CHATHISTORY LATEST #room * 50") != std::string::npos) {
            const std::string label = line.substr(7, line.find(' ') - 7);
            server.send("@label=" + label + " :srv BATCH +h1 chathistory #room\r\n"
                        "@batch=h1;time=2026-01-01T10:00:00.000Z;msgid=m1 :Bolo!u@h PRIVMSG #room :Earlier one\r\n"
                        "@batch=h1;time=2026-01-01T10:01:00.000Z;msgid=m2 :Bolo!u@h PRIVMSG #room :Earlier two\r\n"
                        ":srv BATCH -h1\r\n");
        } else if (line.rfind("QUIT", 0) == 0) {
            server.send("ERROR :Closing link\r\n");
        }
    };

    QObject::connect(&socket, &QTcpSocket::connected, [&] { session->connected(); });
    QObject::connect(&socket, &QTcpSocket::readyRead, [&] {
        const QByteArray data = socket.readAll();
        const int before = writes;
        session->receive(std::string_view(data.constData(), size_t(data.size())));
        // From the read after the handshake on, a read's replies are one write.
        if (counting) worstWritesPerRead = std::max(worstWritesPerRead, writes - before);
        if (secured) counting = true;
    });
    socket.connectToHost(QHostAddress::LocalHost, server.serverPort());

    // Sign-in: the password over verified TLS, then the two-factor code.
    CHECK(waitFor([&] { return !secondFactorFor.empty() || !closed.empty(); }));
    CHECK(secondFactorFor == "tester");
    CHECK(session->waitingForSecondFactor() && closed.empty());
    CHECK(!server.sent("JOIN"));  // no rooms before the code
    CHECK(!session->canSpeak());
    CHECK(!session->submitSecondFactor("12ab56"));
    CHECK(session->submitSecondFactor("123456"));
    CHECK(!session->submitSecondFactor("123456"));  // once
    CHECK(waitFor([&] { return !joined.empty() || !closed.empty(); }));
    CHECK(joined == std::vector<std::string>{"#room"});
    CHECK(std::count_if(server.lines.begin(), server.lines.end(),
                        [](const std::string& line) { return line.find("hunter2") != std::string::npos; }) == 1);

    // Onyx: nothing is said until the room's policy has been read.
    CHECK(session->onyx());
    CHECK(waitFor([&] { return server.sent("PROP #room SECURITY,encryption-policy"); }));
    CHECK(!session->canSpeak() && !session->canCall());
    session->say("too soon", SpeechMode::say);
    CHECK(!server.sent("PRIVMSG #room :too soon"));
    policyReleased = true;
    server.send(policyReply(policy));
    CHECK(waitFor([&] { return session->canSpeak(); }));
    CHECK(session->canCall() && session->serverName() == "srv");
    int before = writes;
    session->say("hello", SpeechMode::say);
    CHECK(writes - before == 1);
    CHECK(waitFor([&] { return server.sent("PRIVMSG #room :hello"); }));

    // The room's recent messages arrive as history, not as live messages.
    CHECK(waitFor([&] { return history.size() == 2; }));
    CHECK(historyRoom == "#room");
    CHECK(history.size() == 2 && history[0].text == "Earlier one" && history[1].sender == "Bolo");
    CHECK(std::none_of(said.begin(), said.end(), [](const std::string& line) { return line.find("Earlier") != std::string::npos; }));
    // Asking again goes on from the oldest message shown.
    CHECK(session->requestHistory());
    CHECK(waitFor([&] { return server.sent("@label=cc2 CHATHISTORY BEFORE #room msgid=m1 50"); }));

    // Several lines in one read: their replies leave together.
    server.send("PING :one\r\nPING :two\r\nPING :three\r\n");
    CHECK(waitFor([&] { return server.sent("PONG :three"); }));
    CHECK(worstWritesPerRead == 1);

    // The policy changes to required: speaking stops again.
    policy = "required";
    server.send(":srv PROP #room encryption-policy :required\r\n");
    CHECK(waitFor([&] { return session->speechBlocked().find("requires end-to-end encryption") != std::string::npos; }));
    CHECK(!session->canSpeak() && !session->canCall());

    session->quit();
    CHECK(waitFor([&] { return server.sent("QUIT"); }));

    // A pinned certificate: trusted without a certificate authority when the
    // fingerprint matches, and the connection closed when it does not.
    const QByteArray digest = QSslCertificate(QByteArray(tls_fixture::cert)).digest(QCryptographicHash::Sha256);
    const std::string pin(digest.constData(), size_t(digest.size()));
    const auto good = pinned(pin);
    CHECK(good.verified && good.closed.empty());
    CHECK(good.fingerprint == hexFingerprint(pin));
    std::string wrong = pin;
    wrong[0] = char(wrong[0] ^ 1);
    const auto bad = pinned(wrong);
    CHECK(!bad.verified && bad.closed.find("different certificate") != std::string::npos);
    if (failures) std::fprintf(stderr, "%d check(s) failed\n", failures);
    else std::puts("native TLS session: all checks passed");
    return failures ? 1 : 0;
}
