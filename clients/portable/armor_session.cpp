// SPDX-License-Identifier: MIT
#include "armor_session.h"
#include <QDateTime>
#include <QFile>
#include <QHostAddress>
#include <QList>
#include <QUrl>
#include <vector>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <wincrypt.h>
#elif defined(Q_OS_MACOS)
#include <QSslCertificate>
#include <QSslConfiguration>
#endif

namespace {
cc_armor_bytes view(QByteArrayView data) {
    return {reinterpret_cast<const uint8_t *>(data.data()), size_t(data.size())};
}
QByteArray copy(cc_armor_bytes bytes) {
    return {reinterpret_cast<const char *>(bytes.data), qsizetype(bytes.size)};
}
QList<QByteArray> readPemRoots(const QString &fileName) {
    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 16 * 1024 * 1024) return {};
    const auto data = file.readAll();
    const QByteArray begin = "-----BEGIN CERTIFICATE-----";
    const QByteArray end = "-----END CERTIFICATE-----";
    QList<QByteArray> roots;
    qsizetype pos = 0;
    while ((pos = data.indexOf(begin, pos)) >= 0) {
        pos += begin.size();
        const auto last = data.indexOf(end, pos);
        if (last < 0) return {};
        auto encoded = data.mid(pos, last - pos);
        encoded.replace("\r", "").replace("\n", "");
        auto decoded = QByteArray::fromBase64Encoding(encoded, QByteArray::AbortOnBase64DecodingErrors);
        if (!decoded || decoded.decoded.isEmpty()) return {};
        roots.append(std::move(decoded.decoded));
        pos = last + end.size();
    }
    return roots;
}
QList<QByteArray> trustRoots(bool &systemWindows) {
    if (qEnvironmentVariableIsSet("COMIC_CHAT_CA_FILE"))
        return readPemRoots(qEnvironmentVariable("COMIC_CHAT_CA_FILE"));
#ifdef Q_OS_WIN
    systemWindows = true;
    QList<QByteArray> roots;
    HCERTSTORE store = CertOpenSystemStoreW(0, L"ROOT");
    if (!store) return {};
    PCCERT_CONTEXT cert = nullptr;
    while ((cert = CertEnumCertificatesInStore(store, cert))) {
        roots.append(QByteArray(reinterpret_cast<const char *>(cert->pbCertEncoded), cert->cbCertEncoded));
    }
    CertCloseStore(store, 0);
    return roots;
#else
    Q_UNUSED(systemWindows);
#ifdef Q_OS_MACOS
    // The roots the Keychain trusts, including ones the user or their
    // organization added; /etc/ssl/cert.pem below is the fallback.
    QList<QByteArray> keychain;
    for (const auto &cert : QSslConfiguration::systemCaCertificates())
        keychain.append(cert.toDer());
    if (!keychain.isEmpty()) return keychain;
#endif
    for (const auto *name : {"/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt",
                             "/etc/ssl/cert.pem", "/usr/local/share/certs/ca-root-nss.crt"}) {
        if (QFile::exists(QString::fromLatin1(name))) return readPemRoots(QString::fromLatin1(name));
    }
    return {};
#endif
}
}

void ArmorSession::reset() {
    cc_armor_destroy(client);
    client = nullptr;
    clientCertFp.clear();
}
QByteArray ArmorSession::peerFingerprint() const {
    uint8_t fingerprint[32];
    if (!client || cc_armor_peer_fingerprint(client, fingerprint) != 1) return {};
    return QByteArray(reinterpret_cast<const char *>(fingerprint), sizeof fingerprint);
}
QString ArmorSession::protection() const {
    uint16_t group = 0, suite = 0;
    if (!client || cc_armor_session_info(client, &group, &suite) != 1) return {};
    const char *text = cc_armor_describe(group, suite);
    return text ? QString::fromLatin1(text) : QStringLiteral("TLS 1.3");
}
bool ArmorSession::postQuantum() const {
    uint16_t group = 0, suite = 0;
    return client && cc_armor_session_info(client, &group, &suite) == 1 && cc_armor_group_is_post_quantum(group);
}
ArmorSession::Result ArmorSession::finish(const char *error, const cc_armor_output &out) {
    if (error) {
        reset();
        return {.error = QString::fromLatin1(error)};
    }
    return {copy(out.wire), copy(out.plain), {}, out.ready != 0, out.peer_closed != 0};
}
ArmorSession::Result ArmorSession::start(const QString &host, const Options &options) {
    reset();
    bool systemWindows = false;
    const auto roots = trustRoots(systemWindows);
    if (roots.isEmpty()) return {.error = QStringLiteral("No trusted CA certificates available")};
    std::vector<cc_armor_bytes> anchors;
    anchors.reserve(roots.size());
    for (const auto &root : roots) anchors.push_back(view(root));
    QHostAddress address;
    QByteArray name;
    if (address.setAddress(host)) {
        address.setScopeId({});
        name = address.toString().toLatin1();
    } else {
        name = QUrl::toAce(host);
        if (name.endsWith('.')) name.chop(1);
    }
    cc_armor_output out{};
    auto error = cc_armor_create(&client, view(name), anchors.data(), anchors.size(),
                                 QDateTime::currentSecsSinceEpoch(), systemWindows);
    uint8_t fingerprint[32];
    if (!error && !options.identityPem.isEmpty()) {
        error = cc_armor_set_client_identity(client, view(options.identityPem), fingerprint);
        if (!error) clientCertFp = QByteArray(reinterpret_cast<const char *>(fingerprint), sizeof fingerprint);
    }
    if (!error && options.allowUnverified) error = cc_armor_allow_unverified(client);
    if (!error) error = cc_armor_start(client, &out);
    return finish(error, out);
}
ArmorSession::Result ArmorSession::receive(QByteArrayView ciphertext) {
    cc_armor_output out{};
    auto error = client ? cc_armor_receive(client, view(ciphertext), &out) : "Session is closed";
    return finish(error, out);
}
ArmorSession::Result ArmorSession::send(QByteArrayView plaintext) {
    cc_armor_output out{};
    auto error = client ? cc_armor_send(client, view(plaintext), &out) : "Session is closed";
    return finish(error, out);
}
ArmorSession::Result ArmorSession::close() {
    cc_armor_output out{};
    auto error = client ? cc_armor_close(client, &out) : "Session is closed";
    return finish(error, out);
}
