// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
// A native Onyx room call for the GTK and Mac apps: the Qt client's call
// engine (MEDIA signalling on the IRC connection, voice and pictures over
// UDP), driven by the app's own controls. No Qt types cross this header; Qt
// runs off screen and is pumped by the app's idle loop (ComicEngine::pump).
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "../ircv3.h"
#include "comic_engine.h"

namespace comic_native {

struct CallDevice {
    std::string id, name;   // an empty id is the system default
};

class RoomCall {
public:
    struct Events {
        // An IRC line for the server (false when it could not be sent).
        std::function<bool(const std::string& line)> send;
        // Whether the call may go on: the session's canCall() for this room.
        std::function<bool()> allowed;
        std::function<void(const std::string& text)> status;
        // A call is under way (devices locked, Leave available), or ended.
        std::function<void(bool busy)> busy;
        // The newest picture from the room; an empty image clears it.
        std::function<void(const Image& picture)> picture;
    };
    // room, nick and server (the 001 prefix) bind the call; host is the
    // server's address as typed and peer the IRC connection's remote IP
    // (empty when unknown).
    RoomCall(const std::string& room, const std::string& nick, const std::string& server, const std::string& host,
             const std::string& peer, Events events);
    ~RoomCall();
    RoomCall(const RoomCall&) = delete;
    RoomCall& operator=(const RoomCall&) = delete;

    static std::vector<CallDevice> microphones();
    static std::vector<CallDevice> speakers();
    static std::vector<CallDevice> cameras();
    // Whether this build can make calls at all (Qt Multimedia was found).
    static bool available();

    // Joins with the microphone, and the camera when video is set.
    void start(bool video, const std::string& microphone = {}, const std::string& speaker = {},
               const std::string& camera = {});
    void leave(const std::string& reason = {});
    // Every live message from the server (IrcSession::Events::line).
    void receive(const ircv3::Message& message);
    bool active() const;
    const std::string& room() const { return room_; }

private:
    std::string room_;
    struct State;
    std::unique_ptr<State> d;
};

} // namespace comic_native
