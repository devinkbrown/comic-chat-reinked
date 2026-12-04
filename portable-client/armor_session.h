// SPDX-License-Identifier: MIT
#pragma once

#include "../armortls/armor_tls.h"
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
    Result start(const QString &host);
    Result receive(QByteArrayView ciphertext);
    Result send(QByteArrayView plaintext);
    Result close();
private:
    Result finish(const char *error, const cc_armor_output &out);
    cc_armor_client *client = nullptr;
};
