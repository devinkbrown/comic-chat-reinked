// onyxcall.h: voice and video calls in Onyx rooms, where NetMeeting's calls
// used to be.
//
// A call is the room's Onyx native call: the server is asked over the IRC
// connection (MEDIA JOIN, OFFER or ANSWER) for a UDP endpoint and a frame key,
// and audio (Cadence voice, 48 kHz) and video (Cadence 80x60 pictures) go to
// that endpoint in authenticated frames, the same as the portable client's.
// The media itself is not encrypted, so the window says so, and a call is
// offered only in a joined room whose verified policy permits plaintext, on a
// verified TLS connection with a signed-in account.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class CWnd;
namespace ircv3 { struct Message; }

// What a call needs from its connection; ircsock.cpp provides it.
namespace onyx_link {

struct Session {
    const void* socket = nullptr;   // identifies the connection; never dereferenced here
    unsigned generation = 0;        // the connection's transport generation
    std::string nick;               // our nickname
    std::string server;             // the server's name, as it prefixes its replies
    std::string tlsHost;            // the host name the TLS certificate was checked for
    std::string peerAddress;        // the IRC server's numeric address
};

// False when the room cannot call on the current connection.
bool Describe(const char* room, Session& session);
// Whether that connection is still up, unchanged, and the room may still call.
bool Allowed(const Session& session, const char* room);
// Sends one MEDIA line for the room, or the call's PING barrier.
bool Send(const Session& session, const char* room, const std::string& line);

} // namespace onyx_link

// Opens the call window for a room, or brings forward the one already open.
// False when the room cannot call.
bool OpenOnyxCall(CWnd* owner, const char* room);
// A line from a connection's server; true when an open call used it.
bool OnyxCallReceive(const void* socket, const ircv3::Message& message);

// The frame format, for the self-test.
namespace onyx_frame {
using Bytes = std::vector<uint8_t>;
struct Frame {
    uint32_t stream = 0, sequence = 0;
    uint8_t kind = 0;           // 1 voice, 2 video
    const uint8_t* payload = nullptr;
    size_t size = 0;
};
// A direction's key from the server's 32-byte NATIVE-MACKEY.
Bytes Key(const Bytes& master, uint32_t stream, bool outbound);
Bytes Pack(uint32_t stream, uint32_t sequence, uint64_t timestamp, uint8_t kind, const uint8_t* payload,
           size_t size, const Bytes& key);
bool Unpack(const uint8_t* packet, size_t length, const Bytes& key, Frame& frame);
} // namespace onyx_frame
