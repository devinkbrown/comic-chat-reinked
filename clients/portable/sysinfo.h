// SPDX-License-Identifier: MIT
#pragma once
// System and client statistics for the /sysinfo command, in the spirit of
// the old mIRC moo.dll: the operating system, processor, memory, disk,
// graphics, screen, network traffic, uptime and the client's own numbers,
// formatted as lines to say in a room.
//
// Nothing here names the computer or the person: no host name, user name,
// IP or hardware addresses, serial numbers or file paths. Everything is
// read from the system when asked; nothing is sent unless the user types
// the command.
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace comic_sysinfo {

struct Snapshot {
    std::string os;        // "Windows 11 Pro 24H2 (build 26100.2605)", "Ubuntu 24.04.1 LTS", "macOS 15.2"
    std::string kernel;    // "Linux 6.8.0-49-generic", "Darwin 24.2.0", "FreeBSD 15.0-RELEASE"
    std::string arch;      // "x64", "ARM64"
    std::string cpu;       // processor model
    int cores = 0, threads = 0;
    double mhz = 0;        // current or rated clock, 0 when unknown
    double cpuLoad = -1;   // percent busy over a short sample, -1 when unknown
    double loadAverage = -1; // one-minute load average on Unix, -1 elsewhere
    std::uint64_t memTotal = 0, memAvailable = 0;
    std::uint64_t diskTotal = 0, diskFree = 0;  // the system disk
    std::string gpu;
    int screenWidth = 0, screenHeight = 0, screens = 0, refreshHz = 0;
    std::uint64_t netIn = 0, netOut = 0;        // bytes since boot, all real interfaces
    bool netKnown = false;
    std::int64_t uptimeSeconds = -1;
};

// The client's own numbers, filled in by each interface.
struct ClientStats {
    std::string client;            // "Comic Chat 2.5 (Windows)"
    std::string network;           // network name, if connected
    std::string security;          // "TLS 1.3 post-quantum", "not encrypted"
    std::int64_t connectedSeconds = -1;
    std::uint64_t bytesIn = 0, bytesOut = 0, linesIn = 0, linesOut = 0;
    int rooms = 0, people = 0;
};

// Reads the system. Samples the processor for about a quarter second.
Snapshot collect();

// The sections /sysinfo takes; an empty name means the full summary.
bool knownSection(std::string_view section);
const char* sectionList();  // "os, cpu, mem, disk, gpu, screen, net, uptime, client"

// Lines to say, each well under the IRC line limit. bold wraps the labels in
// IRC bold (Ctrl-B) characters. client may be null.
std::vector<std::string> format(const Snapshot& system, const ClientStats* client, std::string_view section,
                                bool bold = true);

// The typed command. "/sysinfo [section] [-l]" and "/uptime [-l]"; -l shows
// the lines only to you instead of saying them in the room.
struct Request {
    bool valid = false;  // false: show usage()
    std::string section;
    bool local = false;
};
bool isCommand(std::string_view verb);  // "sysinfo", "sys", "uptime" (any case)
Request parse(std::string_view verb, std::string_view arguments);
std::string usage();

std::string duration(std::int64_t seconds);  // "3d 4h 12m"
std::string size(std::uint64_t bytes);       // "15.6 GB"

} // namespace comic_sysinfo
