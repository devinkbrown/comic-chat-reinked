// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "../../../armortls/media_abi.h"
#include <QByteArrayView>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <memory>

namespace onyx::experimental {
struct MediaState;

// One synchronous packet handoff on the endpoint's affinity thread. Implementors
// may access bytes only during writePacket. An asynchronous backend owns any copy
// it makes and must implement its own cancellation and bounded buffering.
class PacketEndpoint : public QObject {
public:
    using QObject::QObject;
    virtual bool writePacket(const ccm_delivery &, QByteArrayView) noexcept = 0;
};

class MediaWorker final {
public:
    ccm_error seal(const ccm_seed &, uint32_t kind, uint64_t timestamp, QByteArrayView codec) const;
    ccm_error receive(QByteArrayView datagram) const;
    ccm_error wakeNetwork() const;
    ccm_error wakePlayback() const;
private:
    ccm_error wake(bool playback) const;
    friend class MediaSession;
    std::weak_ptr<MediaState> state_;
    ccm_generation generation_{};
};

enum class StopResult { Complete, Pending };
class MediaCancellation final {
public:
    StopResult request() const;
    bool complete() const;
private:
    friend class MediaSession;
    std::weak_ptr<MediaState> state_;
};

// Single-use and bound to the physical connection and original two endpoints.
// Construct, drive authority, pull packets, and destroy on its affinity thread.
// Workers/cancellers can outlive it. Dispatch one packet at actual endpoint
// readiness; the Qt event queue need carry only a wakeup, never codec bytes.
class MediaSession final : public QObject {
public:
    static std::unique_ptr<MediaSession> open(const ccm_config &, PacketEndpoint &network,
                                               PacketEndpoint &playback, ccm_error &error);
    ~MediaSession() override;
    MediaWorker worker() const;
    MediaCancellation cancellation() const;
    ccm_error next(ccm_query &);
    ccm_error event(ccm_id physicalConnection, uint64_t sequence, QByteArrayView exactLine);
    ccm_error mac(ccm_id physicalConnection, QByteArrayView exactLine);
    ccm_error offer(const ccm_seed &);
    ccm_error admit(ccm_id physicalConnection, ccm_id confirmed, const ccm_identity &, QByteArrayView exactLine);
    ccm_error rotateAndWrap();
    ccm_error acceptWrap(ccm_id physicalConnection, QByteArrayView exactLine);
    ccm_error expire();
    ccm_error sendOne(const MediaWorker &);
    ccm_error playOne(const MediaWorker &);
private:
    MediaSession(PacketEndpoint &, PacketEndpoint &);
    ccm_error permitted() const;
    void advance(ccm_generation);
    friend class MediaWorker;
    ccm_error handoff(bool playback, const MediaWorker &);
    std::shared_ptr<MediaState> state_;
    QPointer<PacketEndpoint> network_, playback_;
    QTimer timer_;
};
}
