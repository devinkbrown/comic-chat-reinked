// SPDX-License-Identifier: AGPL-3.0-or-later
#include "review_bridge.h"
#include "../../portable-client/device_review_dialog.h"
#include <QApplication>
#include <QEvent>
#include <QStandardPaths>
#include "group_workspace.h"
#include <QThread>
#include <QScopedValueRollback>
#ifdef COMIC_CHAT_NATIVE_PAIR_BINDING
#include <QSet>
#include "../tests/pair-snapshot.h"
#endif
#include <vector>
#include <QWindow>
#include <memory>
#include <windows.h>

struct cc_native_review : public QObject {
    onyx::VaultScope scope;
    std::unique_ptr<DeviceReviewDialog> dialog;
    std::unique_ptr<NativeGroupWorkspace> group;
    void *owner;
    uint32_t generation;
    cc_native_send send;
};

namespace {
#ifdef COMIC_CHAT_NATIVE_PAIR_BINDING
// Consult this UI-thread registry before dereferencing a fixture-supplied
// handle. Remove it before retirement can enter a nested modal event loop.
QSet<cc_native_review*> activePairReviews;
#endif
// A Win32 modal loop may dispatch a socket close while a Qt handler still owns its stack.
int dispatchDepth = 0;
class NativeReviewApplication final : public QApplication {
  public:
    using QApplication::QApplication;
    bool notify(QObject *target, QEvent *event) override {
        if (QThread::currentThread() != thread())
            return QApplication::notify(target, event);
        const QScopedValueRollback<int> dispatch(dispatchDepth, dispatchDepth + 1);
        return QApplication::notify(target, event);
    }
};

auto &retiredReviews() {
    // Constructed after the QApplication, destroyed before it during process shutdown.
    static std::vector<std::unique_ptr<cc_native_review>> reviews;
    return reviews;
}

bool ensureApplication() {
    if (QCoreApplication::instance())
        return qobject_cast<QApplication *>(QCoreApplication::instance()) &&
               QCoreApplication::instance()->thread() == QThread::currentThread();
    static int argc = 1;
    static char name[] = "ComicChat";
    static char *arguments[] = {name, nullptr};
    static NativeReviewApplication app(argc, arguments);
    app.setQuitOnLastWindowClosed(false);
    return true;
}
} // namespace
cc_native_review *cc_review_create(void *window, void *owner, uint32_t generation, const char *host,
                                   uint16_t port, const char *server, const char *account,
                                   cc_native_send send) {
    if (!window || !IsWindow(static_cast<HWND>(window)) || !owner || !host || !*host || !port || !server ||
        !*server || !account || !*account || !send || !ensureApplication())
        return nullptr;
    auto result = std::make_unique<cc_native_review>();
    result->scope = {host, port, server, account};
    result->owner = owner;
    result->generation = generation;
    result->send = send;
    result->dialog = std::make_unique<DeviceReviewDialog>(nullptr);
    const auto handle = reinterpret_cast<HWND>(result->dialog->winId());
    SetWindowLongPtrW(handle, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(window));
#ifdef COMIC_CHAT_NATIVE_PAIR_BINDING
    activePairReviews.insert(result.get());
#endif
    return result.release();
}
void cc_review_present(cc_native_review *review) {
    const QScopedValueRollback<int> dispatch(dispatchDepth, dispatchDepth + 1);
    if (!review)
        return;
    review->dialog->present(review->scope, [review](const QByteArray &line) {
        return (!review->group || !review->group->listing()) && review->send &&
               review->send(review->owner, review->generation, line.constData(), line.size());
    });
}
void cc_review_receive(cc_native_review *review, const char *wire, size_t length, const char *nick) {
    const QScopedValueRollback<int> dispatch(dispatchDepth, dispatchDepth + 1);
    if (!review || !wire || !nick || length > 8703)
        return;
    if (const auto message = ircv3::parse({wire, length})) {
        if (!review->group || !review->group->listing())
            review->dialog->receive(*message, nick);
        if (review->group)
            review->group->receive(*message, nick);
    }
}
int cc_review_group_attach(cc_native_review *review, cc_native_group_host call, const char *nick,
                           const char *backups) {
    const QScopedValueRollback<int> dispatch(dispatchDepth, dispatchDepth + 1);
    if (!review || !call || !nick || !*nick)
        return false;
    if (!review->group) {
        review->group = std::make_unique<NativeGroupWorkspace>(
            *review->dialog, review->scope, nick,
            backups ? QString::fromUtf8(backups)
                    : QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
                          "/ComicChat/room-key-backups",
            [review, call](cc_group_operation op, const QByteArray &room, const QByteArray &line) {
                return review->send ? call(review->owner, review->generation, op, room.constData(),
                                           line.constData(), line.size())
                                    : 0;
            });
    }
    return true;
}
void cc_review_enable_poses(cc_native_review* review, cc_native_pose render) {
    if (!review || !review->group || !render) return;
    review->group->enablePoses([review,render](const QByteArray& room,int avatar,int face,int torso,unsigned* pixels,size_t count){
        return review->send && render(review->owner,review->generation,room.constData(),avatar,face,torso,pixels,count);
    });
}
void cc_review_enable_balloon_view(cc_native_review* review, cc_native_balloon render) {
    if (!review || !review->group || !render) return;
    review->group->enableBalloonView([review,render](const QByteArray& room,std::string_view text,
                                                     unsigned* pixels,size_t count) {
        return review->send && render(review->owner, review->generation, room.constData(),
                                      text.data(), text.size(), pixels, count);
    });
}
void cc_review_enable_page_navigation(cc_native_review* review, cc_native_page render) {
    if (!review || !review->group || !render) return;
    review->group->enablePages([review,render](const QByteArray& room,std::string_view text,unsigned page,
                                              unsigned* pixels,size_t count,unsigned& pages) {
        return review->send && render(review->owner, review->generation, room.constData(), text.data(),
                                      text.size(), page, pixels, count, &pages);
    });
}
void cc_review_group_present(cc_native_review *review, const char *room) {
    const QScopedValueRollback<int> dispatch(dispatchDepth, dispatchDepth + 1);
    if (review && review->group && room)
        review->group->present(room);
}
void cc_review_reset(cc_native_review *review) {
    const QScopedValueRollback<int> dispatch(dispatchDepth, dispatchDepth + 1);
    if (!review)
        return;
#ifdef COMIC_CHAT_NATIVE_PAIR_BINDING
    activePairReviews.remove(review);
#endif
    review->send = nullptr;
    if (review->group)
        review->group->reset();
    review->dialog->reset();
    retiredReviews().emplace_back(review);
}
int cc_review_poll() {
    if (!QCoreApplication::instance())
        return false;
    QCoreApplication::sendPostedEvents();
    auto &retired = retiredReviews();
    if (!retired.empty() && !dispatchDepth && !QThread::currentThread()->loopLevel()) {
        // Destroy only these windows, after both the embedded and modal handlers have unwound.
        // Move the batch first so destruction can safely retire another review.
        auto ready = std::move(retired);
        retired.clear();
    }
    return !retired.empty();
}

#ifdef COMIC_CHAT_NATIVE_PAIR_BINDING
int cc_review_test_pair(cc_native_review* review,void* owner,uint32_t generation,
                        const char* room,size_t roomLength,const char* revision,size_t revisionLength,
                        PairSnapshot* out) {
    if (!out) return 0;
    SecureZeroMemory(out,sizeof(*out));
    auto* app=QCoreApplication::instance();
    if (!app || app->thread()!=QThread::currentThread() || !activePairReviews.contains(review) ||
        !owner || review->owner!=owner || review->generation!=generation || !review->send || !review->group ||
        !room || !roomLength || roomLength>128 || !revision || (revisionLength && revisionLength!=32))
        return 0;
    return review->group->snapshotPair(QByteArrayView(room,qsizetype(roomLength)),
                                       QByteArrayView(revision,qsizetype(revisionLength)),*out);
}
#endif
