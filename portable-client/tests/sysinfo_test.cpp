// SPDX-License-Identifier: MIT
// /sysinfo: reads this machine, formats IRC-sized lines and never names the
// computer.
#include "../sysinfo.h"

#include <cstdio>
#include <string>

#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

static int failures = 0;
#define CHECK(condition)                                                                    \
    do {                                                                                    \
        if (!(condition)) {                                                                 \
            std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #condition); \
            ++failures;                                                                     \
        }                                                                                   \
    } while (0)

static std::string lower(std::string s) {
    for (char& c : s) c = char(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    return s;
}

int main() {
    using namespace comic_sysinfo;
    const Snapshot s = collect();
    CHECK(!s.os.empty());
    CHECK(s.threads > 0);
    CHECK(s.memTotal > 0 && s.memAvailable <= s.memTotal);
    CHECK(s.diskTotal > 0);
    CHECK(s.uptimeSeconds > 0);

    ClientStats client;
    client.client = "Comic Chat 2.5";
    client.network = "TestNet";
    client.security = "TLS 1.3";
    client.connectedSeconds = 3725;
    client.linesIn = 40;
    client.linesOut = 3;
    client.bytesIn = 5000;
    client.bytesOut = 300;
    client.rooms = 1;
    client.people = 4;

    const auto all = format(s, &client, "");
    CHECK(all.size() >= 2 && all.size() <= 4);
    std::string joined;
    for (const auto& line : all) {
        CHECK(!line.empty() && line.size() <= 400);
        for (char c : line) CHECK(static_cast<unsigned char>(c) >= 0x20 || c == '\x02');
        joined += line + "\n";
        std::printf("%s\n", line.c_str());
    }
    CHECK(joined.find("\x02OS\x02") != std::string::npos);
    CHECK(joined.find("1h 2m") != std::string::npos);
    CHECK(joined.find("TestNet") != std::string::npos);

    // Never the computer's name.
    char host[256] = {};
#if defined(_WIN32)
    DWORD length = sizeof host;
    GetComputerNameA(host, &length);
#else
    gethostname(host, sizeof host - 1);
#endif
    // (A build machine may simply be called "freebsd" or "ubuntu"; that is the OS, not a leak.)
    const std::string named = lower(s.os + " " + s.kernel + " " + s.cpu + " " + s.gpu);
    if (std::string(host).size() >= 3 && named.find(lower(host)) == std::string::npos)
        CHECK(lower(joined).find(lower(host)) == std::string::npos);

    for (const char* section : {"os", "cpu", "mem", "disk", "uptime", "client"}) {
        CHECK(knownSection(section));
        const auto one = format(s, &client, section, false);
        CHECK(one.size() == 1);
        if (!one.empty()) CHECK(one[0].find('\x02') == std::string::npos);
    }
    CHECK(!knownSection("password"));
    // The typed command.
    CHECK(isCommand("SysInfo") && isCommand("uptime") && !isCommand("join"));
    auto request = parse("sysinfo", "");
    CHECK(request.valid && request.section.empty() && !request.local);
    request = parse("sysinfo", "CPU -l");
    CHECK(request.valid && request.section == "cpu" && request.local);
    request = parse("uptime", "");
    CHECK(request.valid && request.section == "uptime");
    CHECK(!parse("sysinfo", "everything").valid);
    CHECK(!parse("sysinfo", "cpu mem").valid);
    CHECK(usage().find("/sysinfo") == 0);
    CHECK(format(s, nullptr, "client").empty());
    CHECK(duration(59) == "0m 59s");
    CHECK(duration(90061) == "1d 1h 1m");
    CHECK(size(1536) == "1.5 KB");
    CHECK(size(3ull << 30) == "3.0 GB");
    if (failures) return 1;
    std::puts("sysinfo: system snapshot, section lines, sizes and no host name passed");
    return 0;
}
