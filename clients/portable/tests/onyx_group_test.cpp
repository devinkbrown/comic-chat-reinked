// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../onyx_group.h"
#include "../onyx_directory.h"
#include "../onyx_members.h"
#include <cstdio>

#define VERIFY(expr)                                                                                         \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            std::fprintf(stderr, "check failed at %d: %s\n", __LINE__, #expr);                               \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)
#include "onyx_group_peer.h"
int main(int argc, char **argv) {
    if (argc == 3 && QByteArrayView(argv[1]) == "--peer")
        return runPeer(argv[2]);
    using namespace onyx;
    QTemporaryDir backups;
    auto rotate=[&](Room& room){const auto backup=Backup::prepare("local backup fixture passphrase",backups.path());
        return backup ? room.rotate(*backup) : std::nullopt;};
    const QByteArray kat = "T0REMQENdVB1TggApdI37vWCYDV2a5s-WhWGipQKsomVh4jjsARrF9Hy4SxCR_"
                           "i85uVjpEDydwN9gS3rM6D0oTlF2JjClk_jQuL-Gn-bjufrSnwPnhYrzjNXazFezsu2QGg3v1H1";
    const QByteArray id = "ogc1-MPEyCFzdqv8BZ2wUbf_uKD";
    VERIFY(directoryPeer("Alice", id, kat));
    VERIFY(!directoryPeer("alice", id, kat + '='));
    VERIFY(directoryPeer("alice", id.toLower(), kat)->id == id);
    VERIFY(fingerprint(*directoryPeer("alice", id, kat)) ==
           "790901b82a89fe505b5f98e2b7bf28e3a74f9a40f1a561c9d353f85f61cc36a2");
    {
        DirectoryReview review;
        auto notice = [&](std::string source, std::string body) {
            return review.receive({{}, source, "NOTICE", {"Guest", std::move(body)}}, "Guest");
        };
        const auto row = "E2EEKEY DEVICE account=alice id=" + id.toLower().toStdString() +
                         " alg=onyx-ogc1-v1 key=" + kat.toStdString();
        const auto peer = *directoryPeer("alice", id, kat);
        VERIFY(review.begin("alice", "server") && !review.begin("alice", "server"));
        VERIFY(!notice("server!user@example", row) && !review.pin(peer, fingerprint(peer)));
        VERIFY(notice("server", row) && !review.pin(peer, fingerprint(peer)));
        VERIFY(notice("server", "E2EEKEY END account=alice devices=1") &&
               !review.pin(peer, QByteArray(64, '0')));
        VERIFY(review.pin(peer, fingerprint(peer)) && review.trusted(peer));
        VERIFY(review.begin("alice", "server") && !review.trusted(peer));
        VERIFY(notice("server", row) && notice("server", row) &&
               review.state() == DirectoryReview::State::failed);
        VERIFY(!review.trusted(peer));
        VERIFY(review.begin("alice", "server") && notice("server", "E2EEKEY END account=bob devices=0") &&
               review.state() == DirectoryReview::State::failed);
        VERIFY(review.begin("alice", "server") && notice("server", row));
        review.timeout();
        VERIFY(!review.pin(peer, fingerprint(peer)));
    }
    // Node/OpenSSL HKDF, Ed25519 and prime256v1 independently derive this
    // public vector. Preserve the vault-v1 identity across future upgrades.
    std::array<quint8, 32> testRoot{}, testScope{};
    for (size_t i = 0; i < testRoot.size(); ++i) {
        testRoot[i] = quint8(i + 1);
        testScope[i] = quint8(32 - i);
    }
    Device restored("alice", testRoot, testScope);
    VERIFY(restored.valid() && restored.identity().id == "ogc1-7kGxC82JBo6GOpl1J3w42O");
    VERIFY(fingerprint(restored.identity()) ==
           "d2806888dad9fcddc510f6537042b6065a8121bc7454d6941eaa3bc1a9268606");
    // RFC1459 membership folds brackets/caret, while Unicode lowercasing is
    // reserved for the cryptographic transcript. U+0130 expands to i + U+0307.
    Room unicode(restored, "unicode-net", QByteArray::fromHex("23c4b05b5e"), "rfc1459");
    VERIFY(unicode.configure({restored.identity()}, restored.identity()) && unicode.authorizeGenesis());
    const auto unicodeRotation = rotate(unicode);
    VERIFY(unicodeRotation && unicodeRotation->controls.first().room == QByteArray::fromHex("23c4b07b7e"));
    const auto signedWire =
        QByteArray::fromBase64(unicodeRotation->controls.first().payload, QByteArray::Base64UrlEncoding);
    VERIFY(signedWire.mid(99, 32).toHex() ==
           "f968bbe2f8c24ebb015ba18eee27e9850cb1ff3008f17c1e4b2fada5d68453f0");
    QByteArray transcript("ONYX-GROUP-CONTROL-v2");
    transcript.append(char(0));
    auto shortField = [](const QByteArray &f) { return char(f.size()) + f; };
    const auto cryptoName = QByteArray::fromHex("2369cc877b7e");
    transcript += shortField("alice") + shortField(cryptoName) + char(3) +
                  shortField(restored.identity().id) + QByteArray(2, 0) + char(2) +
                  signedWire.mid(6, 6 + 151 + 32);
    auto bytes = [](const QByteArray &v) { return reinterpret_cast<const quint8 *>(v.constData()); };
    VERIFY(cc_ogc_verify(bytes(restored.identity().record), bytes(transcript), transcript.size(),
                         bytes(signedWire) + signedWire.size() - 64));
    {
        RoomMembership facts; facts.bind("localhost","Guest","alice");
        auto feed=[&](const QByteArray& wire){
            const auto m=ircv3::parse(wire.toStdString());
            if(m) facts.observe(*m);
        };
        feed(":localhost 005 Guest NETWORK=Onyx CASEMAPPING=ascii PREFIX=(YQqov)*!.@+ WHOX :support");
        VERIFY(facts.begin("#group").isEmpty());
        feed(":localhost 366 Guest #group :end");
        auto refresh=[&] {
            const auto requests=facts.begin("#group");
            return requests.size()==3?requests.last().split(',').last():QByteArray{};
        };
        auto token=refresh(); VERIFY(!token.isEmpty());
        feed(":localhost 324 Guest #group +nt");
        feed(":localhost 353 Guest = #group :!Guest bob");
        feed(":localhost 366 Guest #group :end");
        feed(":localhost 354 Guest "+token+" #group Guest H! alice");
        feed(":localhost 354 Guest 9999999 #group bob H@ mallory");
        feed(":localhost!fake@host 354 Guest "+token+" #group bob H@ mallory");
        feed(":localhost 354 Guest "+token+" #group bob H bob");
        feed(":localhost 315 Guest #group :end");
        VERIFY(facts.accounts()==QList<QByteArray>({"alice","bob"}) && facts.authorized("alice") && !facts.authorized("bob"));
        feed("@batch=split :bob!i@h QUIT :network split"); VERIFY(facts.state()==RoomMembership::State::invalid);
        token=refresh(); feed(":localhost 324 Guest #group +As"); VERIFY(facts.state()==RoomMembership::State::invalid);
        token=refresh(); feed(":localhost 353 Guest = #group :!Guest bob"); feed(":localhost 366 Guest #group :end");
        feed(":localhost 354 Guest "+token+" #group Guest H! alice"); feed(":localhost 315 Guest #group :end");
        feed(":localhost 324 Guest #group +nt"); VERIFY(facts.state()==RoomMembership::State::invalid);
    }
    Device a("alice"), b("bob"), c("carol"), fake("alice");
    VERIFY(a.valid() && b.valid() && c.valid() && fake.valid());
    const QList<Peer> all{a.identity(), b.identity(), c.identity()};
    Room author(a, "testnet", "#Room", "ascii"), bob(b, "testnet", "#room", "ascii"),
        carol(c, "testnet", "#room", "ascii");
    VERIFY(!author.ready() && author.seal("secret").isEmpty());
    VERIFY(!author.configure({a.identity(), a.identity()}, a.identity()));
    VERIFY(author.configure(all, a.identity()) && bob.configure(all, a.identity()) &&
           carol.configure(all, a.identity()));
    VERIFY(!rotate(bob) && !author.authorizeGenesis());
    VERIFY(author.configure({a.identity()}, a.identity()));
    VERIFY(!rotate(author) && author.authorizeGenesis());
    auto genesis = rotate(author);
    VERIFY(genesis && genesis->controls.size() == 2);
    VERIFY(author.receive(genesis->controls[0], "alice") && author.receive(genesis->controls[1], "alice"));
    Room forkAuthor(a, "testnet", "#room", "ascii"), delayed(a, "testnet", "#room", "ascii");
    for (auto *room : {&forkAuthor, &delayed}) {
        VERIFY(room->configure({a.identity()}, a.identity()));
        VERIFY(!room->receive(genesis->controls[0], "alice") &&
               !room->receive(genesis->controls[1], "alice") && !room->ready());
        VERIFY(room->approveCheckpoint(1, author.acceptedHashHex(), fingerprint(a.identity())));
        VERIFY(room->receive(genesis->controls[0], "alice") && room->receive(genesis->controls[1], "alice"));
    }
    VERIFY(forkAuthor.configure(all, a.identity()));
    const auto sibling = rotate(forkAuthor);
    VERIFY(sibling);
    VERIFY(author.configure(all, a.identity()));
    auto first = rotate(author);
    VERIFY(first && !author.ready() && first->controls.size() == 4);
    const auto commit = first->controls[0], welcomeA = first->controls[1], welcomeB = first->controls[2],
               welcomeC = first->controls[3];
    VERIFY(!bob.receive(commit, "alice") && !bob.receive(welcomeB, "alice") && !bob.ready());
    VERIFY(author.receive(commit, "alice") && !author.ready() && author.receive(welcomeA, "alice") &&
           author.ready());
    const auto checkpoint = author.acceptedHashHex();
    VERIFY(!bob.approveCheckpoint(2, checkpoint, fingerprint(fake.identity())));
    VERIFY(bob.approveCheckpoint(2, checkpoint, fingerprint(a.identity())) && !bob.ready());
    VERIFY(carol.approveCheckpoint(2, checkpoint, fingerprint(a.identity())) && !carol.ready());
    VERIFY(carol.receive(welcomeC, "alice") && !carol.ready());
    VERIFY(!bob.receive(commit, "mallory"));
    auto wrong = commit;
    wrong.room = "#other";
    VERIFY(!bob.receive(wrong, "alice"));
    wrong = commit;
    wrong.senderDevice = fake.identity().id;
    VERIFY(!bob.receive(wrong, "alice"));
    wrong = commit;
    wrong.payload[50] = wrong.payload[50] == 'A' ? 'B' : 'A';
    VERIFY(!bob.receive(wrong, "alice"));
    VERIFY(bob.receive(commit, "alice") && !bob.ready());
    VERIFY(!bob.receive(commit, "alice"));
    VERIFY(!bob.receive(welcomeC, "alice"));
    wrong = welcomeC;
    wrong.targetAccount = "bob";
    wrong.targetDevice = b.identity().id;
    VERIFY(!bob.receive(wrong, "alice"));
    VERIFY(bob.receive(welcomeB, "alice") && bob.ready());
    VERIFY(!carol.receive(welcomeC, "alice") && !carol.ready());
    VERIFY(!bob.receive(welcomeB, "alice"));
    VERIFY(carol.receive(commit, "alice") && carol.ready());
    const auto message = author.seal("confidential");
    VERIFY(message.startsWith("ONYXROOM1 ") && !message.contains("confidential"));
    wrong.payload = message;
    wrong.payload[29] = message[29] == 'A' ? 'B' : 'A';
    VERIFY(bob.open(wrong.payload).isEmpty() && bob.open(message + '=').isEmpty());
    VERIFY(bob.open(message) == "confidential" && bob.open(message).isEmpty());
    VERIFY(carol.open(message) == "confidential");
    const QByteArray limit(3031, 'x');
    VERIFY(bob.open(author.seal(limit)) == limit && author.seal(limit + 'x').isEmpty());
    const auto reply = bob.seal("response");
    VERIFY(author.open(reply) == "response");
    // Rebuild the roster on departure. The old key is wiped immediately.
    const QList<Peer> reduced{b.identity(), a.identity()};
    VERIFY(author.configure(reduced, a.identity()) && bob.configure(reduced, a.identity()));
    VERIFY(!bob.ready() && bob.open(reply).isEmpty() && !bob.receive(commit, "alice"));
    const auto second = rotate(author);
    VERIFY(second && second->controls.size() == 3);
    VERIFY(!carol.receive(second->controls[0], "alice") && !carol.ready() && carol.seal("old key").isEmpty());
    VERIFY(bob.receive(second->controls[0], "alice") && bob.receive(second->controls[2], "alice") &&
           author.receive(second->controls[0], "alice") && author.receive(second->controls[1], "alice"));
    VERIFY(bob.epoch() == 3 && bob.open(message).isEmpty());
    const auto history = author.historyProof(2);
    VERIFY(history && !author.historyProof(0) && !author.historyProof(3) && !author.historyProof(4));
    const auto path = backups.filePath(QString::fromLatin1(checkpoint) + ".ogbk");
    auto recovered = RecoveredEpoch::read(path, "local backup fixture passphrase", *history);
    VERIFY(recovered && author.openHistory(*recovered, message) == "confidential" &&
           author.openHistory(*recovered, message).isEmpty() && author.open(message).isEmpty());
    VERIFY(!RecoveredEpoch::read(path, "other disposable passphrase", *history));
    VERIFY(bob.openHistory(*recovered, reply).isEmpty());
    const auto newMessage = bob.seal("rotated");
    VERIFY(carol.open(newMessage).isEmpty() && author.open(newMessage) == "rotated");
    Room wrongNet(b, "different", "#room", "ascii"), wrongRoster(b, "testnet", "#room", "ascii");
    VERIFY(wrongNet.configure(all, a.identity()) && !wrongNet.receive(commit, "alice"));
    VERIFY(wrongRoster.configure(reduced, a.identity()) && !wrongRoster.receive(commit, "alice"));
    VERIFY(!delayed.receive(second->controls[0], "alice") && !delayed.ready());
    VERIFY(!delayed.configure({a.identity()}, a.identity()) && !rotate(delayed));
    VERIFY(!bob.receive(commit, "alice") && bob.ready());
    VERIFY(!bob.receive(sibling->controls[0], "alice") && !bob.ready());
    VERIFY(!bob.configure(reduced, a.identity()) && !rotate(bob));
    bob.revoke();
    VERIFY(!bob.ready() && bob.open(newMessage).isEmpty());
    VERIFY(!author.receive(sibling->controls[0], "alice") && !author.ready());
    VERIFY(!author.historyProof(2) && author.openHistory(*recovered, reply).isEmpty());
    puts("ODD1 KAT; signed three-device rotation, authorization, routing, welcome, message, replay, removal "
         "and revocation checks passed");
}
