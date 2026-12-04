// SPDX-License-Identifier: AGPL-3.0-or-later
#include "media_session.h"
#include <QThread>
#include <array>
#include <cstring>
#include <mutex>
#include <new>

namespace onyx::experimental {
namespace {
void wipe(void *memory, size_t size) {
    volatile uint8_t *p = static_cast<uint8_t *>(memory);
    while (size--) *p++ = 0;
}
ccm_bytes span(QByteArrayView b) {
    return {reinterpret_cast<const uint8_t *>(b.data()), size_t(b.size())};
}
bool same(const ccm_generation &a, const ccm_generation &b) {
    return std::memcmp(&a, &b, sizeof a) == 0;
}
struct Queue {
    std::mutex producer;
    std::array<ccm_receipt, 4> entries{};
    size_t first = 0, used = 0;
    void clear() { wipe(entries.data(), sizeof entries); first = used = 0; }
    void pop() { wipe(&entries[first], sizeof(ccm_receipt)); first = (first+1)%entries.size(); --used; }
};
#ifdef ONYX_MEDIA_VERIFY_WIPE
extern "C" void onyxMediaVerifyWipe(const uint8_t *, size_t) noexcept;
#endif
struct Scratch {
    explicit Scratch(uint32_t n) : size(n), data(new(std::nothrow) uint8_t[n]) {}
    void erase() {
        if (!data) return;
        wipe(data.get(),size);
#ifdef ONYX_MEDIA_VERIFY_WIPE
        onyxMediaVerifyWipe(data.get(),size);
#endif
        data.reset();
    }
    ~Scratch() { erase(); }
    const uint32_t size;
    std::unique_ptr<uint8_t[]> data;
};
}
struct MediaState {
    mutable std::mutex mutex;
    ccm_session session{};
    ccm_id connection{};
    Queue network, playback;
    MediaSession *dispatcher = nullptr; // guarded by mutex, cleared before QObject teardown
    std::array<bool,2> wakePending{};
    bool active = false, destroyed = true, handingOff = false;
    void clear() { network.clear(); playback.clear(); }
};
namespace {
template<class Produce>
ccm_error stage(const std::shared_ptr<MediaState> &s, const ccm_generation &g, bool playback, Produce produce) {
    if (!s) return "StaleGeneration";
    Queue &q = playback ? s->playback : s->network;
    std::unique_lock producer(q.producer, std::try_to_lock);
    if (!producer) return "Busy";
    {
        std::lock_guard lock(s->mutex);
        if (!s->active || !same(g, s->session.generation)) return "StaleGeneration";
        if (q.used == q.entries.size()) return "OutputFull";
    }
    ccm_receipt r{};
    if (auto err = produce(r)) return err;
    ccm_error result = nullptr;
    {
        std::lock_guard lock(s->mutex);
        if (!s->active || !same(g, s->session.generation)) result = "StaleGeneration";
        else q.entries[(q.first+q.used++)%q.entries.size()] = r;
    }
    if (result) (void)ccm_drop(g,r);
    wipe(&r,sizeof r);
    return result;
}
}
ccm_error MediaWorker::seal(const ccm_seed &seed, uint32_t kind, uint64_t timestamp, QByteArrayView codec) const {
    auto s = state_.lock();
    return stage(s,generation_,false,[&](ccm_receipt &r) {
        return ccm_seal(generation_,s->connection,&seed,kind,timestamp,span(codec),&r);
    });
}
ccm_error MediaWorker::receive(QByteArrayView data) const {
    auto s = state_.lock();
    return stage(s,generation_,true,[&](ccm_receipt &r) {
        return ccm_receive(generation_,s->connection,span(data),&r);
    });
}
ccm_error MediaWorker::wakeNetwork() const { return wake(false); }
ccm_error MediaWorker::wakePlayback() const { return wake(true); }
ccm_error MediaWorker::wake(bool playback) const {
    auto s = state_.lock();
    if (!s) return "StaleGeneration";
    std::lock_guard lock(s->mutex);
    if (!s->active || !s->dispatcher || !same(generation_,s->session.generation)) return "StaleGeneration";
    if (s->wakePending[playback]) return "Busy";
    auto *target = s->dispatcher;
    // An event carries only the original weak owner and generation. QObject
    // removes its undelivered events at destruction. Posting and unbinding
    // are serialized so a producer cannot post through a deleted pointer.
    s->wakePending[playback] = QMetaObject::invokeMethod(target,[target, token=*this, playback] {
        if (auto current = token.state_.lock()) {
            std::lock_guard lock(current->mutex);
            current->wakePending[playback] = false;
        }
        (void)target->handoff(playback,token);
    },Qt::QueuedConnection);
    return s->wakePending[playback] ? nullptr : "QueueFailure";
}
StopResult MediaCancellation::request() const {
    auto s = state_.lock();
    if (!s) return StopResult::Complete;
    {
        std::lock_guard lock(s->mutex);
        if (!s->active) return s->destroyed && !s->handingOff ? StopResult::Complete : StopResult::Pending;
        s->active = false;
        s->clear();
    }
    (void)ccm_destroy(s->session.lifetime);
    std::lock_guard lock(s->mutex);
    s->destroyed = true;
    return s->handingOff ? StopResult::Pending : StopResult::Complete;
}
bool MediaCancellation::complete() const {
    auto s = state_.lock();
    if (!s) return true;
    std::lock_guard lock(s->mutex);
    return s->destroyed && !s->handingOff;
}
MediaSession::MediaSession(PacketEndpoint &n, PacketEndpoint &p)
    : state_(std::make_shared<MediaState>()), network_(&n), playback_(&p) {
    timer_.setInterval(250);
    connect(&timer_,&QTimer::timeout,this,[this] { (void)expire(); });
    auto stop = cancellation();
    connect(&n,&QObject::destroyed,this,[stop] { stop.request(); },Qt::DirectConnection);
    connect(&p,&QObject::destroyed,this,[stop] { stop.request(); },Qt::DirectConnection);
}
std::unique_ptr<MediaSession> MediaSession::open(const ccm_config &c, PacketEndpoint &n,
                                                  PacketEndpoint &p, ccm_error &err) {
    if (&n == &p || n.thread() != QThread::currentThread() || p.thread() != QThread::currentThread()) {
        err = "WrongEndpoint"; return {};
    }
    std::unique_ptr<MediaSession> obj(new MediaSession(n,p));
    auto &s = *obj->state_;
    err = ccm_begin(&c,&s.session);
    if (err) return {};
    s.connection = c.connection;
    s.dispatcher = obj.get();
    s.active = true;
    s.destroyed = false;
    obj->timer_.start();
    return obj;
}
MediaSession::~MediaSession() {
    {
        std::lock_guard lock(state_->mutex);
        state_->dispatcher = nullptr;
    }
    cancellation().request();
}
MediaCancellation MediaSession::cancellation() const {
    MediaCancellation result;
    result.state_ = state_;
    return result;
}
MediaWorker MediaSession::worker() const {
    MediaWorker worker;
    std::lock_guard lock(state_->mutex);
    worker.state_ = state_;
    worker.generation_ = state_->session.generation;
    return worker;
}
ccm_error MediaSession::permitted() const {
    if (thread() != QThread::currentThread()) return "WrongThread";
    std::lock_guard lock(state_->mutex);
    return state_->active ? nullptr : "StaleGeneration";
}
void MediaSession::advance(ccm_generation g) {
    std::lock_guard lock(state_->mutex);
    state_->clear();
    state_->session.generation = g;
}
ccm_error MediaSession::next(ccm_query &q) {
    if (auto e = permitted()) return e;
    return ccm_requested(state_->session.generation,state_->connection,&q);
}
ccm_error MediaSession::event(ccm_id conn, uint64_t seq, QByteArrayView line) {
    if (QThread::currentThread()!=thread()) {
        if (std::memcmp(&conn,&state_->connection,sizeof conn)==0) cancellation().request();
        return "WrongThread";
    }
    if (auto e = permitted()) return e;
    auto err = ccm_event(state_->session.lifetime,conn,seq,span(line));
    if (err && std::memcmp(&conn,&state_->connection,sizeof conn)==0) cancellation().request();
    return err;
}
ccm_error MediaSession::mac(ccm_id conn, QByteArrayView line) {
    if (auto e = permitted()) return e;
    return ccm_mac(state_->session.generation,conn,span(line));
}
ccm_error MediaSession::offer(const ccm_seed &seed) {
    if (auto e = permitted()) return e;
    auto g = state_->session.generation;
    return stage(state_,g,false,[&](ccm_receipt &r){return ccm_offer(g,&seed,&r);});
}
ccm_error MediaSession::admit(ccm_id conn, ccm_id expected, const ccm_identity &peer, QByteArrayView line) {
    if (auto e = permitted()) return e;
    ccm_generation g{};
    if (auto e = ccm_admit(state_->session.generation,conn,expected,&peer,span(line),&g)) return e;
    advance(g); return nullptr;
}
ccm_error MediaSession::rotateAndWrap() {
    if (auto e = permitted()) return e;
    ccm_generation g{};
    if (auto e = ccm_rotate(state_->session.generation,&g)) return e;
    advance(g);
    auto e = stage(state_,g,false,[&](ccm_receipt &r){return ccm_wrap(g,&r);});
    if (e) cancellation().request();
    return e;
}
ccm_error MediaSession::acceptWrap(ccm_id conn, QByteArrayView line) {
    if (auto e = permitted()) return e;
    ccm_generation g{};
    if (auto e = ccm_accept_wrap(state_->session.generation,conn,span(line),&g)) return e;
    advance(g); return nullptr;
}
ccm_error MediaSession::expire() {
    if (auto e = permitted()) return e;
    auto e = ccm_expire(state_->session.lifetime,state_->connection);
    if (!e || std::strcmp(e,"NotExpired")!=0) {
        cancellation().request();
        timer_.stop();
    }
    return e;
}
ccm_error MediaSession::sendOne(const MediaWorker &w) { return handoff(false,w); }
ccm_error MediaSession::playOne(const MediaWorker &w) { return handoff(true,w); }
ccm_error MediaSession::handoff(bool playback,const MediaWorker &w) {
    if (auto e = permitted()) return e;
    auto s = state_;
    auto *endpoint = (playback ? playback_ : network_).data();
    auto cancel = cancellation();
    if (!endpoint || endpoint->thread()!=QThread::currentThread()) {
        cancel.request(); return "WrongEndpoint";
    }
    Queue &q = playback ? s->playback : s->network;
    ccm_generation g{};
    ccm_receipt r{};
    {
        std::lock_guard lock(s->mutex);
        if (!s->active || w.state_.lock()!=s || !same(w.generation_,s->session.generation)) return "StaleGeneration";
        if (s->handingOff) return "Busy";
        if (!q.used) return "MissingOutput";
        g = s->session.generation;
        r = q.entries[q.first];
    }
    uint32_t size = 0;
    if (auto err = ccm_receipt_size(r,&size)) { cancel.request(); return err; }
    if (!size || size>CCM_MAX_DATAGRAM) { cancel.request(); return "InvalidLength"; }
    Scratch bytes(size);
    if (!bytes.data) { cancel.request(); return "OutOfMemory"; }
    ccm_delivery meta{};
    {
        std::lock_guard lock(s->mutex);
        if (!s->active || !same(g,s->session.generation)) return "StaleGeneration";
        ccm_buffer dst{bytes.data.get(),size};
        auto err = playback ? ccm_take_playback(g,r,dst,&meta) : ccm_take_network(g,s->connection,r,dst,&meta);
        if (err) {
            if (std::strcmp(err,"Busy")!=0) { (void)ccm_drop(g,r); q.pop(); }
            return err;
        }
        q.pop();
        s->handingOff = true;
    }
    // A concurrent stop now reports Pending until this endpoint call and
    // scratch erasure finish. Never run endpoint code under either mutex.
    const bool written = meta.size == size && endpoint->writePacket(meta,
        QByteArrayView(reinterpret_cast<const char *>(bytes.data.get()),size));
    if (!written) cancel.request();
    bytes.erase();
    {
        std::lock_guard lock(s->mutex);
        s->handingOff = false;
    }
    return written ? nullptr : "EndpointFailure";
}
}
