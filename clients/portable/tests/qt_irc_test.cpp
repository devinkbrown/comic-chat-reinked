#define COMIC_CHAT_NO_MAIN
#include "../main.cpp"
#include "tls_fixture.h"

#include <QRegularExpression>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QTcpServer>
#include <QTcpSocket>
#include <QSslSocket>
#include <QTemporaryFile>
#include <QTemporaryDir>
#include <QSslConfiguration>
#include <QSslKey>
#include <QTimer>
#include <QThread>
#include <QPasswordDigestor>
#include <QMessageAuthenticationCode>
#include <QInputDialog>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPointer>

#include <functional>
#include <iostream>

static bool waitFor(QApplication &app, const std::function<bool()> &condition) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 12000) {
        app.processEvents(QEventLoop::AllEvents, 10);
        if (condition()) return true;
        QThread::msleep(2);
    }
    return condition();
}

class TestTlsServer final : public QTcpServer {
public:
    QSslSocket *peer = nullptr;
    QByteArray received;
    QSslSocket::PeerVerifyMode verifyMode = QSslSocket::VerifyNone;

protected:
    void incomingConnection(qintptr descriptor) override {
        peer = new QSslSocket(this);
        peer->setLocalCertificate(QSslCertificate(tls_fixture::cert));
        peer->setPrivateKey(QSslKey(tls_fixture::key, QSsl::Rsa));
        peer->setPeerVerifyMode(verifyMode);
        connect(peer, &QTcpSocket::readyRead, this, [this] { received += peer->readAll(); });
        if (peer->setSocketDescriptor(descriptor)) peer->startServerEncryption();
    }
};

// Unverified TLS ("Accept invalid server certificates") with a client
// certificate and SASL EXTERNAL against a server whose CA is not trusted.
static bool clientCertificateFlow(QApplication &app) {
    QTemporaryFile identity;
    if (!identity.open() || identity.write(tls_fixture::client_cert) <= 0 || identity.write(tls_fixture::client_key) <= 0 ||
        !identity.flush()) return false;
    identity.close();
    TestTlsServer server;
    server.verifyMode = QSslSocket::QueryPeer;
    if (!server.listen(QHostAddress::LocalHost, 0)) return false;
    ChatWindow window;
    window.show();
    const QByteArray &received = server.received;
    QSslSocket *const &peer = server.peer;
    bool gated = false;
    const auto configure = [&](bool withCertificate) {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog) return;
        dialog->findChild<QLineEdit *>("ircServer")->setText("127.0.0.1");
        dialog->findChild<QSpinBox *>("ircPort")->setValue(server.serverPort());
        dialog->findChild<QLineEdit *>("ircNickname")->setText("Guest");
        dialog->findChild<QLineEdit *>("ircChannel")->setText("#certs");
        auto *onyx = dialog->findChild<QCheckBox *>("ircOnyx");
        auto *auth = dialog->findChild<QComboBox *>("ircAuth");
        auto *model = qobject_cast<QStandardItemModel *>(auth->model());
        onyx->setChecked(true);
        auth->setCurrentIndex(auth->findData("PLAIN"));
        dialog->findChild<QCheckBox *>("ircInsecure")->setChecked(true);
        // Unverified TLS cannot carry passwords, tokens or Onyx policy.
        gated = !onyx->isChecked() && !onyx->isEnabled() && auth->currentData().toString().isEmpty() &&
                model && !model->item(auth->findData("PLAIN"))->isEnabled() &&
                !model->item(auth->findData("SESSION-TOKEN"))->isEnabled() &&
                model->item(auth->findData("EXTERNAL"))->isEnabled();
        auth->setCurrentIndex(auth->findData("EXTERNAL"));
        dialog->findChild<QLineEdit *>("ircClientCertificate")->setText(withCertificate ? identity.fileName() : QString());
        dialog->accept();
    };
    QAction *connectAction = nullptr;
    for (auto *action : window.findChildren<QAction *>())
        if (action->text() == "Connect") connectAction = action;
    if (!connectAction) return false;
    QTimer::singleShot(0, &window, [&] { configure(false); });
    connectAction->trigger();
    if (!gated || !window.statusBar()->currentMessage().contains("requires TLS and a client certificate") ||
        window.findChild<QTcpSocket *>()) {
        std::cerr << "Client certificate dialog gating failed\n";
        return false;
    }
    gated = false;
    QTimer::singleShot(0, &window, [&] { configure(true); });
    connectAction->trigger();
    if (!gated || !waitFor(app, [&] { return peer && received.contains("CAP LS 302\r\n"); })) {
        std::cerr << "Unverified TLS registration failed: " << window.statusBar()->currentMessage().toStdString() << '\n';
        return false;
    }
    const QSslCertificate client(tls_fixture::client_cert);
    if (peer->peerCertificate() != client) { std::cerr << "Server did not receive the client certificate\n"; return false; }
    auto *label = window.findChild<QLabel *>("tlsIdentity");
    const auto hex = [](const QSslCertificate &c) {
        return QString::fromLatin1(c.digest(QCryptographicHash::Sha256).toHex(':').toUpper());
    };
    if (!label || !label->text().contains("not verified") ||
        !label->toolTip().contains(hex(QSslCertificate(tls_fixture::cert))) || !label->toolTip().contains(hex(client))) {
        std::cerr << "Unverified TLS identity was not shown\n";
        return false;
    }
    peer->write(":s CAP * LS :sasl=EXTERNAL account-tag onyx/session-sync\r\n");
    if (!waitFor(app, [&] { return received.contains("CAP REQ :sasl\r\n"); })) return false;
    peer->write(":s CAP * ACK :sasl\r\n");
    if (!waitFor(app, [&] { return received.contains("AUTHENTICATE EXTERNAL\r\n"); })) return false;
    peer->write("AUTHENTICATE +\r\n");
    if (!waitFor(app, [&] { return received.endsWith("AUTHENTICATE EXTERNAL\r\nAUTHENTICATE +\r\n"); })) return false;
    peer->write(":s 900 Guest Guest!id@host guest :Logged in\r\n:s 903 Guest :SASL succeeded\r\n");
    if (!waitFor(app, [&] { return received.contains("CAP END\r\n"); })) return false;
    peer->write(":s 001 Guest :welcome\r\n");
    if (!waitFor(app, [&] { return received.contains("JOIN #certs\r\n"); })) return false;
    for (auto *action : window.findChildren<QAction *>())
        if (action->text() == "Verify Onyx devices") action->trigger();
    if (auto *review = window.findChild<QDialog *>("onyxDeviceReview"); review && review->isVisible()) {
        std::cerr << "Device review opened over unverified TLS\n";
        return false;
    }
    return true;
}

// A server with its own certificate (untrusted CA) is accepted only when its
// fingerprint matches the trusted one, and then counts as verified TLS.
static bool pinnedCertificateFlow(QApplication &app) {
    const auto digest = QSslCertificate(tls_fixture::cert).digest(QCryptographicHash::Sha256);
    for (const bool match : {false, true}) {
        TestTlsServer server;
        if (!server.listen(QHostAddress::LocalHost, 0)) return false;
        ChatWindow window;
        window.show();
        const QByteArray &received = server.received;
        QSslSocket *const &peer = server.peer;
        QTimer::singleShot(0, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog) return;
            dialog->findChild<QLineEdit *>("ircServer")->setText("127.0.0.1");
            dialog->findChild<QSpinBox *>("ircPort")->setValue(server.serverPort());
            dialog->findChild<QLineEdit *>("ircNickname")->setText("Guest");
            dialog->findChild<QLineEdit *>("ircChannel")->setText("#pinned");
            const auto pin = match ? QString::fromLatin1(digest.toHex(':')) : QString(64, QLatin1Char('0'));
            dialog->findChild<QLineEdit *>("ircPinnedCertificate")->setText(pin);
            dialog->accept();
        });
        for (auto *action : window.findChildren<QAction *>())
            if (action->text() == "Connect") { action->trigger(); break; }
        auto *client = window.findChild<QTcpSocket *>();
        if (!client) return false;
        if (!match) {
            const bool refused = waitFor(app, [&] {
                return peer && client->state() == QAbstractSocket::UnconnectedState &&
                       window.statusBar()->currentMessage().contains("different certificate");
            });
            if (!refused || !received.isEmpty()) { std::cerr << "Wrong pinned certificate was accepted\n"; return false; }
            continue;
        }
        if (!waitFor(app, [&] { return peer && received.contains("CAP LS 302\r\n"); })) {
            std::cerr << "Pinned certificate connection failed: " << window.statusBar()->currentMessage().toStdString() << '\n';
            return false;
        }
        auto *label = window.findChild<QLabel *>("tlsIdentity");
        if (!label || !label->text().contains("trusted certificate") ||
            !label->toolTip().contains(QString::fromLatin1(digest.toHex(':').toUpper()))) {
            std::cerr << "Pinned certificate was not shown as verified\n";
            return false;
        }
    }
    return true;
}

static bool accountFlow(QApplication &app, const QString &mechanism, bool trusted, bool accept) {
    TestTlsServer server;
    if (!server.listen(QHostAddress::LocalHost, 0)) return false;
    ChatWindow window;
    window.show();
    const QByteArray &received = server.received;
    QSslSocket *const &peer = server.peer;
    // 299 decoded bytes occupy exactly one 400-character chunk and require a final plus.
    const QByteArray secret = mechanism == "PLAIN" ? QByteArray(292, 'x') : QByteArray("sst_0123456789abcdef0123456789abcdef");
    QTimer::singleShot(0, &window, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog) return;
        dialog->findChild<QLineEdit *>("ircServer")->setText("127.0.0.1");
        dialog->findChild<QSpinBox *>("ircPort")->setValue(server.serverPort());
        dialog->findChild<QLineEdit *>("ircNickname")->setText("Guest");
        dialog->findChild<QLineEdit *>("ircChannel")->setText("#account");
        dialog->findChild<QCheckBox *>("ircOnyx")->setChecked(true);
        auto *auth = dialog->findChild<QComboBox *>("ircAuth");
        auth->setCurrentIndex(auth->findData(mechanism));
        dialog->findChild<QLineEdit *>("ircAccount")->setText("alice");
        dialog->findChild<QLineEdit *>("ircSecret")->setText(QString::fromUtf8(secret));
        dialog->accept();
    });
    for (auto *action : window.findChildren<QAction *>())
        if (action->text() == "Connect") { action->trigger(); break; }
    auto *client = window.findChild<QTcpSocket *>();
    if (!client || qobject_cast<QSslSocket *>(client)) {
        std::cerr << "Client did not start its ArmorTLS transport\n";
        return false;
    }
    if (!trusted) {
        const bool closed = waitFor(app, [&] { return peer && client->state() == QAbstractSocket::UnconnectedState; });
        if (!closed || !received.isEmpty())
            std::cerr << "Untrusted TLS state=" << client->state() << " accepted TCP=" << bool(peer)
                      << " application bytes=" << received.size() << " backend=" << QSslSocket::activeBackend().toStdString() << '\n';
        return closed && received.isEmpty();
    }
    if (!waitFor(app, [&] { return peer && received.contains("CAP LS 302\r\n"); })) {
        std::cerr << "TLS loopback registration failed: " << window.statusBar()->currentMessage().toStdString() << '\n';
        return false;
    }
    peer->write(":s CAP * LS :sasl=PLAIN,SESSION-TOKEN\r\n");
    if (!waitFor(app, [&] { return received.contains("CAP REQ :sasl\r\n"); })) return false;
    peer->write(":s CAP * ACK :sasl\r\n");
    if (!waitFor(app, [&] { return received.contains("AUTHENTICATE " + mechanism.toUtf8() + "\r\n"); })) return false;
    QByteArray raw;
    if (mechanism == "PLAIN") raw.append('\0');
    raw.append("alice").append('\0').append(secret);
    const QByteArray payload = raw.toBase64();
    if (received.contains(payload) || received.contains("CAP END")) return false;
    peer->write("AUTHENTICATE +\r\n");
    auto expected = "AUTHENTICATE " + payload + "\r\n";
    if (payload.size() == 400) expected += "AUTHENTICATE +\r\n";
    if (!waitFor(app, [&] { return received.contains(expected); }) || received.contains("CAP END")) return false;
    if (!accept) {
        peer->write(":s 904 Guest :invalid credentials\r\n:s 001 Guest :guest\r\n");
        return waitFor(app, [&] { return client->state() == QAbstractSocket::UnconnectedState; }) &&
               !received.contains("JOIN") && !received.contains("CAP END");
    }
    peer->write(":s 900 Guest Guest!id@host alice :Logged in\r\n:s 903 Guest :SASL succeeded\r\n");
    if (!waitFor(app, [&] { return received.contains("CAP END\r\n"); })) return false;
    peer->write(":s 001 Guest :welcome\r\n");
    if (!waitFor(app, [&] { return received.contains("JOIN #account\r\n"); })) return false;
    for (auto* action:window.findChildren<QAction*>()) if (action->text()=="Verify Onyx devices") action->trigger();
    auto* dialog=window.findChild<QDialog*>("onyxDeviceReview");
    if (!dialog || !dialog->isVisible()) return false;
    auto* lookup=dialog->findChild<QPushButton*>("lookupDevices");
    auto* verify=dialog->findChild<QPushButton*>("verifyDevice");
    auto* fingerprint=dialog->findChild<QLineEdit*>("deviceFingerprint");
    dialog->findChild<QLineEdit*>("deviceAccount")->setText("Bob");
    lookup->click();
    if (!waitFor(app,[&]{return received.contains("E2EEKEY LIST bob\r\n");}) || verify->isEnabled()) return false;
    const QByteArray row="E2EEKEY DEVICE account=bob id=ogc1-mpeycfzdqv8bz2wubf_ukd alg=onyx-ogc1-v1 key=T0REMQENdVB1TggApdI37vWCYDV2a5s-WhWGipQKsomVh4jjsARrF9Hy4SxCR_i85uVjpEDydwN9gS3rM6D0oTlF2JjClk_jQuL-Gn-bjufrSnwPnhYrzjNXazFezsu2QGg3v1H1";
    peer->write(":s NOTICE Guest :"+row+"\r\n:s NOTICE Guest :E2EEKEY END account=bob devices=1\r\n");
    if (!waitFor(app,[&]{return verify->isEnabled();})) return false;
    fingerprint->setText(QString(64,'0')); verify->click();
    auto* notice=dialog->findChild<QLabel*>("deviceReviewStatus");
    if (!notice->text().contains("mismatch")) return false;
    fingerprint->setText("790901b82a89fe505b5f98e2b7bf28e3a74f9a40f1a561c9d353f85f61cc36a2");
    verify->click();
    if (!notice->text().contains("verified for this connection")) return false;
    peer->write(":s 901 Guest :You are now logged out\r\n");
    if (!waitFor(app,[&]{return !dialog->isVisible();})) return false;
    window.close();
    return waitFor(app, [&] { return !window.isVisible() && peer->state() == QAbstractSocket::UnconnectedState; });
}

// A server that runs SCRAM-SHA-256 with Qt's own hash, HMAC and PBKDF2, then
// either completes sign-in or asks for an Onyx two-factor code.
static bool scramFlow(QApplication &app, bool twoFactor) {
    TestTlsServer server;
    if (!server.listen(QHostAddress::LocalHost, 0)) return false;
    ChatWindow window;
    window.show();
    const QByteArray &received = server.received;
    QSslSocket *const &peer = server.peer;
    // SCRAM carries spaces; IDENTIFY cannot, so the 2FA account has none.
    const QByteArray password = twoFactor ? "correct-horse-battery" : "correct horse battery";
    QTimer::singleShot(0, &window, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog) return;
        dialog->findChild<QLineEdit *>("ircServer")->setText("127.0.0.1");
        dialog->findChild<QSpinBox *>("ircPort")->setValue(server.serverPort());
        dialog->findChild<QLineEdit *>("ircNickname")->setText("Guest");
        dialog->findChild<QLineEdit *>("ircChannel")->setText("#account");
        auto *auth = dialog->findChild<QComboBox *>("ircAuth");
        auth->setCurrentIndex(auth->findData("PLAIN"));
        dialog->findChild<QLineEdit *>("ircAccount")->setText("alice");
        dialog->findChild<QLineEdit *>("ircSecret")->setText(QString::fromUtf8(password));
        dialog->accept();
    });
    for (auto *action : window.findChildren<QAction *>())
        if (action->text() == "Connect") { action->trigger(); break; }
    if (!waitFor(app, [&] { return peer && received.contains("CAP LS 302\r\n"); })) return false;
    peer->write(QByteArray(":s CAP * LS :sasl=PLAIN,SCRAM-SHA-256") + (twoFactor ? " onyx/2fa=IDENTIFY" : "") + "\r\n");
    if (!waitFor(app, [&] { return received.contains("CAP REQ :sasl\r\n"); })) return false;
    peer->write(":s CAP * ACK :sasl\r\n");
    if (!waitFor(app, [&] { return received.contains("AUTHENTICATE SCRAM-SHA-256\r\n"); })) return false;
    peer->write("AUTHENTICATE +\r\n");
    // client-first: n,,n=alice,r=<nonce>
    auto line = [&](qsizetype from) {
        const auto start = received.indexOf("AUTHENTICATE ", from);
        const auto end = start < 0 ? -1 : received.indexOf("\r\n", start);
        return end < 0 ? QByteArray() : received.mid(start + 13, end - start - 13);
    };
    qsizetype mark = received.indexOf("AUTHENTICATE SCRAM-SHA-256\r\n") + 28;
    if (!waitFor(app, [&] { return !line(mark).isEmpty(); })) return false;
    const QByteArray first = QByteArray::fromBase64(line(mark));
    if (!first.startsWith("n,,n=alice,r=") || first.size() < 13 + 16) return false;
    const QByteArray bare = first.mid(3), clientNonce = first.mid(13);
    const QByteArray salt = "fixture-salt-16b";
    const QByteArray serverFirst = "r=" + clientNonce + "ServerPart,s=" + salt.toBase64() + ",i=4096";
    mark = received.size();
    peer->write("AUTHENTICATE " + serverFirst.toBase64() + "\r\n");
    if (!waitFor(app, [&] { return !line(mark).isEmpty(); })) return false;
    const QByteArray clientFinal = QByteArray::fromBase64(line(mark));
    const auto proofAt = clientFinal.indexOf(",p=");
    if (proofAt < 0 || clientFinal.left(proofAt) != "c=biws,r=" + clientNonce + "ServerPart") return false;
    const QByteArray salted = QPasswordDigestor::deriveKeyPbkdf2(QCryptographicHash::Sha256, password, salt, 4096, 32);
    const QByteArray clientKey = QMessageAuthenticationCode::hash("Client Key", salted, QCryptographicHash::Sha256);
    const QByteArray storedKey = QCryptographicHash::hash(clientKey, QCryptographicHash::Sha256);
    const QByteArray authMessage = bare + "," + serverFirst + "," + clientFinal.left(proofAt);
    const QByteArray signature = QMessageAuthenticationCode::hash(authMessage, storedKey, QCryptographicHash::Sha256);
    QByteArray recovered = QByteArray::fromBase64(clientFinal.mid(proofAt + 3));
    if (recovered.size() != 32) return false;
    for (int i = 0; i < 32; ++i) recovered[i] = char(recovered[i] ^ signature[i]);
    if (QCryptographicHash::hash(recovered, QCryptographicHash::Sha256) != storedKey) {
        std::cerr << "SCRAM proof did not verify\n";
        return false;
    }
    if (received.contains(password) || received.contains(password.toBase64())) return false;
    if (!twoFactor) {
        const QByteArray serverKey = QMessageAuthenticationCode::hash("Server Key", salted, QCryptographicHash::Sha256);
        const QByteArray verifier = QMessageAuthenticationCode::hash(authMessage, serverKey, QCryptographicHash::Sha256);
        // Onyx sends the verifier, logs in and finishes without waiting.
        mark = received.size();
        peer->write("AUTHENTICATE " + QByteArray("v=" + verifier.toBase64()).toBase64() + "\r\n"
                    ":s 900 Guest Guest!id@host alice :Logged in\r\n:s 903 Guest :SASL succeeded\r\n");
        if (!waitFor(app, [&] { return received.contains("CAP END\r\n"); })) return false;
        if (received.mid(mark).indexOf("AUTHENTICATE +\r\n") < 0) return false;
        peer->write(":s 907 Guest :You have already authenticated using SASL\r\n:s 001 Guest :welcome\r\n");
        if (!waitFor(app, [&] { return received.contains("JOIN #account\r\n"); })) return false;
        return window.statusBar()->currentMessage().contains("(account alice)");
    }
    // The daemon refuses a password-only login for a 2FA account.
    peer->write(":s 904 Guest :Two-factor authentication required: log in with IDENTIFY <account> <password> <code>\r\n");
    if (!waitFor(app, [&] { return received.contains("CAP END\r\n"); })) return false;
    QTimer answer;
    bool prompted = false;
    QObject::connect(&answer, &QTimer::timeout, [&] {
        if (auto *input = qobject_cast<QInputDialog *>(QApplication::activeModalWidget())) {
            prompted = true;
            input->setTextValue("123456");
            input->accept();
        }
    });
    answer.start(20);
    peer->write(":s 001 Guest :welcome\r\n");
    const QByteArray identify = "IDENTIFY alice " + password + " 123456\r\n";
    if (!waitFor(app, [&] { return received.contains(identify); }) || !prompted || received.contains("JOIN")) return false;
    // A notice from another user proves nothing.
    peer->write(":mallory!u@h NOTICE Guest :You are now identified as alice\r\n");
    for (int i = 0; i < 20; ++i) app.processEvents(QEventLoop::AllEvents, 10);
    if (received.contains("JOIN")) return false;
    peer->write(":s NOTICE Guest :You are now identified as alice\r\n");
    if (!waitFor(app, [&] { return received.contains("JOIN #account\r\n"); })) return false;
    return window.statusBar()->currentMessage().contains("two-factor");
}

// A mIRC script in the scripts folder answers in the room, runs a typed
// alias, and hides a message with a ^ handler; what it sends is paced and
// checked like what the user types.
static bool scriptFlow(QApplication& app, const QString& folder) {
    QFile script(folder + "/room.mrc");
    if (!script.open(QIODevice::WriteOnly)) return false;
    script.write("on *:TEXT:!ping:#:{ msg # pong $nick }\n"
                 "on ^*:TEXT:*secret*:#:{ haltdef }\n"
                 "alias greet { msg $active Hello $iif($1,$1,room) $+ ! }\n");
    script.close();
    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, 0)) return false;
    QByteArray received;
    QPointer<QTcpSocket> peer;
    QObject::connect(&server, &QTcpServer::newConnection, &app, [&] {
        peer = server.nextPendingConnection();
        QObject::connect(peer, &QTcpSocket::readyRead, &app, [&] { received += peer->readAll(); });
    });
    ChatWindow window;
    window.show();
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        dialog->findChild<QLineEdit*>("ircServer")->setText("127.0.0.1");
        dialog->findChild<QSpinBox*>("ircPort")->setValue(server.serverPort());
        dialog->findChild<QLineEdit*>("ircNickname")->setText("Guest");
        dialog->findChild<QLineEdit*>("ircChannel")->setText("#room");
        dialog->findChild<QCheckBox*>("ircTls")->setChecked(false);
        dialog->accept();
    });
    for (auto* action : window.findChildren<QAction*>())
        if (action->text() == "Connect") { action->trigger(); break; }
    auto step = [](const char* what) { std::cerr << "Scripts: " << what << std::endl; return false; };
    if (!waitFor(app, [&] { return peer && received.contains("CAP LS 302\r\n"); })) return step("no CAP LS");
    peer->write(":s CAP * LS :server-time\r\n");
    if (!waitFor(app, [&] { return received.contains("CAP REQ"); })) return step("caps not requested");
    peer->write(":s CAP * ACK :server-time\r\n:s 001 Guest :welcome\r\n");
    if (!waitFor(app, [&] { return received.contains("JOIN #room\r\n"); })) return step("no JOIN");
    peer->write(":Guest!u@h JOIN #room\r\n:s 353 Guest = #room :Guest bob\r\n:s 366 Guest #room :End\r\n");
    auto* canvas = dynamic_cast<ComicCanvas*>(window.findChild<QWidget*>("transcriptCanvas"));
    auto* composer = window.findChild<QTextEdit*>("ircComposer");
    if (!canvas || !composer) return step("widgets missing");
    if (!waitFor(app, [&] { return composer->isEnabled(); })) return step("composer disabled");
    peer->write(":bob!u@h PRIVMSG #room :!ping\r\n");
    if (!waitFor(app, [&] { return received.contains("PRIVMSG #room :pong bob\r\n"); })) return step("no reply to !ping");
    const auto shown = canvas->messageCount();
    peer->write(":bob!u@h PRIVMSG #room :a secret\r\n:bob!u@h PRIVMSG #room :out loud\r\n");
    if (!waitFor(app, [&] { return canvas->messageCount() == shown + 1; })) return step("^ handler did not hide one message");
    composer->setPlainText("/greet Bolo");
    for (auto* button : window.findChildren<QPushButton*>())
        if (button->text() == "Send") { button->click(); break; }
    if (!waitFor(app, [&] { return received.contains("PRIVMSG #room :Hello Bolo!\r\n"); })) return step("alias not run");
    if (!composer->toPlainText().isEmpty()) return step("composer not cleared");
    QFile::remove(folder + "/room.mrc");
    return true;
}

// Tools > Flood Protection and Tools > Scripts, without a server.
static bool dialogFlow(QApplication& app, const QString& folder) {
    auto step = [](const char* what) { std::cerr << "Dialogs: " << what << std::endl; return false; };
    QFile script(folder + "/quiet.mrc");
    if (!script.open(QIODevice::WriteOnly)) return step("cannot write script");
    script.write("alias quiet { echo -a shh }\n");
    script.close();
    ChatWindow window;
    window.show();
    auto trigger = [&](const QString& text) {
        for (auto* action : window.findChildren<QAction*>())
            if (action->text() == text) { action->trigger(); return true; }
        return false;
    };
    auto* composer = window.findChild<QTextEdit*>("ircComposer");
    if (!composer) return step("no composer");
    composer->setPlainText("/ignore pest!*@* 5");
    for (auto* button : window.findChildren<QPushButton*>())
        if (button->text() == "Send") { button->click(); break; }
    bool floodSeen = false, ignoreShown = false, ignoreRemoved = false;
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog || dialog->objectName() != "floodDialog") return;
        floodSeen = true;
        auto* ignores = dialog->findChild<QListWidget*>("floodIgnores");
        if (ignores && ignores->count() == 1 && ignores->item(0)->text().contains("pest!*@*")) {
            ignoreShown = true;
            ignores->item(0)->setSelected(true);
            dialog->findChild<QPushButton*>("floodRemove")->click();
            ignoreRemoved = ignores->count() == 1 && !(ignores->item(0)->flags() & Qt::ItemIsSelectable);
        }
        dialog->findChild<QCheckBox*>("floodEnabled")->setChecked(true);
        dialog->findChild<QCheckBox*>("floodPace")->setChecked(false);
        dialog->findChild<QSpinBox*>("floodLines")->setValue(9);
        dialog->findChild<QSpinBox*>("floodIgnoreMinutes")->setValue(12);
        dialog->accept();
    });
    if (!trigger("&Flood Protection...")) return step("no Flood Protection menu item");
    if (!floodSeen) return step("flood dialog not shown");
    if (!ignoreShown) return step("ignore not listed");
    if (!ignoreRemoved) return step("ignore not removed");
    const QString saved = QSettings().value("chat/flood").toString();
    if (!saved.contains("enabled=1") || !saved.contains("pace=0") || !saved.contains("lines=9") ||
        !saved.contains("ignoreMinutes=12"))
        return step("flood settings not saved");
    QSettings().setValue("chat/flood", "enabled=0 pace=0");

    QString status;
    bool scriptsSeen = false;
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog || dialog->objectName() != "scriptsDialog") return;
        scriptsSeen = true;
        auto* list = dialog->findChild<QTreeWidget*>("scriptList");
        for (int i = 0; list && i < list->topLevelItemCount(); ++i) {
            auto* item = list->topLevelItem(i);
            if (item->text(0) != "quiet.mrc") continue;
            item->setCheckState(0, Qt::Unchecked);
            for (int j = 0; j < list->topLevelItemCount(); ++j)
                if (list->topLevelItem(j)->text(0) == "quiet.mrc") status = list->topLevelItem(j)->text(2);
            list->topLevelItem(i)->setCheckState(0, Qt::Checked);
        }
        dialog->reject();
    });
    if (!trigger("&Scripts...")) return step("no Scripts menu item");
    if (!scriptsSeen) return step("scripts dialog not shown");
    if (status != "Disabled") { std::cerr << "Dialogs: status was " << status.toStdString() << std::endl; return false; }
    (void)app;
    QFile::remove(folder + "/quiet.mrc");
    return true;
}

// Flood protection on: a flooding host is ignored and the user told once;
// typed lines go out in a burst and then at the server's pace.
// The original's room backdrop (operators only) and profiles (protsupp.cpp).
static bool backdropProfileFlow(QApplication& app) {
    QSettings().setValue("profile", "I draw the comics");
    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, 0)) return false;
    QByteArray received;
    QPointer<QTcpSocket> peer;
    QObject::connect(&server, &QTcpServer::newConnection, &app, [&] {
        peer = server.nextPendingConnection();
        QObject::connect(peer, &QTcpSocket::readyRead, &app, [&] { received += peer->readAll(); });
    });
    ChatWindow window;
    window.show();
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        dialog->findChild<QLineEdit*>("ircServer")->setText("127.0.0.1");
        dialog->findChild<QSpinBox*>("ircPort")->setValue(server.serverPort());
        dialog->findChild<QLineEdit*>("ircNickname")->setText("Guest");
        dialog->findChild<QLineEdit*>("ircChannel")->setText("#room");
        dialog->findChild<QCheckBox*>("ircTls")->setChecked(false);
        dialog->accept();
    });
    for (auto* action : window.findChildren<QAction*>())
        if (action->text() == "Connect") { action->trigger(); break; }
    auto step = [](const char* what) { std::cerr << "Backdrop/profile: " << what << std::endl; return false; };
    auto action = [&](const QString& text) {
        for (auto* a : window.findChildren<QAction*>()) if (a->text() == text) { a->trigger(); return true; }
        return false;
    };
    auto synced = [&](int n) {
        const auto id = QByteArray::number(n);
        peer->write("PING :sync" + id + "\r\n");
        return waitFor(app, [&] { return received.contains("PONG :sync" + id + "\r\n"); });
    };
    if (!waitFor(app, [&] { return peer && received.contains("CAP LS 302\r\n"); })) return step("no CAP LS");
    peer->write(":s CAP * LS :server-time\r\n");
    if (!waitFor(app, [&] { return received.contains("CAP REQ"); })) return step("caps not requested");
    peer->write(":s CAP * ACK :server-time\r\n:s 001 Guest :welcome\r\n");
    if (!waitFor(app, [&] { return received.contains("JOIN #room\r\n"); })) return step("no JOIN");
    peer->write(":Guest!u@h JOIN #room\r\n:s 353 Guest = #room :@Op Plain Guest\r\n:s 366 Guest #room :End\r\n");
    auto* chooser = window.findChild<QComboBox*>("backdropChooser");
    auto* canvas = dynamic_cast<ComicCanvas*>(window.findChild<QWidget*>("transcriptCanvas"));
    if (!chooser || !canvas || !synced(1)) return step("not joined");
    const auto shown = canvas->messageCount();
    // Only an operator's backdrop counts, and the lines never become panels.
    peer->write(":Plain!u@h PRIVMSG #room :# BDrop2: space.bgb,\r\n");
    if (!synced(2) || canvas->currentBackdrop() != "room") return step("non-operator changed the backdrop");
    peer->write(":Op!u@h PRIVMSG #room :# BDrop2: field.bgb,\r\n:Op!u@h PRIVMSG #room :# BDrop:  field\r\n");
    if (!synced(3) || canvas->currentBackdrop() != "field" || chooser->currentText() != "field") return step("operator backdrop not applied");
    if (canvas->messageCount() != shown) return step("backdrop lines shown");
    peer->write(":Op!u@h PROP #room bk :clouds.bgb,\r\n");
    if (!synced(4) || canvas->currentBackdrop() != "clouds") return step("room property not applied");
    // Sending needs operator status.
    received.clear();
    if (!action("Send &Backdrop to Room") || !synced(5) || received.contains("BDrop")) return step("sent without operator status");
    peer->write(":Op!u@h MODE #room +o Guest\r\n");
    if (!synced(6) || !action("Send &Backdrop to Room") ||
        !waitFor(app, [&] { return received.contains("PRIVMSG #room :# BDrop2: clouds.bgb,\r\nPRIVMSG #room :# BDrop:  clouds\r\n"); }))
        return step("operator backdrop not sent");
    // Profiles: ours on request, theirs only when asked for.
    peer->write(":Plain!u@h PRIVMSG Guest :# GetInfo\r\n");
    if (!waitFor(app, [&] { return received.contains("PRIVMSG Plain :# HeresInfo: I draw the comics\r\n"); })) return step("profile not answered");
    peer->write(":Plain!u@h PRIVMSG Guest :# HeresInfo: unasked\r\n");
    if (!synced(7) || window.statusBar()->currentMessage().contains("unasked")) return step("unasked profile shown");
    auto* members = window.findChild<QListWidget*>("memberList");
    const auto found = members ? members->findItems("Plain", Qt::MatchExactly) : QList<QListWidgetItem*>{};
    if (found.isEmpty()) return step("member missing");
    members->setCurrentItem(found.front());
    if (!action("Get &Profile") || !waitFor(app, [&] { return received.contains("PRIVMSG Plain :# GetInfo\r\n"); })) return step("profile not requested");
    peer->write(":Plain!u@h PRIVMSG Guest :# HeresInfo: Likes long walks\r\n");
    if (!waitFor(app, [&] { return window.statusBar()->currentMessage() == "Plain's profile:  Likes long walks"; })) return step("profile not shown");
    // Your own profile needs no round trip.
    const auto self = members->findItems("@Guest", Qt::MatchExactly);
    if (self.isEmpty()) return step("self missing");
    members->setCurrentItem(self.front());
    received.clear();
    if (!action("Get &Profile") || window.statusBar()->currentMessage() != "Guest's profile:  I draw the comics" ||
        !synced(8) || received.contains("GetInfo")) return step("own profile not shown locally");
    {
        // The member list's status icon follows ignoring and being away.
        auto* words = window.findChild<QTextEdit*>("ircComposer");
        auto status = [&](const QString& name) {
            const auto items = members->findItems(name, Qt::MatchExactly);
            return items.size() == 1 ? items.front()->data(Qt::UserRole + 2).toString() : QString{};
        };
        auto command = [&](const QString& line) {
            words->setPlainText(line);
            for (auto* button : window.findChildren<QPushButton*>())
                if (button->text() == "Send") button->click();
        };
        if (!words || status("@Guest") != "glyphs/check" || status("Plain") != "glyphs/member-say") return step("status icons");
        command("/ignore Plain");
        if (status("Plain") != "glyphs/ignored") return step("ignored icon");
        command("/unignore all");
        if (status("Plain") != "glyphs/member-say") return step("unignored icon");
        peer->write(":Plain!u@h AWAY :lunch\r\n");
        if (!waitFor(app, [&] { return status("Plain") == "glyphs/coffee"; })) return step("away icon");
        peer->write(":Plain!u@h AWAY\r\n");
        if (!waitFor(app, [&] { return status("Plain") == "glyphs/member-say"; })) return step("back icon");
    }
    // History never turns backdrop lines into panels.
    ircv3::HistoryEntry old;
    old.sender = "Op";
    old.text = "# BDrop2: space.bgb,";
    old.time = "2026-01-01T00:00:00.000Z";
    const auto before = canvas->messageCount();
    canvas->prependHistory({old});
    if (canvas->messageCount() != before) return step("history backdrop shown");
    // A room's backdrop stays with the room: leaving brings back your own.
    peer->write(":Guest!u@h PART #room\r\n");
    if (!synced(9) || canvas->currentBackdrop() != "room" || chooser->currentText() != "room") return step("own backdrop not restored");
    QSettings().remove("profile");
    return true;
}

static bool floodFlow(QApplication& app) {
    QSettings().setValue("chat/flood", "enabled=1 pace=1");
    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, 0)) return false;
    QByteArray received;
    QPointer<QTcpSocket> peer;
    QObject::connect(&server, &QTcpServer::newConnection, &app, [&] {
        peer = server.nextPendingConnection();
        QObject::connect(peer, &QTcpSocket::readyRead, &app, [&] { received += peer->readAll(); });
    });
    ChatWindow window;
    window.show();
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        dialog->findChild<QLineEdit*>("ircServer")->setText("127.0.0.1");
        dialog->findChild<QSpinBox*>("ircPort")->setValue(server.serverPort());
        dialog->findChild<QLineEdit*>("ircNickname")->setText("Guest");
        dialog->findChild<QLineEdit*>("ircChannel")->setText("#room");
        dialog->findChild<QCheckBox*>("ircTls")->setChecked(false);
        dialog->accept();
    });
    for (auto* action : window.findChildren<QAction*>())
        if (action->text() == "Connect") { action->trigger(); break; }
    auto step = [](const char* what) { std::cerr << "Flood: " << what << std::endl; return false; };
    if (!waitFor(app, [&] { return peer && received.contains("CAP LS 302" "\r\n"); })) return step("no CAP LS");
    peer->write(":s CAP * LS :server-time" "\r\n");
    if (!waitFor(app, [&] { return received.contains("CAP REQ"); })) return step("caps not requested");
    peer->write(":s CAP * ACK :server-time" "\r\n" ":s 001 Guest :welcome" "\r\n");
    if (!waitFor(app, [&] { return received.contains("JOIN #room" "\r\n"); })) return step("no JOIN");
    peer->write(":Guest!u@h JOIN #room" "\r\n");
    auto* canvas = dynamic_cast<ComicCanvas*>(window.findChild<QWidget*>("transcriptCanvas"));
    auto* text = dynamic_cast<TextTranscript*>(window.findChild<QWidget*>("textTranscript"));
    auto* composer = window.findChild<QTextEdit*>("ircComposer");
    if (!canvas || !text || !composer) return step("widgets missing");
    if (!waitFor(app, [&] { return composer->isEnabled(); })) return step("composer disabled");
    const auto shown = canvas->messageCount();
    QByteArray burst;
    for (int i = 0; i < 12; ++i) burst += ":pest!p@flood.example PRIVMSG #room :line " + QByteArray::number(i) + "\r\n";
    peer->write(burst);
    if (!waitFor(app, [&] { return text->plainText().contains("ignoring *!*@flood.example (pest)"); })) return step("flooder not ignored");
    if (canvas->messageCount() - shown > 8) return step("flood shown");
    // Twelve typed lines: a burst goes at once, the rest wait their turn.
    for (int i = 0; i < 12; ++i) {
        composer->setPlainText(QStringLiteral("typed %1").arg(i));
        for (auto* button : window.findChildren<QPushButton*>())
            if (button->text() == "Send") { button->click(); break; }
    }
    app.processEvents();
    // In comic view each line carries its pose first.
    auto typed = [&](int i) {
        return QRegularExpression(QStringLiteral(R"(PRIVMSG #room :(\(#G[^)]*\) )?typed %1\r\n)").arg(i))
            .match(QString::fromUtf8(received)).hasMatch();
    };
    if (!waitFor(app, [&] { return typed(0); })) return step("first line held");
    if (typed(11)) return step("not paced");
    if (!waitFor(app, [&] { return typed(6); })) return step("pacing stalled");
    QSettings().setValue("chat/flood", "enabled=0 pace=0");
    return true;
}

// Room > Room List and Room Properties, member actions, Tools > Away and
// Tools > Notifications (MONITOR) against a scripted server.
bool roomToolsFlow(QApplication& app) {
    QSettings().setValue("notify/people", QStringList{"Friend"});
    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, 0)) return false;
    QByteArray received;
    QPointer<QTcpSocket> peer;
    QObject::connect(&server, &QTcpServer::newConnection, &app, [&] {
        peer = server.nextPendingConnection();
        QObject::connect(peer, &QTcpSocket::readyRead, &app, [&] { received += peer->readAll(); });
    });
    ChatWindow window;
    window.show();
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        dialog->findChild<QLineEdit*>("ircServer")->setText("127.0.0.1");
        dialog->findChild<QSpinBox*>("ircPort")->setValue(server.serverPort());
        dialog->findChild<QLineEdit*>("ircNickname")->setText("Guest");
        dialog->findChild<QLineEdit*>("ircChannel")->setText("#room");
        dialog->findChild<QCheckBox*>("ircTls")->setChecked(false);
        dialog->accept();
    });
    auto trigger = [&](const QString& text) {
        for (auto* action : window.findChildren<QAction*>())
            if (action->text() == text) { action->trigger(); return true; }
        return false;
    };
    trigger("Connect");
    auto step = [](const char* what) { std::cerr << "Room tools: " << what << std::endl; return false; };
    if (!waitFor(app, [&] { return peer && received.contains("CAP LS 302" "\r\n"); })) return step("no CAP LS");
    peer->write(":s CAP * LS :server-time" "\r\n");
    if (!waitFor(app, [&] { return received.contains("CAP REQ"); })) return step("caps not requested");
    peer->write(":s CAP * ACK :server-time" "\r\n" ":s 001 Guest :welcome" "\r\n"
                ":s 005 Guest MONITOR=100 CHANTYPES=# :are supported" "\r\n");
    if (!waitFor(app, [&] { return received.contains("MONITOR + Friend" "\r\n"); })) return step("no MONITOR");
    if (!waitFor(app, [&] { return received.contains("JOIN #room" "\r\n"); })) return step("no JOIN");
    peer->write(":Guest!u@h JOIN #room" "\r\n" ":s 353 Guest = #room :@Guest Friend" "\r\n"
                ":s 366 Guest #room :End" "\r\n" ":s 332 Guest #room :Old topic" "\r\n");
    auto* composer = window.findChild<QTextEdit*>("ircComposer");
    if (!composer || !waitFor(app, [&] { return composer->isEnabled() && window.operatorNow(); })) return step("not in the room");

    // Room list.
    if (!trigger("Room &List...")) return step("no Room List");
    if (!waitFor(app, [&] { return received.contains("\r\nLIST\r\n"); })) return step("no LIST");
    peer->write(":s 321 Guest Channel :Users Name" "\r\n" ":s 322 Guest #fun 12 :Fun room" "\r\n"
                ":s 322 Guest #quiet 2 :Shh" "\r\n" ":s 323 Guest :End of LIST" "\r\n");
    auto* rooms = window.findChild<QTreeWidget*>("roomList");
    if (!rooms || !waitFor(app, [&] { return rooms->topLevelItemCount() == 2; })) return step("rooms not listed");
    if (rooms->topLevelItem(0)->text(0) != "#fun") return step("rooms not sorted by people");
    rooms->window()->close();

    // Room properties: the modes arrive, then OK sends what changed.
    if (!trigger("Room &Properties...")) return step("no Room Properties");
    if (!waitFor(app, [&] { return received.contains("MODE #room\r\n"); })) return step("no MODE query");
    peer->write(":s 324 Guest #room +tnk secret" "\r\n");
    auto* topic = window.findChild<QPlainTextEdit*>("roomTopic");
    auto* properties = topic ? dynamic_cast<RoomPropertiesDialog*>(topic->window()) : nullptr;
    if (!properties || topic->toPlainText() != "Old topic") return step("no topic");
    QCheckBox* topicLock = nullptr;
    for (auto* box : properties->findChildren<QCheckBox*>()) if (box->text().contains("topic")) topicLock = box;
    if (!topicLock || !waitFor(app, [&] { return topicLock->isChecked(); })) return step("modes not shown");
    topicLock->setChecked(false);
    properties->findChild<QSpinBox*>()->setValue(10);
    topic->setPlainText("New topic");
    properties->accept();
    if (!waitFor(app, [&] { return received.contains("TOPIC #room :New topic\r\n") && received.contains("MODE #room -t+l 10\r\n"); }))
        return step("properties not sent");

    // Member actions, away and a watched person coming online.
    window.memberAction("op", "Friend");
    window.memberAction("voice", "Friend");
    if (!waitFor(app, [&] { return received.contains("MODE #room +o Friend\r\n") && received.contains("MODE #room +v Friend\r\n"); }))
        return step("operator actions not sent");
    window.memberAction("ignore", "Friend");
    if (!window.menuIgnores.contains("friend")) return step("not ignored");
    window.memberAction("ignore", "Friend");
    if (window.menuIgnores.contains("friend")) return step("not unignored");
    peer->write(":s 306 Guest :You have been marked as being away" "\r\n" ":s 730 Guest :Friend!f@h" "\r\n");
    if (!waitFor(app, [&] { return window.awayAction->isChecked() && window.watchOnline.contains("friend"); }))
        return step("away or online not noted");
    QSettings().remove("notify/people");
    return true;
}

// Several rooms on one connection: a tab each, news in a room behind the
// one in front, switching, and leaving.
bool multipleRoomsFlow(QApplication& app) {
    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, 0)) return false;
    QByteArray received;
    QPointer<QTcpSocket> peer;
    QObject::connect(&server, &QTcpServer::newConnection, &app, [&] {
        peer = server.nextPendingConnection();
        QObject::connect(peer, &QTcpSocket::readyRead, &app, [&] { received += peer->readAll(); });
    });
    ChatWindow window;
    window.show();
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        dialog->findChild<QLineEdit*>("ircServer")->setText("127.0.0.1");
        dialog->findChild<QSpinBox*>("ircPort")->setValue(server.serverPort());
        dialog->findChild<QLineEdit*>("ircNickname")->setText("Guest");
        dialog->findChild<QLineEdit*>("ircChannel")->setText("#room");
        dialog->findChild<QCheckBox*>("ircTls")->setChecked(false);
        dialog->accept();
    });
    for (auto* action : window.findChildren<QAction*>())
        if (action->text() == "Connect") { action->trigger(); break; }
    auto step = [](const char* what) { std::cerr << "Multiple rooms: " << what << std::endl; return false; };
    if (!waitFor(app, [&] { return peer && received.contains("CAP LS 302" "\r\n"); })) return step("no CAP LS");
    peer->write(":s CAP * LS :server-time" "\r\n");
    if (!waitFor(app, [&] { return received.contains("CAP REQ"); })) return step("caps not requested");
    peer->write(":s CAP * ACK :server-time" "\r\n" ":s 001 Guest :welcome" "\r\n" ":s 005 Guest CHANTYPES=#& :are supported" "\r\n");
    if (!waitFor(app, [&] { return received.contains("JOIN #room" "\r\n"); })) return step("no JOIN");
    peer->write(":Guest!u@h JOIN #room" "\r\n" ":s 353 Guest = #room :Guest Friend" "\r\n" ":s 366 Guest #room :End" "\r\n");
    if (!waitFor(app, [&] { return window.pages.size() == 1 && window.joined; })) return step("first room not open");

    // A second room opens its own tab in front; the first stays joined.
    if (!window.joinRoom("#second")) return step("could not ask to join");
    if (!waitFor(app, [&] { return received.contains("JOIN #second" "\r\n"); })) return step("no second JOIN");
    if (received.contains("PART #room")) return step("joining left the first room");
    peer->write(":Guest!u@h JOIN #second" "\r\n" ":s 353 Guest = #second :@Guest Friend Other" "\r\n"
                ":s 366 Guest #second :End" "\r\n" ":s 332 Guest #second :Second topic" "\r\n");
    if (!waitFor(app, [&] { return window.pages.size() == 2 && window.activePage == 1; })) return step("second tab not in front");
    if (window.currentChannel != "#second" || window.session.channel() != "#second" || window.roomTabs->count() != 3 ||
        window.roomTabs->tabText(2) != "#second" || window.roomTopic != "Second topic")
        return step("second room not shown");
    if (window.pages[0].canvas == window.pages[1].canvas) return step("rooms share a page");
    if (!window.operatorNow()) return step("operator status not the second room's");
    if (window.session.members("#room").size() != 2 || window.session.members("#second").size() != 3)
        return step("members not kept per room");

    // News in the room behind: its own page, and its tab marked.
    const int before = window.pages[0].canvas->panelCount(), frontBefore = window.pages[1].canvas->panelCount();
    peer->write(":Friend!f@h PRIVMSG #room :Hello from behind" "\r\n");
    if (!waitFor(app, [&] { return window.pages[0].unread; })) return step("background room not marked");
    if (window.pages[0].canvas->panelCount() <= before || window.pages[1].canvas->panelCount() != frontBefore)
        return step("message drawn in the wrong room");

    // What you type goes to the room in front.
    window.input->setPlainText("Hi second");
    QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(window.input, &enter);
    if (!waitFor(app, [&] { return received.contains("PRIVMSG #second :"); })) return step("text not sent to the second room");

    // Switching tabs brings the first room back and clears its mark.
    window.roomTabs->setCurrentIndex(1);
    if (!waitFor(app, [&] { return window.activePage == 0; })) return step("tab did not switch");
    if (window.currentChannel != "#room" || window.session.channel() != "#room" || window.pages[0].unread || window.operatorNow())
        return step("first room not in front");
    // Joining a room you are in only brings it forward.
    received.clear();
    if (!window.joinRoom("#SECOND") || window.activePage != 1 || received.contains("JOIN")) return step("rejoin sent");

    // A quit reaches every room; leaving one closes its tab only.
    peer->write(":Friend!f@h QUIT :bye" "\r\n");
    if (!waitFor(app, [&] { return !window.session.member("#room", "Friend") && !window.session.member("#second", "Friend"); }))
        return step("quit not applied to both rooms");
    peer->write(":Guest!u@h PART #room" "\r\n");
    if (!waitFor(app, [&] { return window.pages.size() == 1; })) return step("left room kept its tab");
    if (window.activePage != 0 || window.currentChannel != "#second" || !window.joined || window.roomTabs->count() != 2)
        return step("remaining room not in front");
    // The tab's close button leaves the room.
    emit window.roomTabs->tabCloseRequested(1);
    if (!waitFor(app, [&] { return received.contains("PART #second" "\r\n"); })) return step("close did not leave");
    peer->write(":Guest!u@h PART #second" "\r\n");
    if (!waitFor(app, [&] { return window.pages.isEmpty() && !window.joined && window.roomTabs->count() == 1; }))
        return step("last room not closed");
    return true;
}

// Typing status, replies, reactions and edits in an ordinary room.
static bool messagingFlow(QApplication& app) {
    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, 0)) return false;
    QByteArray received;
    QPointer<QTcpSocket> peer;
    QObject::connect(&server, &QTcpServer::newConnection, &app, [&] {
        peer = server.nextPendingConnection();
        QObject::connect(peer, &QTcpSocket::readyRead, &app, [&] { received += peer->readAll(); });
    });
    ChatWindow window;
    window.show();
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        dialog->findChild<QLineEdit*>("ircServer")->setText("127.0.0.1");
        dialog->findChild<QSpinBox*>("ircPort")->setValue(server.serverPort());
        dialog->findChild<QLineEdit*>("ircNickname")->setText("Guest");
        dialog->findChild<QLineEdit*>("ircChannel")->setText("#room");
        dialog->findChild<QCheckBox*>("ircTls")->setChecked(false);
        dialog->accept();
    });
    for (auto* action : window.findChildren<QAction*>())
        if (action->text() == "Connect") { action->trigger(); break; }
    auto step = [](const char* what) { std::cerr << "Messaging: " << what << std::endl; return false; };
    if (!waitFor(app, [&] { return peer && received.contains("CAP LS 302\r\n"); })) return step("no CAP LS");
    const QByteArray caps = "draft/message-editing echo-message message-tags server-time";
    peer->write(":s CAP * LS :" + caps + "\r\n");
    if (!waitFor(app, [&] { return received.contains("CAP REQ :" + caps + "\r\n"); })) return step("caps not requested");
    peer->write(":s CAP * ACK :" + caps + "\r\n:s 001 Guest :welcome\r\n");
    if (!waitFor(app, [&] { return received.contains("JOIN #room\r\n"); })) return step("no JOIN");
    peer->write(":Guest!u@h JOIN #room\r\n");
    auto* canvas = dynamic_cast<ComicCanvas*>(window.findChild<QWidget*>("transcriptCanvas"));
    auto* text = dynamic_cast<TextTranscript*>(window.findChild<QWidget*>("textTranscript"));
    auto* composer = window.findChild<QTextEdit*>("ircComposer");
    auto* typing = window.findChild<QLabel*>("typingIndicator");
    auto* context = window.findChild<QLabel*>("composeContext");
    if (!canvas || !text || !composer || !typing || !context) return step("widgets missing");
    if (!waitFor(app, [&] { return composer->isEnabled(); })) return step("composer disabled");
    auto entry = [&](const char* id) { return text->entryFor(QString::fromLatin1(id)); };
    auto act = [&](const char* id, const QString& label) {
        const auto* e = entry(id);
        if (!e) return false;
        QMenu menu;
        text->messageMenu(menu, *e);
        for (auto* a : menu.findChildren<QAction*>())
            if (a->text() == label) { a->trigger(); return true; }
        return false;
    };
    auto send = [&](const QString& label) {
        for (auto* button : window.findChildren<QPushButton*>())
            if (button->text() == label) { button->click(); return true; }
        return false;
    };
    const QString thumbs = QString::fromUtf8("\xF0\x9F\x91\x8D");

    peer->write("@+typing=active :bob!u@h TAGMSG #room\r\n");
    if (!waitFor(app, [&] { return typing->text().startsWith("bob is typing"); })) return step("typing not shown");
    const auto start = canvas->messageCount();
    peer->write("@msgid=m1 :bob!u@h PRIVMSG #room :first words\r\n");
    if (!waitFor(app, [&] { return canvas->messageCount() == start + 1 && typing->text().isEmpty(); }))
        return step("message did not end typing");
    peer->write("@msgid=m2;+draft/reply=m1 :carol!u@h PRIVMSG #room :answer\r\n");
    if (!waitFor(app, [&] { return entry("m2") && entry("m2")->replyTo == "bob: first words"; })) return step("reply context");
    peer->write("@+draft/react=" + thumbs.toUtf8() + ";+draft/reply=m1 :carol!u@h TAGMSG #room\r\n");
    if (!waitFor(app, [&] { return entry("m1")->reactions.value(thumbs) == QStringList{"carol"}; })) return step("reaction");
    if (!text->plainText().contains(thumbs + " 1")) return step("reaction not rendered");
    // Only the author's edit applies.
    peer->write("@msgid=m1;+draft/edit=m1;+draft/revision=1 :mallory!u@h PRIVMSG #room :forged\r\n");
    peer->write("@msgid=m1;+draft/edit=m1;+draft/revision=1 :bob!u@h PRIVMSG #room :better words\r\n");
    if (!waitFor(app, [&] { return entry("m1")->text == "better words" && entry("m1")->edited; })) return step("edit");
    if (canvas->messageCount() != start + 2 || canvas->messageAt(start).text != "better words") return step("canvas edit");
    if (!text->plainText().contains("better words (edited)") || text->plainText().contains("forged")) return step("edit render");

    composer->setPlainText("drafting");
    if (!waitFor(app, [&] { return received.contains("@+typing=active TAGMSG #room\r\n"); })) return step("typing not sent");
    composer->clear();
    if (!waitFor(app, [&] { return received.contains("@+typing=done TAGMSG #room\r\n"); })) return step("typing done not sent");

    if (!act("m1", "Reply") || !context->isVisible() || !context->text().contains("bob: better words")) return step("reply start");
    composer->setPlainText("agreed");
    const QRegularExpression agreed(R"(@\+draft/reply=m1 PRIVMSG #room :(\(#G[^)]*\) )?agreed\r\n)");  // with its pose in comic view
    if (!send("Send") || !waitFor(app, [&] { return agreed.match(QString::fromUtf8(received)).hasMatch(); }))
        return step("reply send");
    if (context->isVisible()) return step("reply context stayed");
    if (!act("m1", "Reply")) return step("second reply");
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(composer, &escape);
    if (context->isVisible()) return step("Esc did not cancel the reply");

    if (!act("m2", thumbs) || !waitFor(app, [&] {
            return received.contains("@+draft/react=" + thumbs.toUtf8() + ";+draft/reply=m2 TAGMSG #room\r\n"); }))
        return step("react send");
    peer->write("@+draft/react=" + thumbs.toUtf8() + ";+draft/reply=m2 :Guest!u@h TAGMSG #room\r\n");
    if (!waitFor(app, [&] { return entry("m2")->reactions.value(thumbs) == QStringList{"Guest"}; })) return step("own reaction");
    if (!act("m2", "Remove " + thumbs) || !waitFor(app, [&] {
            return received.contains("@+draft/unreact=" + thumbs.toUtf8() + ";+draft/reply=m2 TAGMSG #room\r\n"); }))
        return step("unreact send");

    peer->write("@msgid=m3 :Guest!u@h PRIVMSG #room :tpyo\r\n");
    if (!waitFor(app, [&] { return entry("m3") != nullptr; })) return step("own message");
    if (act("m1", "Edit")) return step("edit offered for another user's message");
    if (!act("m3", "Edit") || composer->toPlainText() != "tpyo") return step("edit start");
    composer->setPlainText("typo");
    if (!send("Save") || !waitFor(app, [&] { return received.contains("EDIT #room m3 :typo\r\n"); })) return step("edit send");
    peer->write("@msgid=m3;+draft/edit=m3;+draft/revision=1 :Guest!u@h PRIVMSG #room :typo\r\n");
    if (!waitFor(app, [&] { return entry("m3")->text == "typo" && entry("m3")->edited; })) return step("own edit");
    // Removal needs an authenticated account with draft/message-redaction.
    if (act("m3", QString::fromUtf8("Remove for everyone\xE2\x80\xA6"))) return step("removal offered to a guest");

    // Slash commands, and the server's answers in the transcript.
    auto command = [&](const QString& typed, const QByteArray& wire) {
        composer->setPlainText(typed);
        return send("Send") && waitFor(app, [&] { return received.contains(wire); }) && composer->toPlainText().isEmpty();
    };
    const auto typingBefore = received.count("@+typing=active");
    if (!command("/whois bob", "\r\nWHOIS bob\r\n")) return step("/whois");
    if (received.count("@+typing=active") != typingBefore) return step("a command was announced as typing");
    peer->write(":s 311 Guest bob u h * :Bob Real\r\n:s NOTICE Guest :MEMO: sent to alice\r\n"
                ":s FAIL MEMO ACCOUNT_REQUIRED :Log in to read your offline memos\r\n");
    if (!waitFor(app, [&] {
            const auto shown = text->plainText();
            auto* server = dynamic_cast<TextTranscript*>(window.findChild<QWidget*>("statusLog"));
            return shown.contains("bob is u@h * Bob Real") && server && server->plainText().contains("MEMO: sent to alice") &&
                   shown.contains("FAIL MEMO: Log in to read your offline memos"); }))
        return step("server replies not shown");
    if (!command("/memo send alice see you soon", "\r\nMEMO SEND alice :see you soon\r\n")) return step("/memo");
    if (!command("/msg #room hi there", "\r\nPRIVMSG #room :hi there\r\n")) return step("/msg room");
    if (!command("/msg bob psst", "\r\nPRIVMSG bob :psst\r\n")) return step("/msg nick");
    if (!command("/away lunch", "\r\nAWAY :lunch\r\n") || !command("/back", "\r\nAWAY\r\n")) return step("/away");
    if (!command("/topic new plan", "\r\nTOPIC #room :new plan\r\n")) return step("/topic");
    if (!command("/monitor + bob", "\r\nMONITOR + bob\r\n")) return step("raw fallback");
    if (!command("/quote MODE #room +m", "\r\nMODE #room +m\r\n")) return step("/quote");
    composer->setPlainText("/quote CAP LS");
    send("Send");
    for (int i = 0; i < 10; ++i) app.processEvents(QEventLoop::AllEvents, 10);
    if (received.contains("\r\nCAP LS\r\n") || composer->toPlainText().isEmpty()) return step("/quote CAP was sent");
    composer->clear();
    return true;
}

static bool onyxRoomFlow(QApplication& app) {
    TestTlsServer server;
    if (!server.listen(QHostAddress::LocalHost)) return false;
    ChatWindow window;
    window.show();
    QTimer::singleShot(0,&window,[&] {
        auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        dialog->findChild<QLineEdit*>("ircServer")->setText("127.0.0.1");
        dialog->findChild<QSpinBox*>("ircPort")->setValue(server.serverPort());
        dialog->findChild<QLineEdit*>("ircNickname")->setText("Guest");
        dialog->findChild<QLineEdit*>("ircChannel")->setText("#room");
        dialog->accept();
    });
    for (auto* action:window.findChildren<QAction*>()) if (action->text()=="Connect") { action->trigger(); break; }
    auto& wire=server.received;
    if (!waitFor(app,[&]{return wire.contains("CAP LS 302\r\n");})) return false;
    auto send=[&](QByteArray data){server.peer->write(data+"\r\n");};
    send(":srv CAP * LS :onyx/e2ee");
    if (!waitFor(app,[&]{return wire.contains("CAP END\r\n");}) || wire.contains("CAP REQ")) return false;
    send(":srv 001 Guest :welcome");
    if (!waitFor(app,[&]{return wire.contains("JOIN #room\r\n");})) return false;
    send(":Guest!id@host JOIN #room");
    if (!waitFor(app,[&]{return wire.contains("IRCX\r\n");})) return false;
    auto* composer=window.findChild<QTextEdit*>("ircComposer");
    auto* canvas=dynamic_cast<ComicCanvas*>(window.findChild<QWidget*>("transcriptCanvas"));
    if (!composer || !canvas || composer->isEnabled()) return false;
    auto submit=[&](QString text) {
        composer->setPlainText(text);
        for (auto* button:window.findChildren<QPushButton*>()) if (button->text()=="Send") button->click();
    };
    // Lines the user wrote: the character announcement carries no user text.
    auto said=[&] { auto w=wire; w.replace("PRIVMSG #room :# Appears as ", ""); return w.count("PRIVMSG"); };
    auto synced=[&](int n) {
        auto id=QByteArray::number(n);
        send("PING :barrier"+id);
        return waitFor(app,[&]{return wire.contains("PONG :barrier"+id+"\r\n");});
    };
    submit("unknown secret");
    send(":srv 800 Guest 1 0 0 512 :OID=visible");
    const QByteArray read="PROP #room SECURITY,encryption-policy\r\n";
    if (!waitFor(app,[&]{return wire.contains(read);})) return false;
    send(":srv 818 Guest #room SECURITY :e2ee=off hist=members");
    send(":setter!i@h PROP #room encryption-policy :required");
    send(":srv 819 Guest #room :End");
    if (!waitFor(app,[&]{return wire.count(read)==2;})) return false;
    submit("/me forbidden action");
    send(":other 818 Guest #room SECURITY :e2ee=off");
    send(":srv 818 Guest #room SECURITY :e2ee=required");
    send(":srv 818 Guest #room encryption-policy :required");
    send(":srv 819 Guest #room :End");
    send("@+onyx/e2ee=mls :Ann!i@h PRIVMSG #room :ONYXROOM1 secret-cipher");
    if (!synced(1) || !canvas->messageCount() || canvas->messageAt(0).text!="[Encrypted room message]") return false;
    submit("required secret");
    for (auto* action:window.findChildren<QAction*>()) if (action->text()=="Send pose") { action->trigger(); break; }
    if (!synced(2) || wire.contains("PRIVMSG") || composer->toPlainText()!="required secret") return false;  // not even the character
    send(":setter!i@h PROP #room encryption-policy :optional");
    if (!waitFor(app,[&]{return wire.count(read)==3;})) return false;
    submit("unchecked secret");
    composer->selectAll();
    composer->textCursor().removeSelectedText();
    if(!composer->document()->isUndoAvailable())return false;
    send(":srv 818 Guest #room SECURITY :e2ee=optional hist=members");
    send(":srv 819 Guest #room :End");
    if (!synced(3) || said() || !wire.contains("PRIVMSG #room :# Appears as ")) return false;  // announced once allowed
    composer->undo();
    for(auto* button:window.findChildren<QPushButton*>())if(button->text()=="Send")button->click();
    if(!synced(4)||wire.contains("unchecked secret")||!composer->toPlainText().isEmpty())return false;
    if (!composer->isEnabled()) return false;
    // Keep an ordinary draft through a refresh that confirms the same policy.
    composer->setPlainText("draft across a verified policy refresh");
    send(":setter!i@h PROP #room encryption-policy :off");
    if (!synced(5) || composer->isEnabled()) return false;
    send(":srv 818 Guest #room SECURITY :e2ee=off");
    send(":srv 819 Guest #room :End");
    if (!synced(6) || !composer->isEnabled() || composer->toPlainText()!="draft across a verified policy refresh") return false;
    // A draft that enters a required room must never be sent by a later plaintext grant.
    send(":setter!i@h PROP #room encryption-policy :required");
    send(":srv 818 Guest #room SECURITY :e2ee=required");
    send(":srv 819 Guest #room :End");
    if (!synced(7)) return false;
    send(":setter!i@h PROP #room encryption-policy :off");
    send(":srv 818 Guest #room SECURITY :e2ee=off");
    send(":srv 819 Guest #room :End");
    if (!synced(8) || !composer->isEnabled()) return false;
    for (auto* button:window.findChildren<QPushButton*>()) if (button->text()=="Send") button->click();
    if (!synced(9) || said() || composer->toPlainText()!="draft across a verified policy refresh" ||
        !window.statusBar()->currentMessage().contains("Clear it before sending")) return false;
    composer->selectAll();
    composer->textCursor().removeSelectedText();
    composer->undo();
    if (!composer->toPlainText().isEmpty()) return false;
    submit("explicitly allowed");
    // In comic view the line carries its pose first, as in the original.
    const QRegularExpression allowed(R"(PRIVMSG #room :(\(#G[^)]*\) )?explicitly allowed\r\n)");
    return waitFor(app,[&]{return allowed.match(QString::fromUtf8(wire)).hasMatch();}) && said()==1 &&
           wire.count("PRIVMSG #room :# Appears as ")==1;
}

#include "moderation_fixture.h"

static bool liveOnyxAttachment(QApplication& app, quint16 observerPort, quint16 tlsPort) {
    QTcpSocket observer;
    QByteArray traffic;
    QObject::connect(&observer, &QTcpSocket::readyRead, [&] { traffic += observer.readAll(); });
    observer.connectToHost(QHostAddress::LocalHost, observerPort);
    if (!waitFor(app, [&] { return observer.state() == QAbstractSocket::ConnectedState; })) return false;
    const auto exchange = [&](const QByteArray& line, const QByteArray& expected) {
        traffic.clear();
        observer.write(line + "\r\n");
        return waitFor(app, [&] { return traffic.contains(expected); });
    };
    if (!exchange("CAP LS 302", " LS ") ||
        !exchange("CAP REQ :draft/read-marker draft/message-redaction message-tags echo-message", " ACK ") ||
        !exchange("CAP END\r\nNICK Witness\r\nUSER witness 0 * :Witness", " 001 Witness ") ||
        !exchange("REGISTER fixture * local-attachment-password", "REGISTER SUCCESS fixture") ||
        !exchange("JOIN #original", " 366 Witness #original ") ||
        !exchange("MARKREAD #original timestamp=2020-01-01T00:00:00.000Z", "MARKREAD #original timestamp=") ||
        !exchange("PRIVMSG #original :missed before joining\r\nPING :seeded", "seeded")) return false;

    QTemporaryDir cacheDirectory;
    if (!cacheDirectory.isValid()) return false;
    ChatWindow window({},cacheDirectory.path());
    window.show();
    bool rewound = false;
    QObject::connect(window.statusBar(), &QStatusBar::messageChanged, &window, [&](const QString& status) {
        if (status == "Received missed messages for #original") rewound = true;
    });
    QAction* connectAction = nullptr;
    for (auto* action : window.findChildren<QAction*>())
        if (action->text() == "Connect") connectAction = action;
    if (!connectAction) return false;
    const auto open = [&](QString account, bool resume) {
        QTimer::singleShot(0, &window, [&, account, resume] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            dialog->findChild<QLineEdit*>("ircServer")->setText("127.0.0.1");
            dialog->findChild<QSpinBox*>("ircPort")->setValue(tlsPort);
            dialog->findChild<QLineEdit*>("ircNickname")->setText(resume ? "Reconnecting" : "Reader");
            dialog->findChild<QLineEdit*>("ircChannel")->setText(resume ? "#wrong" : "#original");
            auto* auth = dialog->findChild<QComboBox*>("ircAuth");
            auth->setCurrentIndex(auth->findData("PLAIN"));
            dialog->findChild<QLineEdit*>("ircAccount")->setText(account);
            dialog->findChild<QLineEdit*>("ircSecret")->setText("local-attachment-password");
            dialog->findChild<QComboBox*>("ircAttachment")->setCurrentIndex(resume ? 2 : 1);
            dialog->accept();
        });
        connectAction->trigger();
    };
    open("fixture", false);
    auto* draft = window.findChild<QTextEdit*>("ircComposer");
    if (!waitFor(app, [&] { return draft->isEnabled() && rewound; })) return false;
    auto* canvas = dynamic_cast<ComicCanvas*>(window.findChild<QWidget*>("transcriptCanvas"));
    if (!canvas || canvas->messageCount() != 1 || canvas->messageAt(0).text != "missed before joining") return false;
    if (!exchange("PRIVMSG #original :operator redaction fixture","operator redaction fixture") ||
        !waitFor(app,[&]{return canvas->messageCount()==2;})) return false;
    const auto redactedId=canvas->messageAt(1).msgid.toLatin1();
    if (redactedId.isEmpty()) return false;

    auto queryText = [&] {
        auto* log = dynamic_cast<TextTranscript*>(window.findChild<QWidget*>("query:visitor"));
        return log ? log->plainText() : QString{};
    };
    QTcpSocket visitor;
    QByteArray visitorTraffic;
    QObject::connect(&visitor, &QTcpSocket::readyRead, [&] { visitorTraffic += visitor.readAll(); });
    visitor.connectToHost(QHostAddress::LocalHost, observerPort);
    if (!waitFor(app, [&] { return visitor.state() == QAbstractSocket::ConnectedState; })) return false;
    visitor.write("CAP LS 302\r\nCAP REQ :message-tags draft/message-redaction\r\nNICK Visitor\r\nUSER visitor 0 * :Visitor\r\nCAP END\r\n");
    if (!waitFor(app, [&] { return visitorTraffic.contains(" 001 Visitor "); })) return false;
    visitor.write("JOIN #original\r\nREDACT #original "+redactedId+" :unapproved\r\n");
    const auto stillVisible=[&] {
        for (qsizetype i=0;i<canvas->messageCount();++i)
            if (canvas->messageAt(i).msgid.toLatin1()==redactedId) return true;
        return false;
    };
    if (!waitFor(app,[&]{return visitorTraffic.contains(" 482 ");}) || !stillVisible()) return false;
    if (!exchange("REDACT #original "+redactedId+" :removed"," REDACT #original ") ||
        !waitFor(app,[&]{return !stillVisible();})) {
        std::cerr<<"Onyx did not remove the approved message from the Qt conversation\n";
        return false;
    }
    if (canvas->messageAt(0).text!="missed before joining") return false;
    visitor.write("PRIVMSG Witness :incoming sibling copy\r\n");
    observer.write("PRIVMSG Visitor :outgoing sibling copy\r\n");
    if (!waitFor(app, [&] { return queryText().contains("incoming sibling copy") &&
                                  queryText().contains("outgoing sibling copy"); })) return false;
    // Reading the query tab tells the server how far you have read.
    auto* tabs = window.findChild<QTabBar*>("roomTabs");
    for (int i = 0; tabs && i < tabs->count(); ++i)
        if (tabs->tabText(i) == "Visitor") tabs->setCurrentIndex(i);
    QElapsedTimer pollMarker;
    pollMarker.start();
    qint64 nextPoll = 0;
    if (!waitFor(app, [&] {
        if (pollMarker.elapsed() >= nextPoll) {
            observer.write("MARKREAD Visitor\r\n");
            nextPoll = pollMarker.elapsed() + 250;
        }
        return traffic.contains("MARKREAD Visitor timestamp=");
    })) return false;
    QPushButton* privateSend = nullptr;
    for (auto* button : window.findChildren<QPushButton*>())
        if (button->text() == "Send") privateSend = button;
    if (!privateSend) return false;
    draft->setPlainText("private reply");
    privateSend->click();
    if (!draft->toPlainText().isEmpty() || !waitFor(app, [&] {
        return visitorTraffic.contains("PRIVMSG Visitor :private reply") && queryText().contains("private reply");
    })) return false;
    if (!tabs) return false;
    tabs->setCurrentIndex(1);
    QAction* mark = nullptr;
    for (auto* action : window.findChildren<QAction*>())
        if (action->text() == "Mark channel read") mark = action;
    if (!mark || !mark->isEnabled()) return false;
    mark->trigger();
    if (!waitFor(app, [&] { return window.statusBar()->currentMessage() == "Marked #original as read"; })) return false;
    if (!exchange("MARKREAD #original", "MARKREAD #original timestamp=") ||
        traffic.contains("timestamp=2020-01-01")) return false;
    connectAction->trigger();
    auto* socket = window.findChild<QTcpSocket*>();
    if (!waitFor(app, [&] { return socket->state() == QAbstractSocket::UnconnectedState; })) return false;
    if (window.findChild<QWidget*>("query:visitor") && !queryText().contains("private reply")) return false;
    open("other-account", true);
    if (socket->state() != QAbstractSocket::UnconnectedState ||
        !window.statusBar()->currentMessage().contains("same TLS host, port and account")) return false;
    open("fixture", true);
    if (!waitFor(app, [&] { return draft->isEnabled() &&
        window.statusBar()->currentMessage().contains("attachment resumed in #original"); })) return false;
    if (!exchange("WHOIS Reader", " 330 Witness Reader fixture ")) return false;
    if (!ModerationFixture::replayRow(window,redactedId,false)) {
        std::cerr<<"A confirmed redaction did not survive the real attachment reconnect\n";
        return false;
    }
    QPushButton* send = nullptr;
    for (auto* button : window.findChildren<QPushButton*>())
        if (button->text() == "Send") send = button;
    if (!send) return false;
    traffic.clear();
    draft->setPlainText("resumed text");
    if (!waitFor(app, [&] {
        send->click();
        return draft->toPlainText().isEmpty();
    })) return false;
    if (!waitFor(app, [&] { return traffic.contains("PRIVMSG #original :resumed text"); })) return false;
    visitor.write("REGISTER secondfixture * local-attachment-password\r\n");
    if (!waitFor(app,[&]{return visitorTraffic.contains("REGISTER SUCCESS secondfixture");})) return false;
    if (!ModerationFixture::freshAccount(app,cacheDirectory.path(),tlsPort,"fixture","#original",redactedId,false) ||
        !ModerationFixture::freshAccount(app,cacheDirectory.path(),tlsPort,"fixture","#distinctroom",redactedId,true) ||
        !ModerationFixture::freshAccount(app,cacheDirectory.path(),tlsPort,"secondfixture","#original",redactedId,true)) return false;
    QFile broken(cacheDirectory.filePath("onyx-redactions-v1.bin"));
    if (!broken.open(QIODevice::WriteOnly | QIODevice::Truncate) || broken.write("incomplete")!=10) return false;
    broken.close();
    return ModerationFixture::freshAccount(app,cacheDirectory.path(),tlsPort,"fixture","#original",redactedId,false,true);
}

static bool liveOnyxDevice(QApplication& app,quint16 port) {
    const auto account=qgetenv("COMIC_CHAT_DEVICE_TEST_ACCOUNT");
    const auto password=qgetenv("COMIC_CHAT_DEVICE_TEST_PASSWORD");
    if(account.isEmpty() || password.isEmpty()) return false;
    QString firstId, firstFingerprint;
    for (int pass=0; pass<2; ++pass) {
        ChatWindow window; window.show();
        QTimer::singleShot(0,&window,[&]{
            auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if(!dialog)return;
            dialog->findChild<QLineEdit*>("ircServer")->setText("127.0.0.1");
            dialog->findChild<QSpinBox*>("ircPort")->setValue(port);
            dialog->findChild<QLineEdit*>("ircNickname")->setText("ComicVault"+QString::number(pass));
            dialog->findChild<QLineEdit*>("ircChannel")->setText("#device");
            dialog->findChild<QCheckBox*>("ircOnyx")->setChecked(true);
            auto* mechanisms=dialog->findChild<QComboBox*>("ircAuth");
            mechanisms->setCurrentIndex(mechanisms->findData("PLAIN"));
            dialog->findChild<QLineEdit*>("ircAccount")->setText(QString::fromUtf8(account));
            dialog->findChild<QLineEdit*>("ircSecret")->setText(QString::fromUtf8(password));
            dialog->accept();
        });
        auto action=[&](QString name){for(auto* a:window.findChildren<QAction*>())if(a->text()==name){a->trigger();return;}};
        action("Connect");
        auto* input=window.findChild<QTextEdit*>("ircComposer");
        if(!waitFor(app,[&]{return input->isEnabled();}))return false;
        action("Verify Onyx devices");
        auto* dialog=window.findChild<QDialog*>("onyxDeviceReview");
        if(!dialog || !dialog->isVisible())return false;
        auto* status=dialog->findChild<QLabel*>("localDeviceStatus");
        auto confirm=[&](const char* button){
            QTimer::singleShot(0,dialog,[&]{auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget());if(box)box->button(QMessageBox::Yes)->click();});
            dialog->findChild<QPushButton*>(button)->click();
        };
        if(!pass)confirm("enrollLocalDevice");
        else dialog->findChild<QPushButton*>("inspectLocalDevice")->click();
        const auto prefix=pass?"Stored locally.":"Enrolled.";
        if(!waitFor(app,[&]{return status->text().startsWith(prefix);})){
            std::cerr<<"Device enrollment/inspect status "<<status->text().toStdString()<<'\n';return false;
        }
        const auto parts=status->text().split(' ');
        const auto id=parts[pass?3:2].section('\n',0,0), fingerprint=parts.last();
        if(!id.startsWith("ogc1-") || fingerprint.size()!=64)return false;
        if(!pass){firstId=id;firstFingerprint=fingerprint;}
        else {
            if(id!=firstId || fingerprint!=firstFingerprint)return false;
            dialog->findChild<QLineEdit*>("deviceAccount")->setText(QString::fromUtf8(account));
            dialog->findChild<QPushButton*>("lookupDevices")->click();
            auto* verify=dialog->findChild<QPushButton*>("verifyDevice");
            if(!waitFor(app,[&]{return verify->isEnabled();}))return false;
            dialog->findChild<QLineEdit*>("deviceFingerprint")->setText(firstFingerprint);verify->click();
            if(!dialog->findChild<QLabel*>("deviceReviewStatus")->text().contains("verified for this connection"))return false;
            confirm("retireLocalDevice");
            if(!waitFor(app,[&]{return status->text().startsWith("Device removed");})){
                std::cerr<<"Device retirement status "<<status->text().toStdString()<<'\n';return false;
            }
            dialog->findChild<QPushButton*>("inspectLocalDevice")->click();
            if(!waitFor(app,[&]{return status->text().contains("no device in the local");}))return false;
        }
        window.close();
        if(!waitFor(app,[&]{return !window.isVisible();}))return false;
    }
    puts("Qt Onyx device enrollment, reconnect, stable signing fingerprint, verification and confirmed retirement passed");
    return true;
}

#include "live_group_window.h"

static bool workAreaTransition(QApplication &app) {
    ChatWindow window;
    window.show();
    app.processEvents();
    window.resize(700, 650);
    auto *screen = window.screen();
    if (!screen) return false;
    const QRect small(0, 0, 853, 533);
    screen->availableGeometryChanged(small);
    const QSize compact = window.size();
    if (compact.width() != 700 || window.frameGeometry().height() > small.height()) return false;
    window.resize(700, 569);
    app.processEvents();
    if (window.size() != compact) return false;
    screen->availableGeometryChanged(QRect(0, 0, 1280, 800));
    return window.size() == compact;
}

int main(int argc, char **argv) {
#ifdef Q_OS_WIN
    if (qEnvironmentVariable("QT_QPA_PLATFORM")=="offscreen" && qEnvironmentVariableIsEmpty("QT_QPA_FONTDIR"))
        qputenv("QT_QPA_FONTDIR",qgetenv("WINDIR")+"/Fonts");
#endif
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    // Settings go to a folder of the test's own. Flood protection is off so the
    // flows run at full speed with a chatty test server; floodFlow turns it on.
    QTemporaryDir settingsFolder;
    if (!settingsFolder.isValid()) return 92;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsFolder.path());
    QSettings().setValue("chat/flood", "enabled=0 pace=0");
    // Every window starts the scripts in this folder: none but the test's own.
    QTemporaryDir scriptFolder;
    if (!scriptFolder.isValid()) return 90;
    qputenv("COMIC_CHAT_SCRIPTS_DIR", scriptFolder.path().toUtf8());
    if (!ModerationFixture::cacheFiles()) {std::cerr<<"Moderation storage isolation or retention failed\n";return 78;}
    const auto args = app.arguments();
    if(args.size()==3 && args[1]=="--live-onyx-group")return liveOnyxGroup(app,args[2].toUShort())?0:72;
    if (args.size()==3 && args[1]=="--live-onyx-device") return liveOnyxDevice(app,args[2].toUShort()) ? 0 : 71;
    if (args.size() == 4 && args[1] == "--live-onyx-attachment")
        return liveOnyxAttachment(app, args[2].toUShort(), args[3].toUShort()) ? 0 : 70;
    if (!workAreaTransition(app)) {std::cerr << "Window exceeded its new work area or changed size on expansion\n"; return 79;}
    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, 0)) return 1;
    QByteArray received;
    QTcpSocket *peer = nullptr;
    QObject::connect(&server, &QTcpServer::newConnection, &app, [&] {
        peer = server.nextPendingConnection();
        QObject::connect(peer, &QTcpSocket::readyRead, &app, [&] { received += peer->readAll(); });
    });

    ChatWindow window;
    window.show();
    QAction *connectAction = nullptr;
    for (auto *action : window.findChildren<QAction *>())
        if (action->text() == "Connect") connectAction = action;
    if (!connectAction) return 2;
    bool dialogConfigured = false;
    QTimer::singleShot(0, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog) return;
        auto *host = dialog->findChild<QLineEdit *>("ircServer");
        auto *port = dialog->findChild<QSpinBox *>("ircPort");
        auto *nick = dialog->findChild<QLineEdit *>("ircNickname");
        auto *channel = dialog->findChild<QLineEdit *>("ircChannel");
        auto *tls = dialog->findChild<QCheckBox *>("ircTls");
        if (!host || !port || !nick || !channel || !tls) { dialog->reject(); return; }
        host->setText("127.0.0.1");
        port->setValue(server.serverPort());
        nick->setText("Guest");
        channel->setText("#test");
        tls->setChecked(false);
        dialogConfigured = true;
        dialog->accept();
    });
    connectAction->trigger();
    if (!dialogConfigured || !waitFor(app, [&] {
            return peer && received.contains("USER Guest 0 * :Comic Chat: Reinked\r\n") &&
                received.contains("NICK Guest\r\n") && received.contains("CAP LS 302\r\n");
        })) {
        std::cerr << "Connect/register did not send CAP, NICK, and USER\n";
        return 3;
    }

    peer->write(":test CAP Guest LS :batch draft/chathistory echo-message labeled-response message-tags server-time\r\n");
    if (!waitFor(app, [&] { return received.contains("CAP REQ :batch draft/chathistory echo-message labeled-response message-tags server-time\r\n"); })) {
        std::cerr << "CAP LS did not trigger the expected request\n";
        return 4;
    }
    peer->write(":test CAP Guest ACK :batch draft/chathistory echo-message labeled-response message-tags server-time\r\n");
    if (!waitFor(app, [&] { return received.contains("CAP END\r\n"); })) {
        std::cerr << "CAP ACK did not finish negotiation\n";
        return 5;
    }

    peer->write(":test 001 Guest :welcome\r\n");
    if (!waitFor(app, [&] { return received.contains("JOIN #test\r\n"); })) {
        std::cerr << "Registration did not trigger JOIN\n";
        return 6;
    }
    auto *canvas = dynamic_cast<ComicCanvas *>(window.findChild<QWidget *>("transcriptCanvas"));
    auto *composer = window.findChild<QTextEdit *>("ircComposer");
    if (!canvas || !composer) return 7;
    peer->write(":Guest!u@localhost JOIN #test\r\n");
    if (!waitFor(app, [&] { return received.contains("@label=cc1 CHATHISTORY LATEST #test * 50\r\n"); })) {
        std::cerr << "Own JOIN did not request labeled channel history\n";
        return 8;
    }
    peer->write("@label=cc1 :test BATCH +r labeled-response\r\n"
                "@batch=r :test BATCH +h chathistory #test\r\n"
                "@batch=h;time=2026-12-03T10:00:00.000Z;msgid=one :old!u@h PRIVMSG #test :\002older\002 :-)\r\n"
                "@batch=h;time=2026-12-03T10:00:00.000Z;msgid=one :old!u@h PRIVMSG #test :duplicate\r\n"
                "@batch=h :Guest!u@h JOIN #wrong\r\n"
                "@batch=r :test BATCH -h\r\n"
                ":test BATCH -r\r\n");
    if (!waitFor(app, [&] { return canvas->messageCount() == 1; })) {
        std::cerr << "History batch did not add exactly one deduplicated target-channel message\n";
        return 9;
    }
    if (canvas->poseAt(0) != "happy" || canvas->messageAt(0).text!="older :-)" ||
        canvas->messageAt(0).formats.size()!=1 || canvas->messageAt(0).formats.front().format.fontWeight()!=QFont::Bold) return 30;
    peer->write(":test 353 Guest = #test :@Guest +Buck Zoe\r\n:Buck!u@h NICK :Bolo\r\n:Zoe!u@h QUIT :bye\r\n");
    if (!waitFor(app,[&] {return canvas->castNames(5)==QStringList({"Guest","old","Bolo","Zoe"});})) return 43;
    QTemporaryDir pdfDirectory;
    const auto pdfPath=pdfDirectory.filePath("transcript.pdf");
    QAction* pdfAction=nullptr;
    for (auto* a:window.findChildren<QAction*>()) if (a->text()=="Save comic as PDF") pdfAction=a;
    if (!pdfDirectory.isValid() || !pdfAction) return 44;
    QTimer::singleShot(0,[&] {
        auto* dialog=qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        dialog->selectFile(pdfPath);
        static_cast<QDialog*>(dialog)->accept();
    });
    pdfAction->trigger();
    QFile saved(pdfPath);
    if (!saved.open(QIODevice::ReadOnly) || saved.read(4)!="%PDF") return 45;
    QAction* fontAction=nullptr;
    for (auto* a:window.findChildren<QAction*>()) if (a->text()=="Comic font") fontAction=a;
    if (!fontAction) return 46;
    QTimer::singleShot(0,[&] {
        auto* dialog=qobject_cast<QFontDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        auto selected=canvas->font();
        selected.setPointSize(13);
        dialog->setCurrentFont(selected);
        dialog->accept();
    });
    fontAction->trigger();
    if (canvas->font().pointSize()!=13) {
        std::cerr<<"Comic font chooser applied "<<canvas->font().toString().toStdString()<<'\n';
        return 47;
    }
#ifdef COMIC_CHAT_PRINT_DIALOG
    QPrinter printer(QPrinter::HighResolution);
    printer.setOutputFormat(QPrinter::PdfFormat);
    printer.setOutputFileName(pdfDirectory.filePath("printer.pdf"));
    if (canvas->printDocument(printer)<1) return 48;
    QFile printJob(printer.outputFileName());
    if (!printJob.open(QIODevice::ReadOnly) || printJob.read(4)!="%PDF") return 49;
#endif
    QAction *older = nullptr;
    for (auto *action : window.findChildren<QAction *>())
        if (action->text() == "Load older messages") older = action;
    if (!older || !older->isEnabled()) return 19;
    older->trigger();
    if (!waitFor(app, [&] { return received.contains("@label=cc2 CHATHISTORY BEFORE #test msgid=one 50\r\n"); })) {
        std::cerr << "Older history did not use the first message ID\n";
        return 20;
    }
    // Onyx attaches the request label to the history batch opening directly.
    peer->write("@label=cc2 :test BATCH +old chathistory #test\r\n:test BATCH -old\r\n");
    peer->write("PING :nonce\r\n:friend!u@h PRIVMSG #test :hello from server\r\n");
    if (!waitFor(app, [&] {
            return received.contains("PONG :nonce\r\n") && canvas->messageCount() == 2 && composer->isEnabled();
        })) {
        std::cerr << "PING or live incoming PRIVMSG handling failed\n";
        return 10;
    }
    if (older->isEnabled()) { std::cerr << "An empty history page did not disable pagination\n"; return 21; }

    composer->setPlainText("hello server");
    for (auto *button : window.findChildren<QPushButton *>())
        if (button->text() == "Send") button->click();
    // In comic view every line carries its pose, as in the original client.
    const QRegularExpression posed(QStringLiteral("PRIVMSG #test :(\\(#G[^)]*\\) ?hello server)\r\n"));
    if (!waitFor(app, [&] { return posed.match(QString::fromUtf8(received)).hasMatch(); })) {
        std::cerr << "Outgoing PRIVMSG was not sent with its pose\n";
        return 11;
    }
    const QByteArray sentLine = posed.match(QString::fromUtf8(received)).captured(1).toUtf8();
    if (canvas->messageCount() != 2) {
        std::cerr << "echo-message capability caused a duplicate optimistic message\n";
        return 12;
    }
    peer->write("@time=2026-12-03T12:34:56.000Z :Guest!u@localhost PRIVMSG #test :" + sentLine + "\r\n");
    if (!waitFor(app, [&] { return canvas->messageCount() == 3; })) {
        std::cerr << "Server echo was not displayed\n";
        return 13;
    }
    if (canvas->poseAt(1) != "wave" || canvas->poseAt(2) != "wave") return 31;
    peer->write(":artist!u@h PRIVMSG #test :# Appears as Bolo.https://example.invalid/unused.avb\r\n"
                ":artist!u@h DATA #test CCUDI1 :#G20:E31:RM3Tfriend\r\n"
                ":artist!u@h PRIVMSG #other :wrong target\r\n"
                ":artist!u@h PRIVMSG #test :wondering\r\n"
                ":artist!u@h PRIVMSG #test :\001ACTION opens the door\001\r\n"
                ":artist!u@h PRIVMSG #test :(#G10:E21:RM1) <Chr>\r\n");
    if (!waitFor(app,[&]{return canvas->messageCount()==6;})) return 35;
    const auto& authored=canvas->messageAt(3);
    const auto& action=canvas->messageAt(4);
    const auto& reaction=canvas->messageAt(5);
    if (!authored.display || authored.mode!=classic_wire::Mode::think || authored.actor.face!=3 ||
        authored.actor.body!=2 || authored.display->addressees!="friend" || authored.text!="wondering" ||
        action.display || action.mode!=classic_wire::Mode::action || action.text!="artist opens the door" ||
        !reaction.reaction || reaction.actor.face!=2 || reaction.actor.body!=1) return 36;
    composer->setPlainText("/me waves");
    for (auto *button:window.findChildren<QPushButton*>()) if(button->text()=="Send") button->click();
    if (!waitFor(app,[&]{return received.contains("PRIVMSG #test :\001ACTION waves\001\r\n");})) return 37;
    auto* poseAction=static_cast<QAction*>(nullptr);
    for (auto* action:window.findChildren<QAction*>()) if (action->text()=="Send pose") poseAction=action;
    if (!poseAction)return 38;
    auto choose=[&](int kind, QString selection="bolo") {
        QTimer::singleShot(0,[kind,selection]{
            auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if(!dialog) return;
            dialog->findChild<QComboBox*>("poseCharacter")->setCurrentText(selection);
            dialog->findChild<QComboBox*>("poseExpression")->setCurrentIndex(3);
            dialog->findChild<QComboBox*>("poseGesture")->setCurrentIndex(2);
            dialog->findChild<QComboBox*>("poseMode")->setCurrentIndex(kind);
            dialog->findChild<QLineEdit*>("poseWords")->setText(selection=="bolo" ? "pondering" : "alternate wording");
            dialog->accept();
        });
        poseAction->trigger();
    };
    choose(0);
    if (!waitFor(app,[&]{return received.contains("PRIVMSG #test :# Appears as bolo\r\n") && received.contains("RM1) <Chr>\r\n");}))return 39;
    // Earlier lines carry poses too, so find the pose-only panel itself.
    const auto reactionEnd=received.indexOf(") <Chr>");
    const auto reactionStart=reactionEnd<0?-1:received.lastIndexOf("PRIVMSG #test :(#G",reactionEnd);
    if(reactionStart<0 || reactionEnd<0)return 40;
    const auto reactionWire=received.mid(reactionStart+16,reactionEnd-reactionStart-16);
    const auto written=classic_wire::display(reactionWire.toStdString());
    if(!written || !written->requested || written->gesture.index!=2 || written->expression.index!=3)return 41;
    choose(2);
    if(!waitFor(app,[&]{return received.contains("RM3) pondering\r\n");}) ||
       received.count("PRIVMSG #test :# Appears as bolo\r\n")!=1)return 42;
    composer->setPlainText("pondering");
    auto poseDraft=composer->textCursor();
    poseDraft.select(QTextCursor::Document);
    QTextCharFormat italic;
    italic.setFontItalic(true);
    poseDraft.mergeCharFormat(italic);
    choose(2);
    if (!waitFor(app,[&]{return received.contains("RM3) \035pondering\r\n");})) return 55;
    composer->setCurrentCharFormat(QTextCharFormat{});
    const auto alternateStart=received.size();
    choose(2,"bolo (Art Pack 1)");
    if (!waitFor(app,[&]{return received.mid(alternateStart).contains(") alternate wording\r\n");})) return 57;
    const auto alternate=received.mid(alternateStart).trimmed();
    if (!alternate.startsWith("PRIVMSG #test :(#") || alternate.contains("artpack1") || alternate.contains("Appears as")) return 58;
    const auto priorCount=canvas->messageCount();
    peer->write(":Guest!id@host "+alternate+"\r\n:friend!u@h PRIVMSG #test :# Appears as bolo\r\n:friend!u@h "+alternate+"\r\n");
    if (!waitFor(app,[&]{return canvas->messageCount()==priorCount+2;})) return 59;
    if (canvas->messageAt(priorCount).actor.pack!=canvas->artwork().avatarPack("artpack1/bolo") ||
        canvas->messageAt(priorCount+1).actor.pack!=canvas->artwork().avatarPack("bolo")) return 60;
    const int beforeLink=int(canvas->messageCount());
    peer->write(":friend!u@h PRIVMSG #test :Read \026https://example.org/ComicCase\026.\r\n");
    if (!waitFor(app,[&]{return canvas->messageCount()==beforeLink+1;})) return 50;
    const auto& link=canvas->messageAt(beforeLink).formats;
    if (link.size()!=1 || link.front().format.anchorHref()!="https://example.org/ComicCase" ||
        !link.front().format.fontItalic()) return 51;
    {
        // View > Plain Text: the same room, as a formatted transcript.
        auto* text=dynamic_cast<TextTranscript*>(window.findChild<QWidget*>("textTranscript"));
        auto* stack=window.findChild<QStackedWidget*>();
        QAction *plain=nullptr,*comic=nullptr,*save=nullptr;
        for (auto* a:window.findChildren<QAction*>()) {
            if (a->text()=="Plain text") plain=a;
            if (a->text()=="Comic strip") comic=a;
            if (a->text()=="Save comic as PDF") save=a;
        }
        if (!text || !stack || !plain || !comic || !save) return 80;
        plain->trigger();
        if (stack->currentWidget()!=text || !plain->isChecked() || save->text()!="Save transcript as PDF") return 81;
        peer->write(":friend!u@h TOPIC #test :\002Lighthouse\002 night\r\n:Dock!u@h JOIN #test\r\n:Dock!u@h PART #test :later\r\n");
        if (!waitFor(app,[&]{return text->plainText().contains("Dock (u@h) has left #test (later)");})) return 82;
        text->setTimestamps(false);
        const auto transcript=text->plainText();
        // Columns: a right-aligned nick (or event mark), then the message.
        auto column=[](const QString& nick,const QString& body) {
            return QString(15-nick.size(),' ')+nick+"  "+body;
        };
        const QStringList expected={"Now chatting in #test",column("old","older :-)"),"Buck is now known as Bolo",
            "Zoe (u@h) Quit (bye)",column("friend","hello from server"),column("@Guest","hello server"),
            column("artist","wondering"),column("*","artist opens the door"),
            column("friend","Read https://example.org/ComicCase."),
            column("--","friend changes topic to 'Lighthouse night'"),
            column("\u2192","Dock (u@h) has joined #test"),column("\u2190","Dock (u@h) has left #test (later)")};
        for (const auto& line:expected) if (!transcript.contains(line)) {
            std::cerr<<"Text view lacks: "<<line.toStdString()<<"\n"<<transcript.toStdString()<<'\n';
            return 83;
        }
        if (transcript.contains("<Chr>") || transcript.indexOf("older :-)")>transcript.indexOf("Bolo")) return 84;
        bool anchored=false,bold=false;
        for (auto block=text->document()->begin();block.isValid();block=block.next())
            for (auto it=block.begin();!it.atEnd();++it) {
                const auto f=it.fragment();
                if (f.charFormat().isAnchor() && f.charFormat().anchorHref()=="https://example.org/ComicCase") anchored=true;
                if (f.text()=="Lighthouse" && f.charFormat().fontWeight()>=QFont::Bold) bold=true;
            }
        if (!anchored || !bold) return 85;
        text->setSearch("door");
        if (text->matchCount()!=1 || !text->find(false)) return 86;
        text->setTimestamps(true);
        if (!QRegularExpression(R"(\d\d:\d\d +friend  hello from server)").match(text->plainText()).hasMatch()) return 87;
        const auto savedText=pdfDirectory.filePath("transcript.txt");
        QFile written(savedText);
        if (!text->save(savedText) || !written.open(QIODevice::ReadOnly) || !written.readAll().contains("* artist opens the door")) return 88;
        // Plain text is a regular IRC client: no pose goes with your words,
        // and the character controls are put away.
        auto* wheel=window.findChild<QWidget*>("emotionWheel");
        const auto plainStart=received.size();
        composer->setPlainText("just words");
        for (auto* button:window.findChildren<QPushButton*>())
            if (button->text()=="Send") button->click();
        if (!waitFor(app,[&]{return received.mid(plainStart).contains("just words\r\n");})) return 90;
        if (!received.mid(plainStart).contains("PRIVMSG #test :just words\r\n") ||
            received.mid(plainStart).contains("Appears as") || (wheel && wheel->isVisible()) ||
            !QSettings().value("textMode").toBool()) return 91;
        // Every theme, the classic one with <nick> brackets.
        auto* themes=window.findChild<QMenu*>("textThemeMenu");
        if (!themes || themes->actions().size()<int(std::size(comic_native::kTextThemes))+1) return 92;
        for (auto* choice:themes->actions()) {
            if (choice->isSeparator()) continue;
            choice->trigger();
            if (choice->data().toString()=="classic" && !text->plainText().contains("<friend> hello from server")) return 93;
        }
        for (auto* choice:themes->actions())
            if (choice->data().toString()=="auto") choice->trigger();
        // The lag shows once the server answers our PING.
        const auto ping=received.indexOf("PING :cc-lag-");
        auto* lag=window.findChild<QLabel*>("serverLag");
        if (ping<0 || !lag) return 94;
        const auto token=received.mid(ping+6).split('\r').front();
        peer->write(":test PONG test :"+token+"\r\n");
        if (!waitFor(app,[&]{return lag->text().startsWith("Lag ") && lag->text().endsWith(" ms");})) return 95;
        comic->trigger();
        if (stack->currentWidget()==text || save->text()!="Save comic as PDF") return 89;
    }
    composer->setPlainText("Styled chat");
    auto cursor=composer->textCursor();
    cursor.setPosition(0);
    cursor.setPosition(6,QTextCursor::KeepAnchor);
    composer->setTextCursor(cursor);
    for (auto* a:window.findChildren<QAction*>())
        if (a->text()=="Italic" || a->text()=="Red") a->trigger();
    const int wireOffset=int(received.size());
    for (auto *button:window.findChildren<QPushButton*>())
        if (button->text()=="Send") button->click();
    if (!waitFor(app,[&]{return received.mid(wireOffset).contains("chat\r\n");})) return 52;
    auto sent=received.mid(wireOffset);
    const auto marker=sent.indexOf("PRIVMSG #test :");
    if (marker<0) return 53;
    QString displayText=QString::fromUtf8(sent.mid(marker+15).split('\r').front());
    displayText.remove(QRegularExpression(R"(^\(#G[^)]*\) )"));  // the pose comic view adds
    const auto effects=comic_text::parse(displayText);
    if (displayText!="Styled chat" || effects.isEmpty() || effects.front().length!=6 ||
        !effects.front().format.fontItalic() || effects.front().format.foreground().color()!=Qt::red) return 54;
    // Hold the event loop between filling the established socket's write
    // buffer and submitting the next IRC message, simulating a stalled peer.
    auto dmText = [&] {
        auto* log = dynamic_cast<TextTranscript*>(window.findChild<QWidget*>("query:friend"));
        return log ? log->plainText() : QString{};
    };
    auto say = [&](const QString& words) {
        composer->setPlainText(words);
        for (auto* button : window.findChildren<QPushButton*>())
            if (button->text() == "Send") button->click();
    };
    say("/msg Friend echo test");
    if (!waitFor(app, [&] { return received.contains("PRIVMSG Friend :echo test\r\n"); }) || !dmText().isEmpty()) return 71;
    peer->write("@msgid=dm1 :Guest!u@h PRIVMSG Friend :echo test\r\n"
                "@msgid=dm1 :Guest!u@h PRIVMSG Friend :echo test\r\n"
                ":test CAP Guest DEL :echo-message\r\nPING :dm-cap-sync\r\n");
    if (!waitFor(app, [&] { return received.contains("PONG :dm-cap-sync"); }) || dmText().count("echo test") != 1) return 72;
    say("/msg Friend without echo");
    if (!waitFor(app, [&] { return received.contains("PRIVMSG Friend :without echo\r\n"); }) ||
        !dmText().contains("without echo")) return 73;
    {
        // A private message opens a query without taking you out of the room;
        // in the query, the composer speaks to that person.
        auto* tabs = window.findChild<QTabBar*>("roomTabs");
        if (!tabs) return 96;
        const int before = tabs->currentIndex();
        peer->write(":Mate!u@h PRIVMSG Guest :psst\r\n:Mate!u@h PRIVMSG Guest :\001ACTION waves\001\r\n");
        auto mate = [&] {
            auto* log = dynamic_cast<TextTranscript*>(window.findChild<QWidget*>("query:mate"));
            return log ? log->plainText() : QString{};
        };
        if (!waitFor(app, [&] { return mate().contains("Mate waves"); }) || !mate().contains("psst") ||
            tabs->currentIndex() != before) return 97;
        say("/query Mate");
        if (tabs->tabText(tabs->currentIndex()) != "Mate") return 98;
        say("hello there");
        if (!waitFor(app, [&] { return received.contains("PRIVMSG Mate :hello there\r\n"); })) return 99;
        say("/me nods");
        if (!waitFor(app, [&] { return received.contains("PRIVMSG Mate :\001ACTION nods\001\r\n"); })) return 100;
        say("/ctcp Mate ping");
        if (!waitFor(app, [&] { return received.contains("PRIVMSG Mate :\001PING "); })) return 101;
        say("/close");
        if (window.findChild<QWidget*>("query:mate") && mate().contains("psst")) {
            QApplication::processEvents();
            for (int i = 0; i < tabs->count(); ++i)
                if (tabs->tabText(i) == "Mate") return 102;
        }
        tabs->setCurrentIndex(before);
    }

    auto *busyClient = window.findChild<QTcpSocket *>();
    if (!busyClient || busyClient->write(QByteArray(256 * 1024, 'x')) != 256 * 1024) return 27;
    composer->setPlainText("queue boundary");
    for (auto *button : window.findChildren<QPushButton *>())
        if (button->text() == "Send") button->click();
    if (busyClient->state() != QAbstractSocket::UnconnectedState ||
        !window.statusBar()->currentMessage().contains("queue limit")) return 28;

    QTcpServer plaintextOnly;
    if (!plaintextOnly.listen(QHostAddress::LocalHost, 0)) return 14;
    QByteArray tlsAttempt;
    QTcpSocket *plaintextPeer = nullptr;
    QObject::connect(&plaintextOnly, &QTcpServer::newConnection, &app, [&] {
        plaintextPeer = plaintextOnly.nextPendingConnection();
        QObject::connect(plaintextPeer, &QTcpSocket::readyRead, &app, [&] {
            tlsAttempt += plaintextPeer->readAll();
            plaintextPeer->write(":server NOTICE * :plaintext only\r\n");
        });
    });
    ChatWindow tlsWindow;
    tlsWindow.show();
    QAction *tlsConnectAction = nullptr;
    for (auto *action : tlsWindow.findChildren<QAction *>())
        if (action->text() == "Connect") tlsConnectAction = action;
    if (!tlsConnectAction) return 15;
    bool stall = false;
    bool tlsDialogConfigured = false;
    auto configureGuest = [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog) return;
        auto *host = dialog->findChild<QLineEdit *>("ircServer");
        auto *port = dialog->findChild<QSpinBox *>("ircPort");
        auto *nick = dialog->findChild<QLineEdit *>("ircNickname");
        auto *channel = dialog->findChild<QLineEdit *>("ircChannel");
        auto *tls = dialog->findChild<QCheckBox *>("ircTls");
        if (!host || !port || !nick || !channel || !tls) { dialog->reject(); return; }
        host->setText("127.0.0.1");
        port->setValue(plaintextOnly.serverPort());
        nick->setText("TlsGuest");
        channel->setText("#test");
        tls->setChecked(true);
        tlsDialogConfigured = true;
        dialog->accept();
    };
    QTimer::singleShot(0, configureGuest);
    tlsConnectAction->trigger();
    if (!tlsDialogConfigured || !waitFor(app, [&] {
            const QString status = tlsWindow.statusBar()->currentMessage();
            return plaintextPeer && (status.contains("error", Qt::CaseInsensitive) ||
                                     status.contains("failed", Qt::CaseInsensitive) ||
                                     status.contains("disconnected", Qt::CaseInsensitive));
        })) {
        std::cerr << "TLS attempt against plaintext server did not fail cleanly; peer=" << (plaintextPeer != nullptr)
                  << " status=" << tlsWindow.statusBar()->currentMessage().toStdString()
                  << " bytes=" << tlsAttempt.size() << '\n';
        return 16;
    }
    if (tlsAttempt.contains("NICK TlsGuest") || tlsAttempt.contains("USER TlsGuest")) {
        std::cerr << "Client sent IRC registration before TLS completed\n";
        return 17;
    }
    QObject::disconnect(&plaintextOnly, nullptr, &app, nullptr);
    QObject::connect(&plaintextOnly, &QTcpServer::newConnection, &app, [&] {
        plaintextPeer = plaintextOnly.nextPendingConnection();
        stall = true;
    });
    QTimer::singleShot(0, configureGuest);
    tlsConnectAction->trigger();
    if (!waitFor(app, [&] { return stall && plaintextPeer->bytesAvailable() > 0; })) return 29;
    auto *deadline = tlsWindow.findChild<QTimer *>("armorHandshakeDeadline");
    if (!deadline || !deadline->isActive()) return 30;
    deadline->start(1);
    if (!waitFor(app, [&] { return tlsWindow.statusBar()->currentMessage().contains("handshake timed out"); })) return 31;

    if (!accountFlow(app, "PLAIN", false, false)) { std::cerr << "Untrusted certificate test failed\n"; return 22; }
    if (!pinnedCertificateFlow(app)) { std::cerr << "Pinned server certificate test failed" << std::endl; return 34; }
    if (!clientCertificateFlow(app)) { std::cerr << "Client certificate and unverified TLS test failed" << std::endl; return 33; }
    QTemporaryFile testCa;
    if (!testCa.open() || testCa.write(tls_fixture::ca) <= 0 || !testCa.flush()) return 26;
    testCa.close();
    qputenv("COMIC_CHAT_CA_FILE", testCa.fileName().toUtf8());
    if (!onyxRoomFlow(app)) { std::cerr << "Onyx room policy TLS test failed\n"; return 56; }
    if (!accountFlow(app, "PLAIN", true, true)) { std::cerr << "TLS SASL password test failed\n"; return 23; }
    if (!accountFlow(app, "SESSION-TOKEN", true, true)) { std::cerr << "TLS SASL session token test failed\n"; return 24; }
    if (!accountFlow(app, "PLAIN", true, false)) { std::cerr << "Rejected SASL login test failed\n"; return 25; }
    if (!scramFlow(app, false)) { std::cerr << "SCRAM-SHA-256 login test failed" << std::endl; return 35; }
    if (!scramFlow(app, true)) { std::cerr << "Onyx two-factor login test failed" << std::endl; return 36; }
    if (!dialogFlow(app, scriptFolder.path())) { std::cerr << "Flood and script dialog test failed" << std::endl; return 94; }
    if (!floodFlow(app)) { std::cerr << "Flood protection test failed" << std::endl; return 93; }
    if (!roomToolsFlow(app)) { std::cerr << "Room tools test failed" << std::endl; return 89; }
    if (!multipleRoomsFlow(app)) { std::cerr << "Multiple rooms test failed" << std::endl; return 74; }
    if (!backdropProfileFlow(app)) { std::cerr << "Backdrop and profile test failed" << std::endl; return 95; }
    if (!scriptFlow(app, scriptFolder.path())) { std::cerr << "Script test failed" << std::endl; return 91; }
    if (!messagingFlow(app)) { std::cerr << "Typing, reply, reaction and edit test failed" << std::endl; return 81; }
    std::cout << "Qt IRC, TLS certificate verification and SASL account flows passed\n";
    return 0;
}
