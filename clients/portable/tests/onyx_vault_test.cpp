// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../onyx_vault.h"
#include <QCoreApplication>
#include <QProcess>
#include <QUuid>
#include <cstdio>

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() >= 4 && args[1] == "--child") {
        const auto mode = args[2];
        const auto id = args.value(4).toLatin1();
        const onyx::VaultScope scope{args[3].toLatin1(), 6697, "vault-test.invalid", "fixture"};
        auto op = mode == "enroll"                               ? onyx::VaultIntent::enroll
                  : (mode == "retire" || mode == "stage-retire") ? onyx::VaultIntent::retire
                                                                 : onyx::VaultIntent::inspect;
        const auto lease = onyx::DeviceLease::acquire(scope, op, id);
        using S = onyx::VaultStatus;
        if (lease->status() == S::unavailable) {
            puts("UNAVAILABLE");
            return 0;
        }
        if (lease->status() == S::missing) {
            puts("MISSING");
            return 0;
        }
        if (lease->status() == S::damaged) {
            puts("INVALID");
            return 0;
        }
        if (lease->status() == S::retiring) {
            puts("RETIRING");
            return 0;
        }
        if (lease->status() != S::ready || !lease->device())
            return 1;
        if (onyx::DeviceLease::acquire(scope, onyx::VaultIntent::inspect)->status() != S::locked)
            return 2;
        if (mode == "retire") {
            if (lease->finishRetirement(id + "x") || !lease->finishRetirement(id))
                return 3;
            puts("RETIRED");
            return 0;
        }
        if (mode == "inspect" && lease->finishRetirement(id))
            return 4;
        const auto peer = lease->device()->identity();
        puts((peer.id + ' ' + onyx::fingerprint(peer)).constData());
        return 0;
    }
    const auto host = "vault-" + QUuid::createUuid().toString(QUuid::WithoutBraces) + ".invalid";
    auto child = [&](QString mode, QString id = {}) {
        QProcess p;
        p.start(app.applicationFilePath(), {"--child", mode, host, id});
        if (!p.waitForFinished(25000) || p.exitCode() != 0)
            return QByteArray("FAILED");
        return p.readAllStandardOutput().trimmed();
    };
    const auto missing = child("inspect");
    if (missing == "UNAVAILABLE") {
        puts("OS credential store unavailable; no local keys were generated");
        return args.contains("--require-vault") ? 1 : 77;
    }
    if (missing != "MISSING")
        return 5;
    const auto initial = child("enroll");
    if (!initial.startsWith("ogc1-"))
        return 6;
    const auto id = QString::fromLatin1(initial.split(' ').first());
    const bool preserved = child("inspect") == initial && child("enroll") == initial &&
                           child("stage-retire", "wrong-id") == "INVALID" && child("inspect") == initial;
    const bool staged = child("stage-retire", id) == initial && child("inspect") == "RETIRING" &&
                        child("enroll") == "RETIRING";
    const bool retired = child("retire", id) == "RETIRED" && child("inspect") == "MISSING";
    if (!preserved || !staged || !retired)
        return 7;
    puts("Operating system credential store: restart recovery, same key, exclusive lease, ID-bound "
         "retirement, interrupted retirement and confirmed erasure passed");
    return 0;
}
