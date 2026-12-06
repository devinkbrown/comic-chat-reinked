#pragma once

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QLockFile>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QStandardPaths>
#include <QtEndian>

// A bounded local index shared by verified sessions. Records contain a timestamp
// and one digest for the entire identity/channel/message tuple.
class RedactionCache {
public:
    static constexpr int capacity = 2048;
    static constexpr qint64 lifetime = 30 * 24 * 60 * 60;
    explicit RedactionCache(QString directory = {}) : directory_(std::move(directory)) {}

    void clear() { scope_.clear(); seed_.clear(); entries_.clear(); order_.clear(); }

    bool bind(const QByteArray& host, quint16 port, const QByteArray& server, const QByteArray& account) {
        clear();
        if (host.isEmpty() || !port || server.isEmpty() || account.isEmpty()) return false;
        if (directory_.isEmpty()) directory_ = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        if (directory_.isEmpty()) return false;
        scope_ = field(host.toLower()) + field(QByteArray::number(port)) + field(server) + field(account);
        bool expired=false;
        if (!load(&expired)) return false;
        if (expired) {
            QLockFile lock(path()+".lock");
            if (lock.tryLock(100)) {
                if (!load(&expired)) return false;
                if (expired) save();
            }
        }
        return true;
    }
    bool contains(const QByteArray& room, const QByteArray& id) const {
        if (scope_.isEmpty() || seed_.isEmpty() || room.isEmpty() || id.isEmpty()) return false;
        const auto found = entries_.constFind(token(room,id));
        return found != entries_.cend() && found.value() >= QDateTime::currentSecsSinceEpoch() - lifetime;
    }
    bool remember(const QByteArray& room, const QByteArray& id) {
        if (scope_.isEmpty() || room.isEmpty() || id.isEmpty() || id.size()>256 || !QDir().mkpath(directory_)) return false;
        QLockFile lock(path()+".lock");
        if (!lock.tryLock(100) || !load()) return false;
        if (seed_.isEmpty()) {
            for (int i=0;i<8;++i) seed_.append(number(QRandomGenerator::system()->generate()));
        }
        const auto digest = token(room,id);
        const auto now = QDateTime::currentSecsSinceEpoch();
        order_.removeAll(digest);
        if (order_.size()>=capacity) entries_.remove(order_.takeFirst());
        order_.append(digest);
        entries_.insert(digest,now);
        return save();
    }
private:
    bool save() const {
        QByteArray bytes = "CCRD1" + seed_;
        for (const auto& key:order_) bytes += number(quint64(entries_.value(key))) + key;
        bytes += QCryptographicHash::hash(bytes,QCryptographicHash::Sha256);
        QSaveFile out(path());
        return out.open(QIODevice::WriteOnly) &&
            out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) &&
            out.write(bytes)==bytes.size() && out.commit();
    }
    static constexpr int header = 5+32, record = 8+32, checksum = 32;
    template<class T> static QByteArray number(T n) {
        const T little=qToLittleEndian(n);
        return QByteArray(reinterpret_cast<const char*>(&little),sizeof(T));
    }
    static QByteArray field(const QByteArray& s) {return number(quint32(s.size()))+s;}
    QString path() const { return QDir(directory_).filePath("onyx-redactions-v1.bin"); }
    QByteArray token(const QByteArray& room,const QByteArray& id) const {
        return QMessageAuthenticationCode::hash(scope_+field(room)+field(id),seed_,QCryptographicHash::Sha256);
    }
    bool load(bool* expired=nullptr) {
        if (expired) *expired=false;
        QFile file(path());
        const QFileInfo info(file);
        if (info.isSymLink() || (info.exists() && !info.isFile())) return false;
        if (!file.exists()) {entries_.clear();order_.clear();seed_.clear();return true;}
        constexpr int bound=header+record*capacity+checksum;
        if (!file.open(QIODevice::ReadOnly) || file.size()<header+checksum || file.size()>bound) return false;
        const auto bytes=file.read(bound+1);
        if (bytes.size()!=file.size() || (bytes.size()-header-checksum)%record ||
            !bytes.startsWith("CCRD1") || QCryptographicHash::hash(QByteArrayView(bytes).first(bytes.size()-checksum),
                QCryptographicHash::Sha256)!=bytes.last(checksum)) return false;
        QHash<QByteArray,qint64> refreshed;
        QList<QByteArray> order;
        const auto now=QDateTime::currentSecsSinceEpoch();
        for (qsizetype off=header;off<bytes.size()-checksum;off+=record) {
            const auto time=qFromLittleEndian<qint64>(bytes.constData()+off);
            if (time>=now-lifetime && time<=now) {
                const auto key=bytes.mid(off+8,32);
                if (refreshed.contains(key)) return false;
                refreshed.insert(key,time);
                order.append(key);
            } else if (expired) *expired=true;
        }
        seed_=bytes.mid(5,32);
        entries_=std::move(refreshed);
        order_=std::move(order);
        return true;
    }
    QString directory_;
    QByteArray scope_,seed_;
    QHash<QByteArray,qint64> entries_;
    QList<QByteArray> order_;
};
