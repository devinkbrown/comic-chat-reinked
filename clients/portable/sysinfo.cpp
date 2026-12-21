// SPDX-License-Identifier: MIT
// System statistics for /sysinfo. Each platform reads what it offers without
// extra libraries; anything it cannot read stays empty and is left out.
// (The Windows build of the original client compiles this file with
// /Zc:forScope-, so loop variables keep distinct names within a function.)
#include "sysinfo.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <thread>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
// The interface table (GetIfTable2) needs Windows 7 or later headers.
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0601
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <winsock2.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")
#else
#include <ifaddrs.h>
#include <sys/socket.h>
#include <net/if.h>
#include <sys/utsname.h>
#include <unistd.h>
#include <cstdlib>
#endif
#if defined(__APPLE__) || defined(__FreeBSD__)
#include <sys/sysctl.h>
#include <sys/time.h>
#include <sys/types.h>
#endif
#if defined(__APPLE__)
#include <mach/mach.h>
#define __ASSERT_MACROS_DEFINE_VERSIONS_WITHOUT_UNDERSCORES 0  // no check()/verify() macros
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#endif

namespace comic_sysinfo {
namespace {

std::string trim(std::string s) {
    const char* space = " \t\r\n";
    const auto first = s.find_first_not_of(space);
    if (first == std::string::npos) return {};
    s.erase(s.find_last_not_of(space) + 1);
    s.erase(0, first);
    // Collapse runs of spaces ("Intel(R) Core(TM)   i7").
    std::string out;
    for (char c : s)
        if (!(c == ' ' && !out.empty() && out.back() == ' ')) out += c;
    return out;
}

// Processor names carry trademark noise that wastes the line.
std::string tidyCpu(std::string name) {
    for (const char* noise : {"(R)", "(r)", "(TM)", "(tm)", " CPU", " Processor", " processor"}) {
        for (auto at = name.find(noise); at != std::string::npos; at = name.find(noise)) name.erase(at, std::strlen(noise));
    }
    if (const auto at = name.find(" @ "); at != std::string::npos) name.erase(at);
    if (const auto at = name.find(" with Radeon"); at != std::string::npos) name.erase(at);
    // "AMD Ryzen 9 9900X 12-Core": the core count is shown on its own.
    if (const auto at = name.rfind("-Core"); at != std::string::npos && at + 5 == trim(name).size()) {
        auto start = name.rfind(' ', at);
        if (start != std::string::npos) name.erase(start);
    }
    return trim(name);
}

#if !defined(_WIN32)
[[maybe_unused]] std::string readFile(const std::string& path) {
    std::ifstream in(path);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}
#endif

#if defined(__APPLE__) || defined(__FreeBSD__)
std::string sysctlString(const char* name) {
    size_t size = 0;
    if (sysctlbyname(name, nullptr, &size, nullptr, 0) != 0 || size == 0) return {};
    std::string value(size, '\0');
    if (sysctlbyname(name, value.data(), &size, nullptr, 0) != 0) return {};
    value.resize(std::strlen(value.c_str()));
    return value;
}
template <class T> T sysctlValue(const char* name, T fallback = T{}) {
    T value{};
    size_t size = sizeof value;
    return sysctlbyname(name, &value, &size, nullptr, 0) == 0 && size == sizeof value ? value : fallback;
}
#if defined(__APPLE__)
// The graphics processor IOKit reports: "Apple M2 (10-core)" on Apple silicon,
// the PCI card's model on an Intel Mac. Only the model, never a serial.
std::string appleGpu() {
    io_iterator_t found = 0;
    if (IOServiceGetMatchingServices(MACH_PORT_NULL, IOServiceMatching("IOAccelerator"), &found) != KERN_SUCCESS) return {};
    std::string name;
    int cores = 0;
    while (io_object_t service = IOIteratorNext(found)) {
        if (name.empty()) {
            if (CFTypeRef model = IORegistryEntrySearchCFProperty(service, kIOServicePlane, CFSTR("model"), kCFAllocatorDefault,
                                                                  kIORegistryIterateRecursively | kIORegistryIterateParents)) {
                if (CFGetTypeID(model) == CFStringGetTypeID()) {
                    char text[256] = {};
                    if (CFStringGetCString(static_cast<CFStringRef>(model), text, sizeof text, kCFStringEncodingUTF8)) name = text;
                } else if (CFGetTypeID(model) == CFDataGetTypeID()) {
                    const auto data = static_cast<CFDataRef>(model);
                    name.assign(reinterpret_cast<const char*>(CFDataGetBytePtr(data)), std::size_t(CFDataGetLength(data)));
                    name.resize(std::strlen(name.c_str()));
                }
                CFRelease(model);
            }
            if (CFTypeRef count = IORegistryEntryCreateCFProperty(service, CFSTR("gpu-core-count"), kCFAllocatorDefault, 0)) {
                if (CFGetTypeID(count) == CFNumberGetTypeID()) CFNumberGetValue(static_cast<CFNumberRef>(count), kCFNumberIntType, &cores);
                CFRelease(count);
            }
        }
        IOObjectRelease(service);
    }
    IOObjectRelease(found);
    name = trim(name);
    if (!name.empty() && cores > 0) name += " (" + std::to_string(cores) + "-core)";
    return name;
}
#endif
std::int64_t bootUptime() {
    timeval boot{};
    size_t size = sizeof boot;
    int mib[2] = {CTL_KERN, KERN_BOOTTIME};
    if (sysctl(mib, 2, &boot, &size, nullptr, 0) != 0 || boot.tv_sec == 0) return -1;
    return std::int64_t(std::time(nullptr)) - std::int64_t(boot.tv_sec);
}
#endif

#if !defined(_WIN32)
// Bytes in and out over every interface that is up and not loopback.
void unixNetwork(Snapshot& s) {
#if defined(__linux__)
    std::istringstream dev(readFile("/proc/net/dev"));
    std::string line;
    while (std::getline(dev, line)) {
        const auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        const std::string name = trim(line.substr(0, colon));
        if (name == "lo") continue;
        std::istringstream fields(line.substr(colon + 1));
        std::uint64_t rx = 0, skip = 0, tx = 0;
        fields >> rx;
        for (int field = 0; field < 7; ++field) fields >> skip;
        fields >> tx;
        if (!fields) continue;
        s.netIn += rx;
        s.netOut += tx;
        s.netKnown = true;
    }
#else
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) return;
    for (ifaddrs* entry = list; entry; entry = entry->ifa_next) {
        if (!entry->ifa_addr || entry->ifa_addr->sa_family != AF_LINK || !entry->ifa_data) continue;
        if (entry->ifa_flags & IFF_LOOPBACK) continue;
        const auto* data = static_cast<const if_data*>(entry->ifa_data);
        s.netIn += data->ifi_ibytes;
        s.netOut += data->ifi_obytes;
        s.netKnown = true;
    }
    freeifaddrs(list);
#endif
}
#endif

#if defined(__linux__)
std::pair<std::uint64_t, std::uint64_t> linuxCpuTimes() {
    std::istringstream stat(readFile("/proc/stat"));
    std::string label;
    stat >> label;
    std::uint64_t total = 0, idle = 0, value = 0;
    for (int field = 0; field < 10 && stat >> value; ++field) {
        total += value;
        if (field == 3 || field == 4) idle += value;  // idle and iowait
    }
    return {total, idle};
}
#endif

#if defined(_WIN32)
std::string regString(HKEY root, const char* key, const char* name) {
    char buffer[512] = {};
    DWORD size = sizeof buffer;
    if (RegGetValueA(root, key, name, RRF_RT_REG_SZ, nullptr, buffer, &size) != ERROR_SUCCESS) return {};
    return buffer;
}
DWORD regNumber(HKEY root, const char* key, const char* name) {
    DWORD value = 0, size = sizeof value;
    return RegGetValueA(root, key, name, RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS ? value : 0;
}
std::uint64_t fileTime(const FILETIME& t) { return (std::uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; }
#endif

} // namespace

Snapshot collect() {
    Snapshot s;
#if defined(_WIN32)
    const char* nt = "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    std::string product = regString(HKEY_LOCAL_MACHINE, nt, "ProductName");
    const std::string build = regString(HKEY_LOCAL_MACHINE, nt, "CurrentBuildNumber");
    const DWORD ubr = regNumber(HKEY_LOCAL_MACHINE, nt, "UBR");
    // Windows 11 still calls itself Windows 10 in ProductName.
    if (std::atoi(build.c_str()) >= 22000)
        if (const auto at = product.find("Windows 10"); at != std::string::npos) product.replace(at, 10, "Windows 11");
    std::string release = regString(HKEY_LOCAL_MACHINE, nt, "DisplayVersion");
    if (release.empty()) release = regString(HKEY_LOCAL_MACHINE, nt, "ReleaseId");
    s.os = product.empty() ? "Windows" : product;
    if (!release.empty()) s.os += " " + release;
    if (!build.empty()) s.os += " (build " + build + (ubr ? "." + std::to_string(ubr) : std::string()) + ")";
    s.kernel = build.empty() ? std::string() : "NT " + build;
    SYSTEM_INFO info{};
    GetNativeSystemInfo(&info);
    switch (info.wProcessorArchitecture) {
    case PROCESSOR_ARCHITECTURE_AMD64: s.arch = "x64"; break;
    case PROCESSOR_ARCHITECTURE_ARM64: s.arch = "ARM64"; break;
    case PROCESSOR_ARCHITECTURE_INTEL: s.arch = "x86"; break;
    default: break;
    }
    const char* cpuKey = "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0";
    s.cpu = tidyCpu(regString(HKEY_LOCAL_MACHINE, cpuKey, "ProcessorNameString"));
    s.mhz = regNumber(HKEY_LOCAL_MACHINE, cpuKey, "~MHz");
    s.threads = int(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
    DWORD length = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &length);
    if (length) {
        std::vector<char> buffer(length);
        auto* first = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data());
        if (GetLogicalProcessorInformationEx(RelationProcessorCore, first, &length)) {
            for (DWORD offset = 0; offset < length;) {
                auto* entry = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data() + offset);
                ++s.cores;
                offset += entry->Size;
            }
        }
    }
    FILETIME idle1, kernel1, user1, idle2, kernel2, user2;
    if (GetSystemTimes(&idle1, &kernel1, &user1)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        if (GetSystemTimes(&idle2, &kernel2, &user2)) {
            const auto idle = fileTime(idle2) - fileTime(idle1);
            const auto total = fileTime(kernel2) - fileTime(kernel1) + fileTime(user2) - fileTime(user1);
            if (total) s.cpuLoad = 100.0 * double(total - std::min(idle, total)) / double(total);
        }
    }
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof memory;
    if (GlobalMemoryStatusEx(&memory)) {
        s.memTotal = memory.ullTotalPhys;
        s.memAvailable = memory.ullAvailPhys;
    }
    char windows[MAX_PATH] = {};
    std::string systemRoot = "C:\\";
    if (GetSystemWindowsDirectoryA(windows, MAX_PATH) >= 3) systemRoot.assign(windows, 3);
    ULARGE_INTEGER freeToUs{}, total{}, freeBytes{};
    if (GetDiskFreeSpaceExA(systemRoot.c_str(), &freeToUs, &total, &freeBytes)) {
        s.diskTotal = total.QuadPart;
        s.diskFree = freeBytes.QuadPart;
    }
    s.uptimeSeconds = std::int64_t(GetTickCount64() / 1000);
    DISPLAY_DEVICEA device{};
    device.cb = sizeof device;
    for (DWORD index = 0; EnumDisplayDevicesA(nullptr, index, &device, 0); ++index) {
        if (device.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) {
            s.gpu = trim(device.DeviceString);
            break;
        }
        device.cb = sizeof device;
    }
    DEVMODEA mode{};
    mode.dmSize = sizeof mode;
    if (EnumDisplaySettingsA(nullptr, ENUM_CURRENT_SETTINGS, &mode)) {
        s.screenWidth = int(mode.dmPelsWidth);
        s.screenHeight = int(mode.dmPelsHeight);
        s.refreshHz = mode.dmDisplayFrequency > 1 ? int(mode.dmDisplayFrequency) : 0;
    }
    s.screens = GetSystemMetrics(SM_CMONITORS);
    MIB_IF_TABLE2* table = nullptr;
    if (GetIfTable2(&table) == NO_ERROR && table) {
        for (ULONG row = 0; row < table->NumEntries; ++row) {
            const MIB_IF_ROW2& entry = table->Table[row];
            if (entry.Type == IF_TYPE_SOFTWARE_LOOPBACK || !entry.InterfaceAndOperStatusFlags.HardwareInterface) continue;
            s.netIn += entry.InOctets;
            s.netOut += entry.OutOctets;
            s.netKnown = true;
        }
        FreeMibTable(table);
    }
#else
    utsname names{};
    if (uname(&names) == 0) {
        s.kernel = std::string(names.sysname) + " " + names.release;
        s.arch = names.machine;
        if (s.arch == "x86_64" || s.arch == "amd64") s.arch = "x64";
        else if (s.arch == "aarch64" || s.arch == "arm64") s.arch = "ARM64";
    }
    const long online = sysconf(_SC_NPROCESSORS_ONLN);
    s.threads = online > 0 ? int(online) : 0;
    double loads[1] = {};
    if (getloadavg(loads, 1) == 1) s.loadAverage = loads[0];
    try {
        const auto space = std::filesystem::space("/");
        s.diskTotal = space.capacity;
        s.diskFree = space.available;
    } catch (...) {
    }
    unixNetwork(s);
#endif

#if defined(__linux__)
    std::istringstream release(readFile("/etc/os-release"));
    std::string line;
    while (std::getline(release, line)) {
        if (line.rfind("PRETTY_NAME=", 0) != 0) continue;
        std::string value = line.substr(12);
        if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'')) value = value.substr(1, value.size() - 2);
        s.os = trim(value);
    }
    if (s.os.empty()) s.os = "Linux";
    std::istringstream cpuinfo(readFile("/proc/cpuinfo"));
    std::set<std::pair<std::string, std::string>> cores;
    std::string physical;
    while (std::getline(cpuinfo, line)) {
        const auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        const std::string key = trim(line.substr(0, colon)), value = trim(line.substr(colon + 1));
        if (s.cpu.empty() && (key == "model name" || key == "Model" || key == "Hardware")) s.cpu = tidyCpu(value);
        else if (key == "physical id") physical = value;
        else if (key == "core id") cores.insert({physical, value});
        else if (key == "cpu MHz" && s.mhz == 0) s.mhz = std::atof(value.c_str());
    }
    s.cores = cores.empty() ? s.threads : int(cores.size());
    if (const std::string khz = readFile("/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq"); !khz.empty())
        s.mhz = std::atof(khz.c_str()) / 1000.0;
    const auto before = linuxCpuTimes();
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    const auto after = linuxCpuTimes();
    if (after.first > before.first) {
        const double total = double(after.first - before.first), idle = double(after.second - before.second);
        s.cpuLoad = std::clamp(100.0 * (total - idle) / total, 0.0, 100.0);
    }
    std::istringstream meminfo(readFile("/proc/meminfo"));
    while (std::getline(meminfo, line)) {
        if (line.rfind("MemTotal:", 0) == 0) s.memTotal = std::strtoull(line.c_str() + 9, nullptr, 10) * 1024;
        else if (line.rfind("MemAvailable:", 0) == 0) s.memAvailable = std::strtoull(line.c_str() + 13, nullptr, 10) * 1024;
    }
    s.uptimeSeconds = std::int64_t(std::atof(readFile("/proc/uptime").c_str()));
    // Graphics: the kernel driver of the first display card.
    static const std::map<std::string, std::string> vendors{
        {"0x10de", "NVIDIA"}, {"0x1002", "AMD"}, {"0x8086", "Intel"}, {"0x1af4", "Virtio"},
        {"0x15ad", "VMware"}, {"0x1234", "QEMU"}, {"0x1414", "Microsoft"}};
    for (int card = 0; card < 4 && s.gpu.empty(); ++card) {
        const std::string base = "/sys/class/drm/card" + std::to_string(card) + "/device/";
        const std::string vendor = trim(readFile(base + "vendor"));
        std::string driver;
        std::istringstream uevent(readFile(base + "uevent"));
        while (std::getline(uevent, line))
            if (line.rfind("DRIVER=", 0) == 0) driver = line.substr(7);
        if (vendor.empty() && driver.empty()) continue;
        const auto known = vendors.find(vendor);
        s.gpu = known != vendors.end() ? known->second : std::string("Display");
        if (!driver.empty()) s.gpu += " (" + driver + ")";
    }
#elif defined(__APPLE__)
    const std::string version = sysctlString("kern.osproductversion");
    s.os = version.empty() ? "macOS" : "macOS " + version;
    s.cpu = tidyCpu(sysctlString("machdep.cpu.brand_string"));
    s.cores = sysctlValue<int>("hw.physicalcpu");
    s.threads = sysctlValue<int>("hw.logicalcpu", s.threads);
    if (const auto hz = sysctlValue<std::uint64_t>("hw.cpufrequency")) s.mhz = double(hz) / 1e6;
    s.memTotal = sysctlValue<std::uint64_t>("hw.memsize");
    vm_statistics64_data_t vm{};
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    vm_size_t page = 0;
    host_page_size(mach_host_self(), &page);
    if (host_statistics64(mach_host_self(), HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&vm), &count) == KERN_SUCCESS)
        s.memAvailable = (std::uint64_t(vm.free_count) + vm.inactive_count + vm.speculative_count + vm.purgeable_count) * page;
    host_cpu_load_info_data_t load1{}, load2{};
    mach_msg_type_number_t loadCount = HOST_CPU_LOAD_INFO_COUNT;
    if (host_statistics(mach_host_self(), HOST_CPU_LOAD_INFO, reinterpret_cast<host_info_t>(&load1), &loadCount) == KERN_SUCCESS) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        loadCount = HOST_CPU_LOAD_INFO_COUNT;
        if (host_statistics(mach_host_self(), HOST_CPU_LOAD_INFO, reinterpret_cast<host_info_t>(&load2), &loadCount) == KERN_SUCCESS) {
            double busy = 0, total = 0;
            for (int state = 0; state < CPU_STATE_MAX; ++state) {
                const double ticks = double(load2.cpu_ticks[state] - load1.cpu_ticks[state]);
                total += ticks;
                if (state != CPU_STATE_IDLE) busy += ticks;
            }
            if (total > 0) s.cpuLoad = 100.0 * busy / total;
        }
    }
    s.uptimeSeconds = bootUptime();
    s.gpu = appleGpu();
#elif defined(__FreeBSD__)
    s.os = s.kernel.empty() ? "FreeBSD" : s.kernel;
    s.cpu = tidyCpu(sysctlString("hw.model"));
    s.cores = sysctlValue<int>("kern.smp.cores", s.threads);
    s.threads = sysctlValue<int>("hw.ncpu", s.threads);
    s.mhz = sysctlValue<int>("dev.cpu.0.freq");
    s.memTotal = sysctlValue<unsigned long>("hw.physmem");
    const auto pageSize = std::uint64_t(sysctlValue<int>("hw.pagesize", 4096));
    s.memAvailable = (std::uint64_t(sysctlValue<unsigned int>("vm.stats.vm.v_free_count")) +
                      sysctlValue<unsigned int>("vm.stats.vm.v_inactive_count")) * pageSize;
    s.uptimeSeconds = bootUptime();
    // Graphics: the display card's vendor from its PCI ids, and the DRM driver
    // when one is loaded.
    static const std::map<std::string, std::string> vendors{
        {"0x10de", "NVIDIA"}, {"0x1002", "AMD"}, {"0x8086", "Intel"}, {"0x1af4", "Virtio"},
        {"0x15ad", "VMware"}, {"0x1234", "QEMU"}, {"0x1414", "Microsoft"}, {"0x80ee", "VirtualBox"}};
    const std::string pnp = sysctlString("dev.vgapci.0.%pnpinfo");
    std::string vendor;
    if (const auto at = pnp.find("vendor="); at != std::string::npos) vendor = pnp.substr(at + 7, pnp.find(' ', at) - at - 7);
    std::string driver = sysctlString("hw.dri.0.name");
    driver = driver.substr(0, driver.find(' '));
    if (!vendor.empty() || !driver.empty()) {
        const auto known = vendors.find(vendor);
        s.gpu = known != vendors.end() ? known->second : std::string("Display");
        if (!driver.empty()) s.gpu += " (" + driver + ")";
    }
#endif
    return s;
}

std::string duration(std::int64_t seconds) {
    if (seconds < 0) return {};
    const std::int64_t days = seconds / 86400, hours = seconds / 3600 % 24, minutes = seconds / 60 % 60;
    std::string out;
    if (days) out += std::to_string(days) + "d ";
    if (days || hours) out += std::to_string(hours) + "h ";
    out += std::to_string(minutes) + "m";
    if (!days && !hours && minutes < 5) out += " " + std::to_string(seconds % 60) + "s";
    return out;
}

std::string size(std::uint64_t bytes) {
    static const char* units[] = {"B", "KB", "MB", "GB", "TB", "PB"};
    double value = double(bytes);
    int unit = 0;
    while (value >= 1024 && unit < 5) {
        value /= 1024;
        ++unit;
    }
    char text[32];
    std::snprintf(text, sizeof text, unit == 0 || value >= 100 ? "%.0f %s" : "%.1f %s", value, units[unit]);
    return text;
}

namespace {
std::string lowerWord(std::string_view word) {
    std::string out(word);
    for (char& c : out) c = char(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    return out;
}
} // namespace

bool isCommand(std::string_view verb) {
    const std::string name = lowerWord(verb);
    return name == "sysinfo" || name == "sys" || name == "uptime";
}

Request parse(std::string_view verb, std::string_view arguments) {
    Request request;
    request.valid = isCommand(verb);
    if (lowerWord(verb) == "uptime") request.section = "uptime";
    std::istringstream words{std::string(arguments)};
    std::string word;
    while (words >> word) {
        word = lowerWord(word);
        if (word == "-l" || word == "-local" || word == "--local") request.local = true;
        else if (request.section.empty() && knownSection(word)) request.section = word == "all" ? "" : word;
        else request.valid = false;
    }
    return request;
}

std::string usage() {
    return std::string("/sysinfo [") + sectionList() + "] [-l]: say your system and client statistics in the room "
           "(-l shows them only to you). /uptime is /sysinfo uptime.";
}

static const char* const kSections[] = {"os", "cpu", "mem", "disk", "gpu", "screen", "net", "uptime", "client"};

bool knownSection(std::string_view section) {
    if (section.empty() || section == "all") return true;
    for (const char* known : kSections)
        if (section == known) return true;
    return false;
}

const char* sectionList() { return "os, cpu, mem, disk, gpu, screen, net, uptime, client"; }

std::vector<std::string> format(const Snapshot& s, const ClientStats* c, std::string_view section, bool bold) {
    const bool all = section.empty() || section == "all";
    auto label = [bold](const char* name) { return bold ? "\x02" + std::string(name) + "\x02 " : std::string(name) + ": "; };
    auto percent = [](double part, double whole) {
        char text[16];
        std::snprintf(text, sizeof text, "%.0f%%", whole > 0 ? 100.0 * part / whole : 0.0);
        return std::string(text);
    };
    std::vector<std::pair<std::string, std::string>> parts;  // section, text
    auto add = [&](const char* name, const char* title, const std::string& text) {
        if (!text.empty() && (all || section == name)) parts.push_back({name, label(title) + text});
    };

    std::string os = s.os;
    if (!s.arch.empty()) os += " " + s.arch;
    if (!s.kernel.empty() && s.os.find(s.kernel) == std::string::npos && s.kernel.rfind("NT ", 0) != 0)
        os += " (" + s.kernel + ")";
    add("os", "OS", os);

    std::string cpu = s.cpu;
    if (s.cores || s.threads) {
        std::string count = s.cores && s.cores != s.threads ? std::to_string(s.cores) + "C/" + std::to_string(s.threads) + "T"
                                                           : std::to_string(std::max(s.cores, s.threads)) + " cores";
        cpu += (cpu.empty() ? "" : ", ") + count;
    }
    if (s.mhz >= 100) {
        char clock[24];
        std::snprintf(clock, sizeof clock, s.mhz >= 1000 ? "%.2f GHz" : "%.0f MHz", s.mhz >= 1000 ? s.mhz / 1000 : s.mhz);
        cpu += std::string(", ") + clock;
    }
    if (s.cpuLoad >= 0) {
        char load[24];
        std::snprintf(load, sizeof load, ", %.0f%% busy", s.cpuLoad);
        cpu += load;
    } else if (s.loadAverage >= 0) {
        char load[32];
        std::snprintf(load, sizeof load, ", load %.2f", s.loadAverage);
        cpu += load;
    }
    add("cpu", "CPU", cpu);

    if (s.memTotal) {
        const std::uint64_t used = s.memTotal - std::min(s.memAvailable, s.memTotal);
        add("mem", "Memory", size(used) + " / " + size(s.memTotal) + " (" + percent(double(used), double(s.memTotal)) + " used)");
    }
    if (s.diskTotal) {
        add("disk", "Disk", size(s.diskFree) + " free of " + size(s.diskTotal) + " (" +
                                percent(double(s.diskTotal - std::min(s.diskFree, s.diskTotal)), double(s.diskTotal)) + " used)");
    }
    add("gpu", "Graphics", s.gpu);
    if (s.screenWidth && s.screenHeight) {
        std::string screen = std::to_string(s.screenWidth) + "x" + std::to_string(s.screenHeight);
        if (s.refreshHz) screen += " @ " + std::to_string(s.refreshHz) + " Hz";
        if (s.screens > 1) screen += ", " + std::to_string(s.screens) + " screens";
        add("screen", "Screen", screen);
    }
    if (s.netKnown) add("net", "Network", size(s.netIn) + " in, " + size(s.netOut) + " out since boot");
    add("uptime", "Uptime", duration(s.uptimeSeconds));
    if (c) {
        std::string client = c->client;
        if (!c->network.empty()) client += " on " + c->network;
        if (!c->security.empty()) client += " (" + c->security + ")";
        if (c->connectedSeconds >= 0) client += ", connected " + duration(c->connectedSeconds);
        if (c->rooms) client += ", " + std::to_string(c->rooms) + (c->rooms == 1 ? " room" : " rooms");
        if (c->people) client += ", " + std::to_string(c->people) + " people here";
        if (c->linesIn || c->linesOut)
            client += ", " + std::to_string(c->linesOut) + " lines sent / " + std::to_string(c->linesIn) + " received";
        if (c->bytesIn || c->bytesOut) client += " (" + size(c->bytesOut) + " / " + size(c->bytesIn) + ")";
        add("client", "Client", trim(client));
    }

    // Join the parts into lines that stay well inside an IRC message.
    const std::string separator = bold ? " \x02|\x02 " : " | ";
    constexpr size_t limit = 360;
    std::vector<std::string> lines;
    std::string current;
    for (auto& part : parts) {
        std::string text = part.second;
        if (text.size() > limit) text = text.substr(0, limit - 3) + "...";
        const bool breakHere = all && (part.first == "gpu" || part.first == "client");
        if (!current.empty() && (breakHere || current.size() + separator.size() + text.size() > limit)) {
            lines.push_back(current);
            current.clear();
        }
        current += (current.empty() ? std::string() : separator) + text;
    }
    if (!current.empty()) lines.push_back(current);
    // Strip control characters a misbehaving system string might carry, except bold.
    for (auto& out : lines)
        out.erase(std::remove_if(out.begin(), out.end(), [](char ch) {
                      const auto u = static_cast<unsigned char>(ch);
                      return u < 0x20 && u != 0x02;
                  }),
                  out.end());
    return lines;
}

} // namespace comic_sysinfo
