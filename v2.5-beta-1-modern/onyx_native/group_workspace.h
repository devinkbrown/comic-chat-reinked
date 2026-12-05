// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "review_bridge.h"
#include "../../portable-client/device_review_dialog.h"
#include "../../portable-client/protected_room.h"
#include <QCryptographicHash>
#include <QLineEdit>
#include <QImage>
#include <QPersistentModelIndex>
#include <QCache>
#include <QTableWidget>
#include <QVBoxLayout>
#include <memory>

#if defined(COMIC_CHAT_NATIVE_PAIR_BINDING) || defined(COMIC_CHAT_NATIVE_PAIR_VIEW)
#define COMIC_CHAT_NATIVE_PAIR_ROWS 1
#endif
#ifdef COMIC_CHAT_NATIVE_PAIR_ROWS
class PrivatePairBinding;
struct PairSnapshot;
#endif
// Private composition and display never enter MFC documents, print or recall.
class NativeGroupWorkspace {
  public:
    using Dispatch = std::function<int(cc_group_operation, const QByteArray &, const QByteArray &)>;
    NativeGroupWorkspace(DeviceReviewDialog &, const onyx::VaultScope &, const QByteArray &nick,
                         const QString &backups, Dispatch);
    void present(QByteArray room);
    void receive(const ircv3::Message &, const QByteArray &nick);
    void reset();
    using PoseRenderer = std::function<bool(const QByteArray &, int, int, int, unsigned *, size_t)>;
    void enablePoses(PoseRenderer renderer) { drawPose = std::move(renderer); }
    using BalloonRenderer = std::function<bool(const QByteArray &, std::string_view, unsigned *, size_t)>;
    void enableBalloonView(BalloonRenderer);
    using PageRenderer = std::function<bool(const QByteArray &, std::string_view, unsigned, unsigned *, size_t, unsigned &)>;
    void enablePages(PageRenderer renderer) { drawPage = std::move(renderer); }
#ifdef COMIC_CHAT_NATIVE_PAIR_VIEW
    struct PairSpeech { int avatar, face, torso; QByteArrayView text; };
    using PairRenderer = std::function<bool(const QByteArray &, const PairSpeech &, const PairSpeech &, unsigned *, size_t)>;
    void enablePairView(PairRenderer);
#endif
#ifdef COMIC_CHAT_NATIVE_PAIR_BINDING
    bool snapshotPair(QByteArrayView selected,QByteArrayView revision,PairSnapshot& out) const;
#endif
    bool listing() const { return room && room->listing(); }

  private:
    void select(QByteArray);
    void display(const ircv3::Message &, QByteArray &, bool identified);
    void completeSend(const QByteArray &);
    void clear();
    int call(cc_group_operation op, const QByteArray &wire = {}) const { return dispatch(op, target, wire); }
    bool state(int flag) const { return (call(group_state) & flag) != 0; }
    static void erase(QByteArray &);
    DeviceReviewDialog &devices;
    Dispatch dispatch;
    std::unique_ptr<ProtectedRoom> room;
#ifdef COMIC_CHAT_NATIVE_PAIR_ROWS
    PrivatePairBinding* pairBinding=nullptr;
#endif
#ifdef COMIC_CHAT_NATIVE_PAIR_VIEW
    PairRenderer drawPair;
    QWidget *pairPanel = nullptr;
    void refreshPair();
#endif
    QByteArray target, requestedRoom, server;
    bool required = false;
    QLineEdit *draft = nullptr;
    QTableWidget *transcript = nullptr;
    PoseRenderer drawPose;
    BalloonRenderer drawBalloon;
    PageRenderer drawPage;
    quint64 messageRevision = 0;
    QWidget *pageBar = nullptr;
    unsigned pageIndex = 0;
    void endNavigation();
    void addNavigation(int row,unsigned count,std::string_view original);
    void forgetLastBalloon();
    QHash<QByteArray, int> actors;
    QCache<quint32, QImage> portraits{16};
    bool poseMessage(const ircv3::Message &, std::string_view &, QImage &, bool &singleSpeech);
};
