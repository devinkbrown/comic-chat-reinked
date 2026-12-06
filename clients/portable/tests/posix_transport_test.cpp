#include "posix_transport.h"

#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {
using comic_chat::PosixTransport;
using namespace std::chrono_literals;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void expect_timeout(auto operation) {
    try {
        operation();
    } catch (const std::system_error& failure) {
        if (failure.code() == std::errc::timed_out) return;
        throw;
    }
    throw std::runtime_error("expected operation to time out");
}

void exercise_loopback(int family) {
    const int listener = socket(family, SOCK_STREAM, 0);
    require(listener >= 0, "socket failed");
    sockaddr_storage storage{};
    socklen_t length;
    const char* host;
    if (family == AF_INET6) {
        sockaddr_in6 address{};
        address.sin6_family = AF_INET6;
        address.sin6_addr = in6addr_loopback;
        length = sizeof(address);
        std::memcpy(&storage, &address, length);
        host = "::1";
    } else {
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        length = sizeof(address);
        std::memcpy(&storage, &address, length);
        host = "127.0.0.1";
    }
    auto* address = reinterpret_cast<sockaddr*>(&storage);
    require(bind(listener, address, length) == 0, "bind failed");
    require(listen(listener, 1) == 0, "listen failed");
    require(getsockname(listener, address, &length) == 0, "getsockname failed");
    const int port = family == AF_INET6 ? ntohs(reinterpret_cast<sockaddr_in6*>(address)->sin6_port)
                                         : ntohs(reinterpret_cast<sockaddr_in*>(address)->sin_port);
    auto transport = PosixTransport::connect(host, std::to_string(port), PosixTransport::Clock::now() + 3s);
    const int peer = accept(listener, nullptr, nullptr);
    require(peer >= 0, "accept failed");
    close(listener);

    const int status_flags = fcntl(transport.native_handle(), F_GETFL);
    const int descriptor_flags = fcntl(transport.native_handle(), F_GETFD);
    require(status_flags >= 0 && (status_flags & O_NONBLOCK), "socket must be nonblocking");
    require(descriptor_flags >= 0 && (descriptor_flags & FD_CLOEXEC), "socket must close on exec");
    std::array<std::byte, 4> response{};
    require(!transport.try_read_some(response), "expected would-block before peer writes");
    expect_timeout([&] { transport.read_some(response, PosixTransport::Clock::now() + 25ms); });

    const std::string request = "PING";
    transport.write_all(std::as_bytes(std::span(request)), PosixTransport::Clock::now() + 3s);
    std::array<char, 4> received{};
    require(recv(peer, received.data(), received.size(), MSG_WAITALL) == 4, "incomplete request");
    require(std::string_view(received.data(), received.size()) == request, "incorrect request");

    require(send(peer, "OK", 2, 0) == 2, "reply failed");
    require(shutdown(peer, SHUT_WR) == 0, "peer shutdown failed");
    std::size_t total = 0;
    while (auto count = transport.read_some(response, PosixTransport::Clock::now() + 3s)) {
        require(total + count <= 2, "unexpected reply length");
        require(std::memcmp(response.data(), "OK" + total, count) == 0, "incorrect reply");
        total += count;
    }
    require(total == 2, "early EOF");

    // An unread peer with small buffers must exercise the write-side deadline.
    const int buffer_size = 8192;
    require(setsockopt(peer, SOL_SOCKET, SO_RCVBUF, &buffer_size, sizeof(buffer_size)) == 0, "receive buffer");
    require(setsockopt(transport.native_handle(), SOL_SOCKET, SO_SNDBUF, &buffer_size, sizeof(buffer_size)) == 0,
            "send buffer");
    const std::vector<std::byte> data(8u * 1024 * 1024);
    expect_timeout([&] { transport.write_all(data, PosixTransport::Clock::now() + 50ms); });
    close(peer);
}
} // namespace

int main() {
    exercise_loopback(AF_INET);
    exercise_loopback(AF_INET6);
    expect_timeout([] { PosixTransport::connect("::1", "1", PosixTransport::Clock::now()); });
    std::cout << "IPv4/IPv6 loopback, nonblocking I/O, EOF and deadlines passed\n";
}
