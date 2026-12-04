#pragma once

#include <chrono>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>

namespace comic_chat {

// Plain TCP on Linux and FreeBSD. One owner drives each connection.
class PosixTransport {
public:
    using Clock = std::chrono::steady_clock;
    using Deadline = Clock::time_point;

    // Accepts hostnames, IPv4, and unbracketed IPv6 literals (including scopes).
    // System DNS resolution is synchronous. Socket attempts share the deadline.
    static PosixTransport connect(std::string_view host, std::string_view service,
                                  Deadline deadline = Clock::now() + std::chrono::seconds(10));

    ~PosixTransport();
    PosixTransport(const PosixTransport&) = delete;
    PosixTransport& operator=(const PosixTransport&) = delete;
    PosixTransport(PosixTransport&& other) noexcept;
    PosixTransport& operator=(PosixTransport&& other) noexcept;

    // Borrowed nonblocking descriptor for poll, kqueue or an event-loop notifier.
    int native_handle() const noexcept { return socket_; }

    // Nonempty buffers only. nullopt means retry on readiness; a zero read is EOF.
    std::optional<std::size_t> try_read_some(std::span<std::byte> buffer);
    std::optional<std::size_t> try_write_some(std::span<const std::byte> bytes);

    // Deadline expiry raises std::system_error with ETIMEDOUT. A failed
    // write_all may have sent a prefix; use try_write_some to track progress.
    std::size_t read_some(std::span<std::byte> buffer, Deadline deadline = Deadline::max());
    void write_all(std::span<const std::byte> bytes, Deadline deadline = Deadline::max());

private:
    explicit PosixTransport(int socket) noexcept : socket_(socket) {}
    int socket_ = -1;
};

} // namespace comic_chat
