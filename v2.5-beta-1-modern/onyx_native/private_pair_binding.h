// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#if !defined(COMIC_CHAT_NATIVE_PAIR_BINDING) && !defined(COMIC_CHAT_NATIVE_PAIR_VIEW)
#error Private pair bindings are restricted to the pair fixture and the gated pair view.
#endif
#include <functional>
#include "../tests/pair-snapshot.h"
#include <QCryptographicHash>
#include <QPointer>
#include <QTableWidget>
#include "../../portable-client/protected_room.h"
#include <QPersistentModelIndex>
#include <QUuid>

class PrivatePairBinding final : public QObject {
    struct Row {
        QByteArray account,nick,bodyDigest;
        QPersistentModelIndex body;
        QPointer<QWidget> pose;
        quint32 epoch;
        int avatar,face,torso;
    };
    ProtectedRoom& room;
    QList<Row> rows;
    QByteArray ticket;
    // Reports every revision change, including invalidation, after the state settles.
    void settle(const QByteArray& before) { if (before!=ticket && changed) changed(); }
public:
    std::function<void()> changed;
    const QByteArray& revision() const { return ticket; }
    explicit PrivatePairBinding(ProtectedRoom& owner) : QObject(&owner), room(owner) {
        setObjectName("nativePairFixture");
    }
    void bindModel(QAbstractItemModel* model) {
        const auto affected=[this](const QModelIndex& parent,int first,int last) {
            const auto before=ticket;
            if (rows.removeIf([&](const Row& row) {
                return row.body.parent()==parent && row.body.row()>=first && row.body.row()<=last;
            })) ticket.clear();
            settle(before);
        };
        // A revision describes the whole participant row, including sender,
        // body, pose and every role. An edit followed by restoration is an edit.
        connect(model,&QAbstractItemModel::dataChanged,this,[affected](const QModelIndex& first,const QModelIndex& last) {
            affected(first.parent(),first.row(),last.row());
        });
        connect(model,&QAbstractItemModel::rowsAboutToBeRemoved,this,affected);
        connect(model,&QAbstractItemModel::rowsAboutToBeMoved,this,[this]{ clear(); });
        connect(model,&QAbstractItemModel::columnsAboutToBeRemoved,this,[this]{ clear(); });
        connect(model,&QAbstractItemModel::columnsAboutToBeInserted,this,[this]{ clear(); });
        connect(model,&QAbstractItemModel::columnsAboutToBeMoved,this,[this]{ clear(); });
        connect(model,&QAbstractItemModel::layoutAboutToBeChanged,this,[this]{ clear(); });
        connect(model,&QAbstractItemModel::modelAboutToBeReset,this,[this]{ clear(); });
    }
    void clear() { const auto before=ticket; rows.clear(); ticket.clear(); settle(before); }
    void replace(const QByteArray& account) {
        const auto before=ticket;
        if (rows.removeIf([&](const Row& row){return row.account==account;})) ticket.clear();
        else if (rows.size()==2) { rows.clear(); ticket.clear(); }
        settle(before);
    }
    void record(QByteArray account,QByteArray nick,QByteArrayView clear,QModelIndex body,QWidget* pose,int avatar,int face,int torso) {
        const auto epoch=room.pairMemberEpoch(nick,account);
        if (!epoch || !body.isValid() || !pose) return;
        replace(account);
        rows.append({std::move(account),std::move(nick),QCryptographicHash::hash(clear,QCryptographicHash::Sha256),body,pose,epoch,avatar,face,torso});
        const auto before=ticket;
        if (rows.size()==2) ticket=QUuid::createUuid().toRfc4122().toHex();
        settle(before);
    }
    bool snapshot(QByteArrayView expected,const QTableWidget& transcript,PairSnapshot& out) const {
        if (rows.size()!=2 || ticket.size()!=32 || !room.isVisible() ||
            (!expected.isEmpty() && expected!=ticket)) return false;
        for (const auto& row : rows)
            if (!row.body.isValid() || row.body.model()!=transcript.model() || !row.pose ||
                transcript.cellWidget(row.body.row(),2)!=row.pose ||
                row.body.sibling(row.body.row(),0).data().toString()!=QString::fromUtf8(row.nick) ||
                room.pairMemberEpoch(row.nick,row.account)!=row.epoch) return false;
        PairSnapshot candidate{};
        struct Wipe { PairSnapshot& snapshot; ~Wipe() {
            auto* memory=reinterpret_cast<volatile unsigned char*>(&snapshot);
            for (size_t i=0;i<sizeof(snapshot);++i) memory[i]=0;
        } } wipe{candidate};
        for (int i=0;i<2;++i) {
            const auto& row=rows[i];
            const auto text=row.body.data().toString();
            if (text.isEmpty() || text.size()>64) return false;
            auto& entry=candidate.speech[i];
            entry.avatar=row.avatar; entry.face=row.face; entry.torso=row.torso;
            for (qsizetype c=0;c<text.size();++c) {
                const auto value=text[c].unicode();
                if (value<32 || value>126) return false;
                entry.text[c]=static_cast<char>(value);
            }
            const auto bytes=QByteArrayView(entry.text.data(),text.size());
            if (QCryptographicHash::hash(bytes,QCryptographicHash::Sha256)!=row.bodyDigest) return false;
        }
        if (expected.isEmpty()) candidate.speech={};
        memcpy(candidate.ticket.data(),ticket.constData(),32);
        out=candidate;
        return true;
    }
};
