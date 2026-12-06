// SPDX-License-Identifier: AGPL-3.0-or-later
#include "onyx_group.h"
#include "onyx_backup.h"
#include <QCryptographicHash>
#include <QtEndian>
#include <algorithm>
#include <limits>

namespace onyx {
namespace {
const quint8 *ptr(QByteArrayView v) { return reinterpret_cast<const quint8 *>(v.data()); }
quint8 *writable(QByteArray &v) { return reinterpret_cast<quint8 *>(v.data()); }
void wipe(QByteArray &v) {
    volatile char *p = v.data();
    for (qsizetype i = 0; i < v.size(); ++i)
        p[i] = 0;
    v.clear();
}
struct Sensitive {
    QByteArray bytes;
    explicit Sensitive(qsizetype size) : bytes(size, 0) {}
    ~Sensitive() { wipe(bytes); }
};
template <typename T> QByteArray big(T value) {
    const auto be = qToBigEndian(value);
    return QByteArray(reinterpret_cast<const char *>(&be), sizeof(T));
}
QByteArray domain(const char *s) { return QByteArray(s) + char(0); }
QByteArray field(const QByteArray &s) { return big(quint16(s.size())) + s; }
QByteArray shortField(const QByteArray &s) { return char(s.size()) + s; }
QByteArray hash(QByteArrayView v) { return QCryptographicHash::hash(v, QCryptographicHash::Sha256); }
bool validAccount(const QByteArray &s) {
    return s.size() >= 1 && s.size() <= 64 && std::all_of(s.begin(), s.end(), [](char c) {
               return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || QByteArrayView("_.@-").contains(c);
           });
}
bool validRoom(const QByteArray &s) {
    return s.size() >= 2 && s.size() <= 128 && (s[0] == '#' || s[0] == '&') &&
           std::all_of(s.begin() + 1, s.end(),
                       [](unsigned char c) { return c > 32 && c != 127 && c != ',' && c != ':'; });
}
QByteArray canonicalRoom(QByteArray value, QByteArrayView mapping) {
    const auto unicode = QString::fromUtf8(value);
    if (unicode.toUtf8() != value)
        return {};
    value = value.toLower(); // IRC CASEMAPPING folds ASCII letters only.
    if (mapping == "rfc1459" || mapping == "strict-rfc1459") {
        value.replace('[', '{');
        value.replace(']', '}');
        value.replace(char(92), '|');
        if (mapping == "rfc1459")
            value.replace('^', '~');
    }
    return value;
}
QByteArray fromBase64(QByteArrayView s, qsizetype limit) {
    if (s.isEmpty() || s.size() > limit)
        return {};
    auto raw = QByteArray::fromBase64(s.toByteArray(), QByteArray::Base64UrlEncoding |
                                                           QByteArray::AbortOnBase64DecodingErrors);
    return canonicalBase64(raw) == s ? raw : QByteArray{};
}
QByteArray cryptoRoom(const QByteArray &canonical) { return QString::fromUtf8(canonical).toLower().toUtf8(); }
QByteArray transcript(const Control &c, const Peer &author, quint32 epoch, QByteArrayView body) {
    const char kind = c.kind == "welcome" ? 2 : 3;
    return domain("ONYX-GROUP-CONTROL-v2") + shortField(author.account) + shortField(cryptoRoom(c.room)) +
           kind + shortField(c.senderDevice) + shortField(c.targetAccount) + shortField(c.targetDevice) +
           char(2) + big(epoch) + big(quint16(body.size())) + body.toByteArray() + author.record.mid(5, 32);
}
QByteArray commitHash(const Control &c, const Peer &author, QByteArrayView body) {
    const auto context = domain("ONYX-GROUP-COMMIT-v1") + field(cryptoRoom(c.room)) + field(author.account) +
                         field(author.id) + body.sliced(7, 16).toByteArray() +
                         body.sliced(55, 32).toByteArray();
    return hash(domain("ONYX-GROUP-COMMIT-HASH-v1") + context + body.toByteArray());
}
QByteArray keyCommitment(const QByteArray &room, quint32 epoch, QByteArrayView id, QByteArrayView members,
                         QByteArrayView key) {
    QCryptographicHash h(QCryptographicHash::Sha256);
    h.addData(domain("ONYX-OGCMT2-EPOCH-KEY-v1"));
    h.addData(cryptoRoom(room));
    h.addData(big(quint64(epoch)));
    h.addData(id);
    h.addData(members);
    h.addData(key);
    return h.result();
}
QByteArray welcomeContext(const Control &c, const Peer &author, quint32 epoch, QByteArrayView id) {
    return domain("ONYX-GROUP-WELCOME-CONTEXT-v1") + field(cryptoRoom(c.room)) + field(author.account) +
           field(author.id) + field(c.targetAccount) + field(c.targetDevice) + big(quint64(epoch)) +
           id.toByteArray();
}
QByteArray roomAad(const QByteArray &room, quint32 epoch) {
    return "ONYXROOM1|" + cryptoRoom(room) + '|' + QByteArray::number(epoch);
}
} // namespace

QByteArray canonicalBase64(QByteArrayView bytes) {
    return bytes.toByteArray().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}
std::optional<Peer> directoryPeer(QByteArray account, QByteArray id, QByteArray publicRecord) {
    account = account.toLower();
    QByteArray expected(27, 0);
    const auto record = fromBase64(publicRecord, 136);
    if (!validAccount(account) || record.size() != 102 ||
        !cc_ogc_device_id(ptr(record), writable(expected)) || id.toLower() != expected.toLower())
        return std::nullopt;
    return Peer{account, expected, record};
}
QByteArray fingerprint(const Peer &peer) {
    return peer.record.size() == 102 ? hash(QByteArrayView(peer.record).sliced(5, 32)).toHex() : QByteArray{};
}
Device::Device(QByteArray account) : Device(std::move(account), nullptr, nullptr) {}
Device::Device(QByteArray account, const std::array<quint8, 32> &root, const std::array<quint8, 32> &scope)
    : Device(std::move(account), root.data(), scope.data()) {}
Device::Device(QByteArray account, const quint8 *root, const quint8 *scope) {
    self.account = account.toLower();
    if (!validAccount(self.account))
        return;
    self.record.resize(102);
    self.id.resize(27);
    handle = root ? cc_ogc_device_restore(root, scope, writable(self.record))
                  : cc_ogc_device_new(writable(self.record));
    if (handle && !cc_ogc_device_id(ptr(self.record), writable(self.id))) {
        cc_ogc_device_free(handle);
        handle = nullptr;
    }
}
Device::~Device() { cc_ogc_device_free(handle); }

QByteArray Control::wire() const {
    const auto target = kind == "welcome" ? ' ' + targetAccount + ' ' + targetDevice : QByteArray{};
    return "E2EEGROUP " + room + ' ' + kind + ' ' + senderDevice + target + " :" + payload;
}
Room::Room(const Device &d, QByteArray net, QByteArray name, QByteArray mapping)
    : local(d), network(std::move(net)), room(canonicalRoom(std::move(name), mapping)),
      scheme(std::move(mapping)) {}
Room::~Room() { revoke(); }
void Room::revoke() {
    pendingSignature.clear();
    genesisAuthorized = false;
    checkpointEpoch = 0;
    checkpointHash.clear();
    wipe(epochKey);
    authored.clear();
    earlyWelcome.reset();
    pending.clear();
    received.clear();
    roster.clear();
    authority = {};
}
void Room::quarantine() {
    revoke();
    forked = true;
}
bool Room::configure(QList<Peer> members, const Peer &authorizedSigner) {
    revoke();
    if (forked || !local.valid() || network.isEmpty() || network.size() > 256 || !validRoom(room) ||
        !validRoom(cryptoRoom(room)) ||
        (scheme != "ascii" && scheme != "rfc1459" && scheme != "strict-rfc1459") || members.isEmpty() ||
        members.size() > 256 || !members.contains(local.identity()) || !members.contains(authorizedSigner))
        return false;
    std::sort(members.begin(), members.end(), [](const Peer &a, const Peer &b) {
        return a.account == b.account ? a.id < b.id : a.account < b.account;
    });
    QSet<QByteArray> ids;
    for (const auto &member : members) {
        if (directoryPeer(member.account, member.id, canonicalBase64(member.record)) != member ||
            !validAccount(member.account) || ids.contains(member.id))
            return false;
        ids.insert(member.id);
    }
    roster = std::move(members);
    authority = authorizedSigner;
    return true;
}
QByteArray Room::digest(const QByteArray &parentHash) const {
    QByteArray material = domain("ONYX-GROUP-MEMBERSHIP-v1") + field(network) + field(room) + field(scheme) +
                          parentHash + big(quint16(roster.size()));
    for (const auto &m : roster)
        material += field(m.account) + field(m.id) + hash(QByteArrayView(m.record).sliced(5, 32)) +
                    hash(QByteArrayView(m.record).sliced(37));
    return hash(material);
}
QByteArray Room::sign(const Control &c, quint32 epoch, QByteArrayView body) const {
    const auto input = transcript(c, local.identity(), epoch, body);
    QByteArray sig(64, 0);
    if (!cc_ogc_sign(local.handle, ptr(input), input.size(), writable(sig)))
        return {};
    return canonicalBase64(QByteArray("OGC1") + char(2) + char(c.kind == "welcome" ? 2 : 3) + big(epoch) +
                           big(quint16(body.size())) + body.toByteArray() +
                           local.identity().record.mid(5, 32) + sig);
}
QByteArray Room::verify(const Control &c, quint32 epoch, const Peer &signer) const {
    const auto wire = fromBase64(c.payload, 4096);
    if (wire.size() < 109 || !wire.startsWith("OGC1") || wire[4] != 2 ||
        wire[5] != (c.kind == "welcome" ? 2 : 3) || qFromBigEndian<quint32>(wire.constData() + 6) != epoch)
        return {};
    const auto n = qFromBigEndian<quint16>(wire.constData() + 10);
    if (n < 1 || n > 2048 || wire.size() != 108 + n || wire.mid(12 + n, 32) != signer.record.mid(5, 32))
        return {};
    const auto body = wire.mid(12, n), input = transcript(c, signer, epoch, body);
    return cc_ogc_verify(ptr(signer.record), ptr(input), input.size(), ptr(wire) + 44 + n) ? body
                                                                                           : QByteArray{};
}
void Room::install(quint32 epoch, const QByteArray &body, QByteArray key) {
    Control c{room, "commit", authority.id, {}, {}, {}};
    headHash = commitHash(c, authority, body);
    headEpoch = epoch;
    checkpointEpoch = 0;
    checkpointHash.clear();
    receipts.append({epoch, authority, body.mid(23, 32), headHash,body,pendingSignature});
    pendingSignature.clear();
    if (receipts.size() > 128)
        receipts.removeFirst();
    authored.clear();
    earlyWelcome.reset();
    wipe(epochKey);
    epochKey = std::move(key);
    pending.clear();
    received.clear();
}
bool Room::authorizeGenesis() {
    if (headEpoch || checkpointEpoch || roster.size() != 1 || authority != local.identity() ||
        !authored.isEmpty())
        return false;
    genesisAuthorized = true;
    return true;
}
bool Room::approveCheckpoint(quint32 epoch, const QByteArray &commitHashHex,
                             const QByteArray &operatorFingerprint) {
    const auto binary = QByteArray::fromHex(commitHashHex);
    if (headEpoch || forked || checkpointEpoch || roster.isEmpty() || epoch < 1 || !pending.isEmpty() ||
        !authored.isEmpty() || binary.size() != 32 || binary.toHex() != commitHashHex ||
        binary == QByteArray(32, 0) || operatorFingerprint != fingerprint(authority))
        return false;
    checkpointEpoch = epoch;
    checkpointHash = binary;
    return true;
}
std::optional<Rotation> Room::rotate(Backup& recovery) {
    if (!headEpoch && !genesisAuthorized)
        return std::nullopt;
    if (authority != local.identity() || roster.isEmpty() ||
        headEpoch == std::numeric_limits<quint32>::max() || !pending.isEmpty() || !authored.isEmpty())
        return std::nullopt;
    const quint32 next = headEpoch + 1;
    Sensitive key(32);
    QByteArray id(32, 0);
    if (!cc_ogc_random(writable(key.bytes), 32) || !cc_ogc_random(writable(id), 32) ||
        key.bytes == QByteArray(32, 0) || id == QByteArray(32, 0))
        return std::nullopt;
    const auto members = digest(headHash);
    const QByteArray body = QByteArray("OGCMT2") + char(1) + big(quint64(headEpoch)) + big(quint64(next)) +
                            headHash + id + members + keyCommitment(room, next, id, members, key.bytes);
    Control commit{room, "commit", authority.id, {}, {}, {}};
    commit.payload = sign(commit, next, body);
    if (commit.payload.isEmpty())
        return std::nullopt;
    Rotation rotation{{commit}};
    Sensitive packet(109);
    const auto header = QByteArray("OGWP1") + big(quint64(next)) + id + members;
    std::copy(header.begin(), header.end(), packet.bytes.begin());
    std::copy(key.bytes.begin(), key.bytes.end(), packet.bytes.begin() + 77);
    for (const auto &recipient : roster) {
        Control welcome{room, "welcome", authority.id, recipient.account, recipient.id, {}};
        const auto context = welcomeContext(welcome, authority, next, id);
        QByteArray wrapped(207, 0);
        std::copy_n("OGW1", 4, wrapped.begin());
        wrapped[4] = 1;
        auto out = writable(wrapped);
        if (!cc_ogc_wrap(ptr(recipient.record), ptr(context), context.size(), ptr(packet.bytes), out + 5,
                         out + 70, out + 82, out + 191))
            return std::nullopt;
        welcome.payload = sign(welcome, next, wrapped);
        if (welcome.payload.isEmpty())
            return std::nullopt;
        rotation.controls.append(std::move(welcome));
    }
    const auto newHead=commitHash(commit,authority,body);
    if(!recovery.store(network,authority.account,authority.id,room,next,newHead,members,key.bytes))return std::nullopt;
    genesisAuthorized = false;
    wipe(epochKey);
    authored = body;
    return rotation;
}
bool Room::receive(const Control &receivedControl, QByteArrayView authenticatedSender) {
    Control c = receivedControl;
    c.room = canonicalRoom(c.room, scheme);
    if (roster.isEmpty() || c.room != room)
        return false;
    if (c.kind == "commit" && c.targetAccount.isEmpty() && c.targetDevice.isEmpty() && headEpoch > 0) {
        const auto raw = fromBase64(c.payload, 4096);
        if (raw.size() < 12)
            return false;
        const auto number = qFromBigEndian<quint32>(raw.constData() + 6);
        if (number > headEpoch && number - headEpoch > 1 && c.senderDevice == authority.id &&
            authenticatedSender == authority.account) {
            const auto future = verify(c, number, authority);
            if (future.size() == 151 && future.startsWith(QByteArray("OGCMT2") + char(1)) &&
                qFromBigEndian<quint64>(future.constData() + 7) == number - 1 &&
                qFromBigEndian<quint64>(future.constData() + 15) == number &&
                future.mid(23, 32) != QByteArray(32, 0) && future.mid(55, 32) != QByteArray(32, 0) &&
                future.mid(87, 32) != QByteArray(32, 0) && future.mid(119, 32) != QByteArray(32, 0))
                quarantine();
            return false;
        }
        if (number <= headEpoch) {
            const auto accepted = std::find_if(receipts.begin(), receipts.end(),
                                               [&](const Receipt &r) { return r.epoch == number; });
            if (accepted == receipts.end() || accepted->signer.id != c.senderDevice ||
                accepted->signer.account != authenticatedSender)
                return false;
            const auto sibling = verify(c, number, accepted->signer);
            if (sibling.size() == 151 && sibling.startsWith(QByteArray("OGCMT2") + char(1)) &&
                qFromBigEndian<quint64>(sibling.constData() + 7) == number - 1 &&
                qFromBigEndian<quint64>(sibling.constData() + 15) == number &&
                sibling.mid(23, 32) == accepted->parent &&
                commitHash(c, accepted->signer, sibling) != accepted->hash)
                quarantine();
            return false;
        }
    }
    if (c.senderDevice != authority.id || authenticatedSender != authority.account ||
        (!headEpoch && authored.isEmpty() && !checkpointEpoch))
        return false;
    if (headEpoch == std::numeric_limits<quint32>::max())
        return false;
    const quint32 next = checkpointEpoch ? checkpointEpoch : headEpoch + 1;
    if (c.kind == "commit" && c.targetAccount.isEmpty() && c.targetDevice.isEmpty()) {
        const auto body = verify(c, next, authority);
        if (body.size() != 151 || !body.startsWith("OGCMT2") || body[6] != 1 ||
            qFromBigEndian<quint64>(body.constData() + 7) != next - 1 ||
            qFromBigEndian<quint64>(body.constData() + 15) != next ||
            (checkpointEpoch ? (next == 1) != (body.mid(23, 32) == QByteArray(32, 0))
                             : body.mid(23, 32) != headHash) ||
            body.mid(55, 32) == QByteArray(32, 0) || body.mid(119, 32) == QByteArray(32, 0))
            return false;
        if (checkpointEpoch && commitHash(c, authority, body) != checkpointHash)
            return false;
        if (body.mid(87, 32) != digest(body.mid(23, 32))) {
            revoke();
            return false;
        }
        if (!authored.isEmpty() && body != authored) {
            quarantine();
            return false;
        }
        if (!pending.isEmpty()) {
            if (pending != body)
                quarantine();
            return false;
        }
        wipe(epochKey);
        pending = body;pendingSignature=c.payload;
        if (earlyWelcome) {
            auto welcome = std::move(*earlyWelcome);
            earlyWelcome.reset();
            receive(welcome, authenticatedSender);
        }
        return true;
    }
    if (c.kind != "welcome" || c.targetAccount != local.identity().account ||
        c.targetDevice != local.identity().id)
        return false;
    const auto body = verify(c, next, authority);
    if (body.size() != 207 || !body.startsWith("OGW1") || body[4] != 1)
        return false;
    if (pending.isEmpty()) {
        if (earlyWelcome) {
            if (earlyWelcome->payload != c.payload)
                quarantine();
            return false;
        }
        wipe(epochKey);
        earlyWelcome = c;
        return true;
    }
    const auto id = pending.mid(55, 32), members = pending.mid(87, 32);
    const auto context = welcomeContext(c, authority, next, id);
    Sensitive opened(109);
    const auto in = ptr(body);
    if (!cc_ogc_unwrap(local.handle, ptr(context), context.size(), in + 5, in + 70, in + 82, in + 191,
                       writable(opened.bytes)))
        return false;
    if (!opened.bytes.startsWith(QByteArray("OGWP1") + big(quint64(next)) + id + members))
        return false;
    const auto key = QByteArrayView(opened.bytes).sliced(77);
    if (key == QByteArray(32, 0) || keyCommitment(room, next, id, members, key) != pending.mid(119, 32))
        return false;
    install(next, pending, key.toByteArray());
    return true;
}
QByteArray Room::seal(QByteArrayView message) const {
    if (!ready() || message.isEmpty() || message.size() > 3031)
        return {};
    const auto aad = roomAad(room, headEpoch);
    QByteArray wire(33 + message.size(), 0);
    wire[0] = 1;
    qToBigEndian(headEpoch, wire.data() + 1);
    auto out = writable(wire);
    if (!cc_ogc_seal(ptr(epochKey), ptr(aad), aad.size(), ptr(message), message.size(), out + 5, out + 17,
                     out + 17 + message.size()))
        return {};
    return "ONYXROOM1 " + canonicalBase64(wire);
}
quint32 Room::envelopeEpoch(QByteArrayView envelope){
    if(envelope.size()>4096 || !envelope.startsWith("ONYXROOM1 "))return 0;
    const auto wire=fromBase64(envelope.sliced(10),4086);
    if(wire.size()<34||wire.size()>3064||wire[0]!=1)return 0;
    return qFromBigEndian<quint32>(wire.constData()+1);
}
QByteArray Room::open(QByteArrayView envelope) {
    if (!ready() || envelope.size() > 4096 || !envelope.startsWith("ONYXROOM1 "))
        return {};
    const auto wire = fromBase64(envelope.sliced(10), 4086);
    if (wire.size() < 34 || wire.size() > 3064 || wire[0] != 1 ||
        qFromBigEndian<quint32>(wire.constData() + 1) != headEpoch)
        return {};
    const auto nonce = wire.mid(5, 12);
    if (received.contains(nonce))
        return {};
    const auto aad = roomAad(room, headEpoch);
    QByteArray plain(wire.size() - 33, 0);
    const auto in = ptr(wire);
    if (!cc_ogc_open(ptr(epochKey), ptr(aad), aad.size(), in + 17, plain.size(), in + 5,
                     in + wire.size() - 16, writable(plain)))
        return {};
    // Never evict an authenticated nonce while its key can still be used.
    if (received.size() >= 65536) {
        wipe(plain);
        revoke();
        return {};
    }
    received.insert(nonce);
    return plain;
}
std::optional<HistoryProof> Room::historyProof(quint32 past) const{
    if(!ready()||forked||past==0||past>=headEpoch)return {};
    const auto found =
        std::find_if(receipts.cbegin(), receipts.cend(), [&](const auto &r) { return r.epoch == past; });
    if (found == receipts.cend())
        return {};
    return HistoryProof{network,     local.identity().account, local.identity().id, room, scheme, found->hash,
                        found->body, found->signature,         found->signer,       past};
}
bool matchesHistoryKey(const HistoryProof &p, QByteArrayView key) {
    return p.body.size() == 151 && key.size() == 32 && key != QByteArray(32, 0) &&
           keyCommitment(p.room, p.epoch, QByteArrayView(p.body).sliced(55, 32),
                         QByteArrayView(p.body).sliced(87, 32), key) == p.body.mid(119, 32);
}
QByteArray Room::openHistory(RecoveredEpoch &recovery, QByteArrayView envelope) const {
    const auto &p = recovery.proof;
    if (historyProof(p.epoch) != p || envelopeEpoch(envelope) != p.epoch)
        return {};
    const auto wire = fromBase64(envelope.sliced(10), 4086);
    const auto nonce = wire.mid(5, 12);
    if (recovery.opened.contains(nonce) || recovery.opened.size() >= 128)
        return {};
    const auto aad = roomAad(room, p.epoch);
    const auto in = ptr(wire);
    QByteArray clear(wire.size() - 33, 0);
    if (!cc_ogc_open(recovery.key.data(), ptr(aad), aad.size(), in + 17, clear.size(), in + 5,
                     in + wire.size() - 16, writable(clear)))
        return {};
    recovery.opened.insert(nonce);
    return clear;
}
} // namespace onyx
