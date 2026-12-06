// SPDX-License-Identifier: AGPL-3.0-or-later
// Pipe-based test driver for two independent native processes and a real daemon.
#include "../onyx_group.h"
#include "../onyx_backup.h"
#include <QTemporaryDir>
#include "../onyx_directory.h"
#include <iostream>
namespace {
int runPeer(const QByteArray &account) {
    using namespace onyx;
    Device device(account);
    if (!device.valid())
        return 1;
    Room room(device, "fixture-network", "#group", "ascii");
    QTemporaryDir backups; QString latestBackup;
    QList<Peer> peers;
    DirectoryReview review;
    auto reply = [](const QByteArray &s) { std::cout << s.constData() << '\n' << std::flush; };
    const auto &me = device.identity();
    reply("DEVICE " + me.account + ' ' + me.id + ' ' + canonicalBase64(me.record) + ' ' + fingerprint(me));
    std::string line;
    while (std::getline(std::cin, line)) {
        const auto fields = QByteArray::fromStdString(line).trimmed().split(' ');
        if (fields.value(0) == "DIRECTORY_BEGIN" && fields.size() == 3) {
            reply(review.begin(fields[2], fields[1].toStdString()) ? "OK" : "REJECT");
        } else if (fields.value(0) == "DIRECTORY_NOTICE" && fields.size() > 3) {
            const auto lineText = fields.mid(2).join(' ');
            const auto parsed = ircv3::parse(lineText.toStdString());
            reply(parsed && review.receive(*parsed, fields[1].toStdString()) ? "OK" : "REJECT");
        } else if (fields.value(0) == "PIN" && fields.size() == 3) {
            const auto &rows = review.devices();
            auto p = std::find_if(rows.begin(), rows.end(), [&](const Peer &v) { return v.id == fields[1]; });
            if (p == rows.end() || !review.pin(*p, fields[2])) {
                reply("REJECT");
                continue;
            }
            if (!peers.contains(*p))
                peers.push_back(*p);
            reply("OK");
        } else if (fields.value(0) == "TRUST" && fields.size() == 5) {
            const auto peer = directoryPeer(fields[1], fields[2], fields[3]);
            if (!peer || fingerprint(*peer) != fields[4]) {
                reply("REJECT");
                continue;
            }
            if (!peers.contains(*peer))
                peers.push_back(*peer);
            reply("OK");
        } else if (fields.value(0) == "CONFIGURE" && fields.size() == 2) {
            auto p =
                std::find_if(peers.begin(), peers.end(), [&](const Peer &x) { return x.id == fields[1]; });
            reply(p != peers.end() && room.configure(peers, *p) ? "OK" : "REJECT");
        } else if (fields == QList<QByteArray>{"BACKUP"}) { reply(latestBackup.toUtf8());
        } else if(fields.size()==6 && fields[0]=="ARCHIVE_OPEN"){
            const auto path=QString::fromUtf8(QByteArray::fromBase64(fields[2],QByteArray::Base64UrlEncoding));
            const auto proof=room.historyProof(fields[1].toUInt());
            const auto key=proof?RecoveredEpoch::read(path,fields[3],*proof):nullptr;
            const auto clear=key?room.openHistory(*key,fields[4]+' '+fields[5]):QByteArray{};
            if(!clear.isEmpty()&&!room.openHistory(*key,fields[4]+' '+fields[5]).isEmpty())return 3;
            reply(clear.isEmpty()?QByteArray("REJECT"):clear.toHex());
        } else if (fields == QList<QByteArray>{"HASH"}) {
            reply(room.acceptedHashHex());
        } else if (fields.size() == 4 && fields[0] == "CHECKPOINT") {
            reply(room.approveCheckpoint(fields[1].toUInt(), fields[2], fields[3]) ? "OK" : "REJECT");
        } else if (fields == QList<QByteArray>{"GENESIS"}) {
            reply(room.authorizeGenesis() ? "OK" : "REJECT");
        } else if (fields == QList<QByteArray>{"ROTATE"}) {
            const auto recovery=Backup::prepare("local backup fixture passphrase",backups.path());
            const auto rotation=recovery?room.rotate(*recovery):std::nullopt;
            if(recovery) latestBackup=recovery->storedFile();
            if (!rotation) {
                reply("REJECT");
                continue;
            }
            reply(QByteArray::number(rotation->controls.size()));
            for (const auto &c : rotation->controls)
                reply(c.wire());
        } else if (fields.size() >= 6 && fields[0] == "RECEIVE" && fields[2] == "E2EEGROUP") {
            const bool welcome = fields[4] == "welcome";
            if (fields.size() != (welcome ? 9 : 7) || !fields.last().startsWith(':')) {
                reply("REJECT");
                continue;
            }
            Control c{fields[3],
                      fields[4],
                      fields[5],
                      welcome ? fields[6] : QByteArray{},
                      welcome ? fields[7] : QByteArray{},
                      fields.last().mid(1)};
            reply(room.receive(c, fields[1]) ? (room.ready() ? "READY" : "HELD") : "REJECT");
        } else if (fields.size() == 2 && fields[0] == "SEAL") {
            const auto encoded = room.seal(QByteArray::fromHex(fields[1]));
            reply(encoded.isEmpty() ? QByteArray("REJECT") : encoded);
        } else if (fields.size() == 3 && fields[0] == "OPEN") {
            const auto plain = room.open(fields[1] + ' ' + fields[2]);
            reply(plain.isEmpty() ? QByteArray("REJECT") : plain.toHex());
        } else if (fields[0] == "QUIT")
            break;
        else
            reply("REJECT");
    }
    return 0;
}
} // namespace
