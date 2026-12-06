// SPDX-License-Identifier: MIT
#pragma once

#include "../../armortls/armor_tls.h"
#include <QByteArray>
#include <QString>

class ArmorSession final {
public:
    struct Result {
        QByteArray wire;
        QByteArray plain;
        QString error;
        bool ready = false;
        bool peerClosed = false;
    };
    ArmorSession() = default;
    ArmorSession(const ArmorSession &) = delete;
    ArmorSession &operator=(const ArmorSession &) = delete;
    ~ArmorSession() { reset(); }
    void reset();
    struct Options {
        /// PEM holding one certificate and its unencrypted private key; empty for none.
        QByteArray identityPem;
        /// SECURITY: accept any server certificate. The caller must treat the
        /// connection as unverified and identify the server by peerFingerprint().
        bool allowUnverified = false;
    };
    Result start(const QString &host, const Options &options);
    Result start(const QString &host) { return start(host, Options{}); }
    /// SHA-256 of the client certificate set by start(), or empty.
    QByteArray clientFingerprint() const { return clientCertFp; }
    /// SHA-256 of the server's leaf certificate once received, or empty.
    QByteArray peerFingerprint() const;
    /// "TLS 1.3, X25519MLKEM768 (post-quantum), AES-256-GCM" once negotiated.
    QString protection() const;
    /// True when the key exchange resists a future quantum computer.
    bool postQuantum() const;
    Result receive(QByteArrayView ciphertext);
    Result send(QByteArrayView plaintext);
    Result close();
private:
    Result finish(const char *error, const cc_armor_output &out);
    cc_armor_client *client = nullptr;
    QByteArray clientCertFp;
};
