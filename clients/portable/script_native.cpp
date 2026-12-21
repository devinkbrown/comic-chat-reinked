// SPDX-License-Identifier: MIT
#include "script_native.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <map>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

namespace comic_script {
namespace fs = std::filesystem;

namespace {

struct LoadInfo {
    unsigned long mVersion;
    void* mHwnd;
    int mKeep;
    int mUnicode;
    unsigned long mBeta;
    unsigned long mBytes;
};

using LoadFn = void (*)(LoadInfo*);
using UnloadFn = int (*)(int);
using ProcFn = int (*)(void* mWnd, void* aWnd, char* data, char* parms, int show, int nopause);

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool insideFolder(const fs::path& base, const fs::path& candidate) {
    std::error_code ec;
    const fs::path nb = fs::weakly_canonical(base, ec);
    const fs::path nc = fs::weakly_canonical(candidate, ec);
    if (ec) return false;
    auto bi = nb.begin(), ci = nc.begin();
    for (; bi != nb.end(); ++bi, ++ci) {
        if (ci == nc.end() || *bi != *ci) return false;
    }
    return true;
}

std::string resolveLibrary(const fs::path& root, const std::string& requested, std::string& error) {
    if (requested.empty()) { error = "empty plugin path"; return {}; }
    fs::path rel(requested);
    if (rel.is_absolute()) { error = "plugin must live inside the scripts folder"; return {}; }
    std::vector<fs::path> candidates;
    candidates.push_back(root / rel);
#ifdef _WIN32
    const char* nativeExt = ".dll";
#elif defined(__APPLE__)
    const char* nativeExt = ".dylib";
#else
    const char* nativeExt = ".so";
#endif
    fs::path swapped = rel;
    swapped.replace_extension(nativeExt);
    candidates.push_back(root / swapped);
    if (swapped.filename().string().rfind("lib", 0) != 0) {
        candidates.push_back(root / swapped.parent_path() / ("lib" + swapped.filename().string()));
    }
    std::error_code ec;
    for (const auto& c : candidates) {
        if (!insideFolder(root, c)) continue;
        if (fs::is_regular_file(c, ec)) return c.string();
    }
    error = "plugin not found in scripts folder: " + requested;
    return {};
}

struct Loaded {
#ifdef _WIN32
    HMODULE handle = nullptr;
#else
    void* handle = nullptr;
#endif
    UnloadFn unload = nullptr;
    std::string path;

    void close() {
        if (!handle) return;
        if (unload) unload(1);
#ifdef _WIN32
        FreeLibrary(handle);
#else
        dlclose(handle);
#endif
        handle = nullptr;
        unload = nullptr;
    }
    void* sym(const char* name) const {
#ifdef _WIN32
        return reinterpret_cast<void*>(GetProcAddress(handle, name));
#else
        return dlsym(handle, name);
#endif
    }
};

} // namespace

struct ScriptNative::Impl {
    fs::path root;
    std::map<std::string, Loaded> libs;
    explicit Impl(std::string folder) : root(std::move(folder)) {}
    ~Impl() {
        for (auto& [k, l] : libs) l.close();
    }
};

ScriptNative::ScriptNative(std::string scriptsFolder) : impl_(std::make_unique<Impl>(std::move(scriptsFolder))) {}
ScriptNative::~ScriptNative() = default;

bool ScriptNative::call(const std::string& library, const std::string& proc,
                        const std::string& data, const std::string& parms,
                        DllResult& out, std::string& error) {
    out = {};
    const std::string resolved = resolveLibrary(impl_->root, library, error);
    if (resolved.empty()) return false;
    const std::string key = lower(resolved);
    auto it = impl_->libs.find(key);
    if (it == impl_->libs.end()) {
        Loaded lib;
        lib.path = resolved;
#ifdef _WIN32
        const int wlen = MultiByteToWideChar(CP_UTF8, 0, resolved.c_str(), int(resolved.size()), nullptr, 0);
        std::wstring wide(size_t(wlen), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, resolved.c_str(), int(resolved.size()), &wide[0], wlen);
        lib.handle = LoadLibraryW(wide.c_str());
        if (!lib.handle) { error = "LoadLibrary failed for " + library; return false; }
#else
        lib.handle = dlopen(resolved.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!lib.handle) {
            const char* dl = dlerror();
            error = std::string("dlopen failed: ") + (dl ? dl : library);
            return false;
        }
#endif
        if (auto load = reinterpret_cast<LoadFn>(lib.sym("LoadDll"))) {
            LoadInfo info{731, nullptr, 1, 1, 0, 4096};
            load(&info);
        }
        lib.unload = reinterpret_cast<UnloadFn>(lib.sym("UnloadDll"));
        it = impl_->libs.emplace(key, lib).first;
    }

    auto fn = reinterpret_cast<ProcFn>(it->second.sym(proc.c_str()));
    if (!fn) { error = "exported function not found: " + proc; return false; }

    std::vector<char> dBuf(4096, '\0'), pBuf(4096, '\0');
    const std::size_t dn = (std::min)(data.size(), dBuf.size() - 1);
    const std::size_t pn = (std::min)(parms.size(), pBuf.size() - 1);
    std::memcpy(dBuf.data(), data.data(), dn);
    std::memcpy(pBuf.data(), parms.data(), pn);
    out.code = fn(nullptr, nullptr, dBuf.data(), pBuf.data(), 0, 0);
    dBuf.back() = '\0';
    out.data = dBuf.data();
    return true;
}

void ScriptNative::unload(const std::string& library) {
    std::string ignored;
    const std::string resolved = resolveLibrary(impl_->root, library, ignored);
    if (resolved.empty()) return;
    auto it = impl_->libs.find(lower(resolved));
    if (it != impl_->libs.end()) {
        it->second.close();
        impl_->libs.erase(it);
    }
}

void ScriptNative::unloadAll() {
    for (auto& [k, l] : impl_->libs) l.close();
    impl_->libs.clear();
}

bool ScriptNative::runProgram(const std::string& commandLine, const std::string& workDir, std::string& error) {
    if (commandLine.empty()) { error = "empty command"; return false; }
#ifdef _WIN32
    const int wlen = MultiByteToWideChar(CP_UTF8, 0, commandLine.c_str(), int(commandLine.size()), nullptr, 0);
    std::wstring cmd(size_t(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, commandLine.c_str(), int(commandLine.size()), &cmd[0], wlen);
    std::wstring dir;
    if (!workDir.empty()) {
        const int dlen = MultiByteToWideChar(CP_UTF8, 0, workDir.c_str(), int(workDir.size()), nullptr, 0);
        dir.resize(size_t(dlen));
        MultiByteToWideChar(CP_UTF8, 0, workDir.c_str(), int(workDir.size()), &dir[0], dlen);
    }
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_NEW_PROCESS_GROUP,
                        nullptr, dir.empty() ? nullptr : dir.c_str(), &si, &pi)) {
        error = "could not start command";
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
#else
    const pid_t pid = fork();
    if (pid < 0) { error = "fork failed"; return false; }
    if (pid == 0) {
        setsid();
        if (!workDir.empty()) (void)chdir(workDir.c_str());
        execl("/bin/sh", "sh", "-c", commandLine.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    return true;
#endif
}

} // namespace comic_script
