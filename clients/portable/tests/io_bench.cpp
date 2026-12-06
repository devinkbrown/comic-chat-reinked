// SPDX-License-Identifier: MIT
// Receive-path throughput: line framing and parsing of a busy room's traffic,
// fed in the read sizes the clients use. Not a test; run it by hand to compare.
#include "../ircv3.h"

#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

int main() {
    const char* sample[] = {
        "@time=2026-12-06T12:00:00.000Z;msgid=abc123;account=bolo :Bolo!bolo@host.example PRIVMSG #room :(#G1E2) Hello there, how is everyone doing today?\r\n",
        ":Lynnea!l@host.example PRIVMSG #room :\001ACTION waves at the whole room\001\r\n",
        ":irc.example 353 Tester = #room :@Bolo +Lynnea Tester Guest1 Guest2 Guest3 Guest4 Guest5 Guest6 Guest7\r\n",
        ":Guest3!g@10.0.0.3 JOIN #room\r\n",
        "@batch=hist1;time=2026-12-06T11:59:00.000Z :Friend!f@h PRIVMSG #room :A replayed message from history with some length to it\r\n",
        "PING :irc.example\r\n",
    };
    std::string stream;
    while (stream.size() < (64u << 20))
        for (const char* line : sample) stream += line;
    for (const std::size_t chunk : {std::size_t(1460), std::size_t(8192), std::size_t(16384), std::size_t(65536)}) {
        ircv3::LineBuffer framer;
        std::vector<std::string> lines;
        std::size_t count = 0, parsed = 0;
        const auto start = std::chrono::steady_clock::now();
        for (std::size_t at = 0; at < stream.size(); at += chunk) {
            lines.clear();
            if (!framer.append(std::string_view(stream).substr(at, chunk), lines)) { std::puts("framing failed"); return 1; }
            count += lines.size();
            for (const auto& line : lines) parsed += ircv3::parse(line).has_value();
        }
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        std::printf("%6zu-byte reads: %8.1f MB/s, %6.2f M lines/s (%zu lines, %zu parsed)\n", chunk,
                    stream.size() / seconds / 1e6, count / seconds / 1e6, count, parsed);
    }
    // Framing alone.
    ircv3::LineBuffer framer;
    std::vector<std::string> lines;
    std::size_t count = 0;
    const auto start = std::chrono::steady_clock::now();
    for (std::size_t at = 0; at < stream.size(); at += 16384) {
        lines.clear();
        framer.append(std::string_view(stream).substr(at, 16384), lines);
        count += lines.size();
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("framing only:      %8.1f MB/s (%zu lines)\n", stream.size() / seconds / 1e6, count);
    return 0;
}
