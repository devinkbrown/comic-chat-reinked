// SPDX-License-Identifier: AGPL-3.0-or-later
#include "room_call.h"

#ifdef COMIC_CHAT_NATIVE_CALLS
#include "../onyx_call.h"
#include <QHostAddress>
#endif

#include <cstring>

namespace comic_native {

#ifdef COMIC_CHAT_NATIVE_CALLS
namespace {
QString q(const std::string& text) { return QString::fromUtf8(text.data(), qsizetype(text.size())); }
std::string s(const QString& text) { return text.toStdString(); }

template <class Device> std::vector<CallDevice> listOf(const QList<Device>& devices) {
    std::vector<CallDevice> out;
    for (const auto& device : devices) out.push_back({device.id().toStdString(), s(device.description())});
    return out;
}

Image imageOf(const QImage& source) {
    Image out;
    if (source.isNull()) return out;
    const QImage image = source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    out.width = image.width();
    out.height = image.height();
    out.pixels.resize(size_t(out.width) * size_t(out.height));
    for (int y = 0; y < out.height; ++y)
        std::memcpy(out.pixels.data() + size_t(y) * size_t(out.width), image.constScanLine(y), size_t(out.width) * 4);
    return out;
}
} // namespace

struct RoomCall::State {
    std::unique_ptr<OnyxCall> call;
};

RoomCall::RoomCall(const std::string& room, const std::string& nick, const std::string& server, const std::string& host,
                   const std::string& peer, Events events)
    : room_(room), d(new State) {
    auto shared = std::make_shared<Events>(std::move(events));
    d->call = std::make_unique<OnyxCall>(q(room), q(nick), q(server), q(host), QHostAddress(q(peer)),
        [shared](QString line) { return shared->send && shared->send(s(line)); },
        [shared] { return shared->allowed && shared->allowed(); });
    d->call->onStatus = [shared](const QString& text) { if (shared->status) shared->status(s(text)); };
    d->call->onBusy = [shared](bool busy) { if (shared->busy) shared->busy(busy); };
    d->call->onPicture = [shared](const QImage& image) { if (shared->picture) shared->picture(imageOf(image)); };
}

RoomCall::~RoomCall() = default;

std::vector<CallDevice> RoomCall::microphones() { return listOf(QMediaDevices::audioInputs()); }
std::vector<CallDevice> RoomCall::speakers() { return listOf(QMediaDevices::audioOutputs()); }
std::vector<CallDevice> RoomCall::cameras() { return listOf(QMediaDevices::videoInputs()); }
bool RoomCall::available() { return true; }

void RoomCall::start(bool video, const std::string& microphone, const std::string& speaker, const std::string& camera) {
    d->call->microphoneId = QByteArray::fromStdString(microphone);
    d->call->speakerId = QByteArray::fromStdString(speaker);
    d->call->cameraId = QByteArray::fromStdString(camera);
    d->call->start(video);
}

void RoomCall::leave(const std::string& reason) { d->call->stop(q(reason)); }
void RoomCall::receive(const ircv3::Message& message) { d->call->receive(message); }
bool RoomCall::active() const { return d->call->active(); }

#else
// Built without Qt Multimedia: no calls.
struct RoomCall::State {};
RoomCall::RoomCall(const std::string& room, const std::string&, const std::string&, const std::string&,
                   const std::string&, Events events)
    : room_(room), d(new State) {
    if (events.status) events.status("This build has no call support (Qt Multimedia was not found)");
}
RoomCall::~RoomCall() = default;
std::vector<CallDevice> RoomCall::microphones() { return {}; }
std::vector<CallDevice> RoomCall::speakers() { return {}; }
std::vector<CallDevice> RoomCall::cameras() { return {}; }
bool RoomCall::available() { return false; }
void RoomCall::start(bool, const std::string&, const std::string&, const std::string&) {}
void RoomCall::leave(const std::string&) {}
void RoomCall::receive(const ircv3::Message&) {}
bool RoomCall::active() const { return false; }
#endif

} // namespace comic_native
