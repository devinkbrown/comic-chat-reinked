#include "posix_transport.h"

#include <algorithm>
#include <cerrno>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace comic_chat {
namespace {

using Clock = PosixTransport::Clock;
using Deadline = PosixTransport::Deadline;

[[noreturn]] void throw_socket_error(int error, const char* operation) {
    throw std::system_error(error, std::generic_category(), operation);
}

int wait_ready(int fd, short events, Deadline deadline) {
    pollfd descriptor{fd, events, 0};
    for (;;) {
        int timeout = -1;
        if (deadline != Deadline::max()) {
            const auto now = Clock::now();
            if (now >= deadline) return ETIMEDOUT;
            const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - now);
            timeout = static_cast<int>(std::min<std::chrono::milliseconds::rep>(
                remaining.count(), std::numeric_limits<int>::max()));
        }
        const int result = poll(&descriptor, 1, timeout);
        if (result > 0) return descriptor.revents & POLLNVAL ? EBADF : 0;
        if (result < 0 && errno != EINTR) return errno;
    }
}

std::size_t transfer_limit(std::size_t bytes) {
    return std::min(bytes, static_cast<std::size_t>(std::numeric_limits<ssize_t>::max()));
}

std::optional<std::size_t> transfer_result(ssize_t result, const char* operation) {
    if (result >= 0) return static_cast<std::size_t>(result);
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return std::nullopt;
    throw_socket_error(errno, operation);
}

} // namespace

PosixTransport PosixTransport::connect(std::string_view host, std::string_view service, Deadline deadline) {
    if (host.empty() || service.empty() || host.find('\0') != host.npos || service.find('\0') != service.npos)
        throw std::invalid_argument("host and service must be nonempty strings without NUL bytes");
    if (Clock::now() >= deadline) throw_socket_error(ETIMEDOUT, "connect");

    const std::string host_string(host);
    const std::string service_string(service);
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* addresses = nullptr;
    const int result = getaddrinfo(host_string.c_str(), service_string.c_str(), &hints, &addresses);
    if (result == EAI_SYSTEM) throw_socket_error(errno, "getaddrinfo");
    if (result != 0) throw std::runtime_error(std::string("getaddrinfo: ") + gai_strerror(result));
    const std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> owned_addresses(addresses, freeaddrinfo);

    int remaining = 0;
    for (const addrinfo* address = addresses; address; address = address->ai_next) ++remaining;

    int last_error = EHOSTUNREACH;
    for (const addrinfo* address = addresses; address; address = address->ai_next, --remaining) {
        const auto now = Clock::now();
        if (now >= deadline) throw_socket_error(ETIMEDOUT, "connect");
        // Reserve time for later addresses if the first address is unreachable.
        const auto attempt_deadline = deadline == Deadline::max() ? deadline : now + (deadline - now) / remaining;
        const int fd = socket(address->ai_family, address->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC,
                              address->ai_protocol);
        if (fd < 0) {
            last_error = errno;
            continue;
        }
        PosixTransport candidate(fd);
#ifdef SO_NOSIGPIPE
        const int enabled = 1;
        if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)) < 0) {
            last_error = errno;
            continue;
        }
#endif
        if (::connect(fd, address->ai_addr, address->ai_addrlen) == 0) return candidate;
        last_error = errno;
        if (last_error != EINPROGRESS && last_error != EINTR) continue;
        last_error = wait_ready(fd, POLLOUT, attempt_deadline);
        if (last_error) continue;
        socklen_t length = sizeof(last_error);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &last_error, &length) != 0) last_error = errno;
        if (!last_error) return candidate;
    }
    throw_socket_error(last_error, "connect");
}

PosixTransport::~PosixTransport() {
    if (socket_ != -1) close(socket_);
}

PosixTransport::PosixTransport(PosixTransport&& other) noexcept
    : socket_(std::exchange(other.socket_, -1)) {}

PosixTransport& PosixTransport::operator=(PosixTransport&& other) noexcept {
    if (this != &other) {
        if (socket_ != -1) close(socket_);
        socket_ = std::exchange(other.socket_, -1);
    }
    return *this;
}

std::optional<std::size_t> PosixTransport::try_read_some(std::span<std::byte> buffer) {
    if (buffer.empty()) throw std::invalid_argument("read buffer must not be empty");
    return transfer_result(recv(socket_, buffer.data(), transfer_limit(buffer.size()), 0), "recv");
}

std::optional<std::size_t> PosixTransport::try_write_some(std::span<const std::byte> bytes) {
    if (bytes.empty()) throw std::invalid_argument("write buffer must not be empty");
#ifdef MSG_NOSIGNAL
    constexpr int flags = MSG_NOSIGNAL;
#else
    constexpr int flags = 0; // SO_NOSIGPIPE was set when creating the socket.
#endif
    const auto sent = send(socket_, bytes.data(), transfer_limit(bytes.size()), flags);
    if (sent == 0) throw_socket_error(EPIPE, "send");
    return transfer_result(sent, "send");
}

std::size_t PosixTransport::read_some(std::span<std::byte> buffer, Deadline deadline) {
    for (;;) {
        if (Clock::now() >= deadline) throw_socket_error(ETIMEDOUT, "recv");
        if (auto count = try_read_some(buffer)) return *count;
        if (int error = wait_ready(socket_, POLLIN, deadline)) throw_socket_error(error, "recv");
    }
}

void PosixTransport::write_all(std::span<const std::byte> bytes, Deadline deadline) {
    while (!bytes.empty()) {
        if (Clock::now() >= deadline) throw_socket_error(ETIMEDOUT, "send");
        if (auto count = try_write_some(bytes)) {
            bytes = bytes.subspan(*count);
        } else if (int error = wait_ready(socket_, POLLOUT, deadline)) {
            throw_socket_error(error, "send");
        }
    }
}

} // namespace comic_chat
